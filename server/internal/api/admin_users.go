package api

import (
	"errors"
	"net/http"
	"strconv"
	"strings"

	"lanchat/server/internal/id"
	"lanchat/server/internal/security"
	"lanchat/server/internal/store"
)

func (a *App) handleAdminListUsers(w http.ResponseWriter, r *http.Request) {
	query := r.URL.Query()
	status := strings.TrimSpace(query.Get("status"))
	if status != "" && status != "active" && status != "disabled" {
		a.fail(w, r, validationError(map[string]string{"status": "допустимо active или disabled"}))
		return
	}
	limit := parseBoundedInt(query.Get("limit"), 200, 1, 500)
	offset := parseBoundedInt(query.Get("offset"), 0, 0, 1_000_000)

	users, total, err := a.store.ListUsersAdmin(r.Context(), store.AdminUserFilter{
		Query:  query.Get("query"),
		Status: status,
		Limit:  limit,
		Offset: offset,
	})
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	views := make([]adminUserView, 0, len(users))
	for _, user := range users {
		views = append(views, makeAdminUserView(user))
	}
	a.writeJSON(w, r, http.StatusOK, map[string]any{
		"users":  views,
		"total":  total,
		"limit":  limit,
		"offset": offset,
	})
}

type adminCreateUserRequest struct {
	Username          string  `json:"username"`
	FullName          string  `json:"full_name"`
	Position          string  `json:"position"`
	Workplace         string  `json:"workplace"`
	Department        string  `json:"department"`
	Role              string  `json:"role"`
	ManagerID         *string `json:"manager_id"`
	Phone             string  `json:"phone"`
	Email             string  `json:"email"`
	TemporaryPassword string  `json:"temporary_password"`
}

// defaultTemporaryPassword is used when an administrator does not provide a
// temporary password. The account is always flagged must_change_password so the
// well-known value cannot be used for normal work.
const defaultTemporaryPassword = "11111111"

func (a *App) handleAdminCreateUser(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req adminCreateUserRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}

	fields := map[string]string{}
	username := normalizeUsername(req.Username)
	if fieldErr := validateUsername(username); fieldErr != "" {
		fields["username"] = fieldErr
	}
	role := strings.TrimSpace(req.Role)
	if role == "" {
		role = "employee"
	}
	if fieldErr := validateRole(role); fieldErr != "" {
		fields["role"] = fieldErr
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	temporaryPassword := req.TemporaryPassword
	if temporaryPassword == "" {
		temporaryPassword = defaultTemporaryPassword
	}
	if err := security.ValidateTemporaryPassword(temporaryPassword); err != nil {
		a.fail(w, r, validationError(map[string]string{"temporary_password": err.Error()}))
		return
	}

	var managerID *string
	if req.ManagerID != nil && strings.TrimSpace(*req.ManagerID) != "" {
		value := strings.TrimSpace(*req.ManagerID)
		if _, err := a.store.GetUserByID(r.Context(), value); err != nil {
			if errors.Is(err, store.ErrNotFound) {
				a.fail(w, r, validationError(map[string]string{"manager_id": "руководитель не найден"}))
				return
			}
			a.internalError(w, r, err)
			return
		}
		managerID = &value
	}

	passwordHash, err := security.HashPassword(temporaryPassword)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	now := store.Now()
	fullName := strings.TrimSpace(req.FullName)
	if fullName == "" {
		fullName = username
	}
	user := store.User{
		ID:                 id.New(),
		Username:           username,
		PasswordHash:       passwordHash,
		FullName:           fullName,
		Position:           strings.TrimSpace(req.Position),
		Workplace:          strings.TrimSpace(req.Workplace),
		Department:         strings.TrimSpace(req.Department),
		Role:               role,
		Status:             "active",
		ManagerID:          managerID,
		RDPPort:            3389,
		Phone:              strings.TrimSpace(req.Phone),
		Email:              strings.TrimSpace(req.Email),
		MustChangePassword: true,
		CreatedAt:          now,
		UpdatedAt:          now,
	}
	audit := a.auditEntry(r, actor.ID, "admin.user_created", "user", user.ID, map[string]any{
		"username": user.Username,
		"role":     user.Role,
	})
	if err := a.store.CreateUser(r.Context(), user, audit); err != nil {
		if errors.Is(err, store.ErrConflict) {
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Пользователь с таким логином уже существует", map[string]any{"field": "username"})
			return
		}
		a.internalError(w, r, err)
		return
	}

	a.logger.Info("admin created user",
		"actor_id", actor.ID, "user_id", user.ID,
		"request_id", requestIDFrom(r.Context()),
	)
	a.writeJSON(w, r, http.StatusCreated, map[string]any{
		"user":               makeAdminUserView(user),
		"temporary_password": temporaryPassword,
	})
}

type adminPatchUserRequest struct {
	FullName   *string `json:"full_name"`
	Position   *string `json:"position"`
	Workplace  *string `json:"workplace"`
	Department *string `json:"department"`
	Role       *string `json:"role"`
	Status     *string `json:"status"`
	ManagerID  *string `json:"manager_id"`
	Phone      *string `json:"phone"`
	Email      *string `json:"email"`
	Notes      *string `json:"notes"`
	Hostname   *string `json:"hostname"`
}

func (a *App) handleAdminPatchUser(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	if targetID == "" {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	var req adminPatchUserRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}

	target, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	oldStatus := target.Status

	fields := map[string]string{}
	var changed []string

	if req.FullName != nil {
		target.FullName = strings.TrimSpace(*req.FullName)
		if target.FullName == "" {
			fields["full_name"] = "ФИО не может быть пустым"
		}
		changed = append(changed, "full_name")
	}
	if req.Position != nil {
		target.Position = strings.TrimSpace(*req.Position)
		changed = append(changed, "position")
	}
	if req.Workplace != nil {
		target.Workplace = strings.TrimSpace(*req.Workplace)
		changed = append(changed, "workplace")
	}
	if req.Department != nil {
		target.Department = strings.TrimSpace(*req.Department)
		changed = append(changed, "department")
	}
	if req.Role != nil {
		role := strings.TrimSpace(*req.Role)
		if fieldErr := validateRole(role); fieldErr != "" {
			fields["role"] = fieldErr
		}
		target.Role = role
		changed = append(changed, "role")
	}
	if req.Status != nil {
		status := strings.TrimSpace(*req.Status)
		if status != "active" && status != "disabled" {
			fields["status"] = "допустимо active или disabled"
		}
		target.Status = status
		changed = append(changed, "status")
	}
	if req.ManagerID != nil {
		value := strings.TrimSpace(*req.ManagerID)
		if value == "" {
			target.ManagerID = nil
		} else {
			if value == target.ID {
				fields["manager_id"] = "пользователь не может быть собственным руководителем"
			} else if _, err := a.store.GetUserByID(r.Context(), value); err != nil {
				if errors.Is(err, store.ErrNotFound) {
					fields["manager_id"] = "руководитель не найден"
				} else {
					a.internalError(w, r, err)
					return
				}
			} else {
				target.ManagerID = &value
			}
		}
		changed = append(changed, "manager_id")
	}
	if req.Phone != nil {
		target.Phone = strings.TrimSpace(*req.Phone)
		changed = append(changed, "phone")
	}
	if req.Email != nil {
		target.Email = strings.TrimSpace(*req.Email)
		changed = append(changed, "email")
	}
	if req.Notes != nil {
		target.Notes = *req.Notes
		changed = append(changed, "notes")
	}
	if req.Hostname != nil {
		value := strings.TrimSpace(*req.Hostname)
		if fieldErr := validateHostnameField(value); fieldErr != "" {
			fields["hostname"] = fieldErr
		}
		target.Hostname = value
		changed = append(changed, "hostname")
	}

	if len(changed) == 0 {
		a.fail(w, r, validationError(map[string]string{"body": "не указано ни одного поля для изменения"}))
		return
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}
	if target.ID == actor.ID {
		if target.Status != "active" {
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Нельзя отключить собственную учётную запись", nil)
			return
		}
		if target.Role != "admin" {
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Нельзя снять роль администратора с себя", nil)
			return
		}
	}

	target.UpdatedAt = store.Now()
	revokeSessions := oldStatus == "active" && target.Status == "disabled"

	auditDetails := map[string]any{
		"username": target.Username,
		"fields":   changed,
		"status":   target.Status,
		"role":     target.Role,
	}
	audit := a.auditEntry(r, actor.ID, "admin.user_updated", "user", target.ID, auditDetails)
	if err := a.store.SaveUserAdmin(r.Context(), target, revokeSessions, audit); err != nil {
		switch {
		case errors.Is(err, store.ErrNotFound):
			a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		case errors.Is(err, store.ErrLastAdmin):
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Нельзя отключить или понизить последнего активного администратора", nil)
		default:
			a.internalError(w, r, err)
		}
		return
	}
	if revokeSessions {
		a.closeWSUser(target.ID, "user disabled")
	}

	a.logger.Info("admin updated user",
		"actor_id", actor.ID, "user_id", target.ID, "fields", strings.Join(changed, ","),
		"request_id", requestIDFrom(r.Context()),
	)
	a.writeJSON(w, r, http.StatusOK, map[string]any{"user": makeAdminUserView(target)})
}

type adminResetPasswordRequest struct {
	TemporaryPassword string `json:"temporary_password"`
	Generate          bool   `json:"generate"`
}

// handleAdminResetPassword issues a new temporary password, forces a change at
// the next login, revokes every existing session and records an audit entry
// without the plaintext password.
func (a *App) handleAdminResetPassword(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	target, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if target.ID == actor.ID {
		a.writeError(w, r, http.StatusConflict, "CONFLICT",
			"Нельзя сбросить собственный пароль через админский endpoint; используйте смену пароля в профиле", nil)
		return
	}

	var req adminResetPasswordRequest
	if apiErr := decodeOptionalJSON(w, r, &req); apiErr != nil {
		a.fail(w, r, apiErr)
		return
	}
	temporaryPassword := req.TemporaryPassword
	generated := false
	if req.Generate || temporaryPassword == "" {
		value, err := security.RandomPassword(16)
		if err != nil {
			a.internalError(w, r, err)
			return
		}
		temporaryPassword = value
		generated = true
	}
	if err := security.ValidateTemporaryPassword(temporaryPassword); err != nil {
		a.fail(w, r, validationError(map[string]string{"temporary_password": err.Error()}))
		return
	}

	passwordHash, err := security.HashPassword(temporaryPassword)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	audit := a.auditEntry(r, actor.ID, "admin.password_reset", "user", target.ID, map[string]any{
		"username":             target.Username,
		"generated":            generated,
		"must_change_password": true,
		"sessions_revoked":     true,
	})
	if err := a.store.ResetUserPassword(r.Context(), target.ID, passwordHash, audit); err != nil {
		if errors.Is(err, store.ErrNotFound) {
			a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
			return
		}
		a.internalError(w, r, err)
		return
	}
	updated, err := a.store.GetUserByID(r.Context(), target.ID)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	a.closeWSUser(target.ID, "password reset")

	a.logger.Info("admin reset user password",
		"actor_id", actor.ID, "user_id", target.ID, "generated", generated,
		"request_id", requestIDFrom(r.Context()),
	)
	a.writeJSON(w, r, http.StatusOK, map[string]any{
		"temporary_password":   temporaryPassword,
		"must_change_password": true,
		"user":                 makeAdminUserView(updated),
	})
}

// handleAdminRevokeSessions revokes all active sessions of a user. It is
// idempotent: a user without active sessions still yields 204.
func (a *App) handleAdminRevokeSessions(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	target, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}

	audit := a.auditEntry(r, actor.ID, "admin.sessions_revoked", "user", target.ID, map[string]any{
		"username": target.Username,
	})
	revoked, err := a.store.RevokeAllUserSessions(r.Context(), target.ID, "admin_revoked", audit)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	a.closeWSUser(target.ID, "admin revoked sessions")

	a.logger.Info("admin revoked user sessions",
		"actor_id", actor.ID, "user_id", target.ID, "revoked", revoked,
		"request_id", requestIDFrom(r.Context()),
	)
	w.WriteHeader(http.StatusNoContent)
}

// handleAdminDeleteUser soft-deletes an account while preserving history.
func (a *App) handleAdminDeleteUser(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	if targetID == "" {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if targetID == actor.ID {
		a.writeError(w, r, http.StatusConflict, "CONFLICT",
			"Нельзя удалить собственную учётную запись", nil)
		return
	}
	target, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	audit := a.auditEntry(r, actor.ID, "admin.user_deleted", "user", target.ID, map[string]any{
		"username": target.Username,
	})
	if err := a.store.DeleteUser(r.Context(), target.ID, audit); err != nil {
		switch {
		case errors.Is(err, store.ErrNotFound):
			a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		case errors.Is(err, store.ErrLastAdmin):
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Нельзя удалить последнего активного администратора", nil)
		default:
			a.internalError(w, r, err)
		}
		return
	}
	a.closeWSUser(target.ID, "user deleted")
	a.logger.Info("admin deleted user",
		"actor_id", actor.ID, "user_id", target.ID,
		"request_id", requestIDFrom(r.Context()),
	)
	w.WriteHeader(http.StatusNoContent)
}

// handleAdminDisableUser is the semantic form of PATCH status=disabled. It
// always revokes active sessions and is idempotent.
func (a *App) handleAdminDisableUser(w http.ResponseWriter, r *http.Request) {
	a.setAdminUserStatus(w, r, "disabled")
}

// handleAdminEnableUser is the semantic form of PATCH status=active.
func (a *App) handleAdminEnableUser(w http.ResponseWriter, r *http.Request) {
	a.setAdminUserStatus(w, r, "active")
}

func (a *App) setAdminUserStatus(w http.ResponseWriter, r *http.Request, status string) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	if status != "active" && status != "disabled" {
		a.internalError(w, r, errors.New("invalid admin status transition"))
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	target, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if status == "disabled" && target.ID == actor.ID {
		a.writeError(w, r, http.StatusConflict, "CONFLICT",
			"Нельзя отключить собственную учётную запись", nil)
		return
	}

	oldStatus := target.Status
	target.Status = status
	target.UpdatedAt = store.Now()
	action := "admin.user_enabled"
	revokeSessions := false
	if status == "disabled" {
		action = "admin.user_disabled"
		revokeSessions = true
	}
	audit := a.auditEntry(r, actor.ID, action, "user", target.ID, map[string]any{
		"username":   target.Username,
		"old_status": oldStatus,
		"new_status": status,
	})
	if err := a.store.SaveUserAdmin(r.Context(), target, revokeSessions, audit); err != nil {
		switch {
		case errors.Is(err, store.ErrNotFound):
			a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		case errors.Is(err, store.ErrLastAdmin):
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Нельзя отключить последнего активного администратора", nil)
		default:
			a.internalError(w, r, err)
		}
		return
	}
	if revokeSessions {
		a.closeWSUser(target.ID, "user disabled")
	}

	a.logger.Info("admin changed user status",
		"actor_id", actor.ID, "user_id", target.ID, "status", status,
		"request_id", requestIDFrom(r.Context()),
	)
	a.writeJSON(w, r, http.StatusOK, map[string]any{"user": makeAdminUserView(target)})
}

func parseBoundedInt(raw string, fallback, min, max int) int {
	if raw == "" {
		return fallback
	}
	value, err := strconv.Atoi(raw)
	if err != nil {
		return fallback
	}
	if value < min {
		return min
	}
	if value > max {
		return max
	}
	return value
}

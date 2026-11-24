package api

import (
	"errors"
	"net/http"
	"strings"
	"time"

	"lanchat/server/internal/id"
	"lanchat/server/internal/security"
	"lanchat/server/internal/store"
)

type tokenPair struct {
	AccessToken      string
	RefreshToken     string
	AccessExpiresAt  time.Time
	RefreshExpiresAt time.Time
}

func (a *App) newTokenPair() (tokenPair, error) {
	accessToken, err := security.RandomToken(32)
	if err != nil {
		return tokenPair{}, err
	}
	refreshToken, err := security.RandomToken(48)
	if err != nil {
		return tokenPair{}, err
	}
	now := time.Now().UTC()
	return tokenPair{
		AccessToken:      accessToken,
		RefreshToken:     refreshToken,
		AccessExpiresAt:  now.Add(a.cfg.AccessTokenTTL),
		RefreshExpiresAt: now.Add(a.cfg.RefreshTokenTTL),
	}, nil
}

// ---------------------------------------------------------------------------
// Bootstrap

type bootstrapRequest struct {
	Token    string `json:"token"`
	Username string `json:"username"`
	Password string `json:"password"`
	FullName string `json:"full_name"`
	Position string `json:"position"`
}

func (a *App) handleBootstrap(w http.ResponseWriter, r *http.Request) {
	var req bootstrapRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}

	fields := map[string]string{}
	username := normalizeUsername(req.Username)
	if fieldErr := validateUsername(username); fieldErr != "" {
		fields["username"] = fieldErr
	}
	if err := security.ValidatePassword(req.Password); err != nil {
		fields["password"] = err.Error()
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	a.bootstrapMu.Lock()
	defer a.bootstrapMu.Unlock()

	hasAdmins, err := a.store.HasAdmins(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if hasAdmins {
		a.writeError(w, r, http.StatusConflict, "CONFLICT",
			"Первый администратор уже создан", nil)
		return
	}
	if a.bootstrapToken == "" || !security.TokensEqual(req.Token, a.bootstrapToken) {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID",
			"Недействительный bootstrap-токен", nil)
		return
	}
	if a.cfg.BootstrapTTL > 0 {
		expiresAt := a.bootstrapIssuedAt.Add(a.cfg.BootstrapTTL)
		if a.bootstrapIssuedAt.IsZero() || !a.now().Before(expiresAt) {
			a.logger.Warn("bootstrap token expired",
				"request_id", requestIDFrom(r.Context()),
				"ip", a.clientIP(r),
				"ttl", a.cfg.BootstrapTTL.String(),
			)
			a.writeError(w, r, http.StatusUnauthorized, "BOOTSTRAP_EXPIRED",
				"Срок действия bootstrap-токена истёк", nil)
			return
		}
	}

	passwordHash, err := security.HashPassword(req.Password)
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
		Role:               "admin",
		Status:             "active",
		RDPPort:            3389,
		MustChangePassword: false,
		CreatedAt:          now,
		UpdatedAt:          now,
	}
	audit := a.auditEntry(r, "", "bootstrap.completed", "user", user.ID, map[string]any{
		"username": user.Username,
	})
	if err := a.store.CreateFirstAdmin(r.Context(), user, audit); err != nil {
		switch {
		case errors.Is(err, store.ErrAdminExists):
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Первый администратор уже создан", nil)
		case errors.Is(err, store.ErrConflict):
			a.writeError(w, r, http.StatusConflict, "CONFLICT",
				"Пользователь с таким логином уже существует", map[string]any{"field": "username"})
		default:
			a.internalError(w, r, err)
		}
		return
	}

	a.bootstrapToken = ""
	a.bootstrapIssuedAt = time.Time{}
	a.logger.Info("bootstrap completed", "user_id", user.ID, "username", user.Username)
	a.writeJSON(w, r, http.StatusCreated, map[string]any{
		"user":                makeUserView(user),
		"bootstrap_completed": true,
		"admin_user_id":       user.ID,
	})
}

// ---------------------------------------------------------------------------
// Login / refresh / logout

type loginRequest struct {
	Username   string `json:"username"`
	Password   string `json:"password"`
	DeviceName string `json:"device_name"`
	Platform   string `json:"platform"`
	AppVersion string `json:"app_version"`
}

type loginResponse struct {
	User               userView      `json:"user"`
	Server             serverSummary `json:"server"`
	AccessToken        string        `json:"access_token"`
	RefreshToken       string        `json:"refresh_token"`
	TokenType          string        `json:"token_type"`
	AccessExpiresIn    int64         `json:"access_expires_in"`
	RefreshExpiresIn   int64         `json:"refresh_expires_in"`
	MustChangePassword bool          `json:"must_change_password"`
}

func (a *App) handleLogin(w http.ResponseWriter, r *http.Request) {
	var req loginRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	username := normalizeUsername(req.Username)
	fields := map[string]string{}
	if username == "" {
		fields["username"] = "логин обязателен"
	}
	if req.Password == "" {
		fields["password"] = "пароль обязателен"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	ip := a.clientIP(r)
	if a.rejectLoginRateLimit(w, r, ip, username) {
		return
	}
	user, err := a.store.GetUserByUsername(r.Context(), username)
	if errors.Is(err, store.ErrNotFound) {
		// Equalise timing with the wrong-password path.
		_, _ = security.VerifyPassword(a.dummyPasswordHash, req.Password)
		a.recordLoginFailure(r, "", username, "unknown_user", ip)
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Неверный логин или пароль", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}

	passwordOK, err := security.VerifyPassword(user.PasswordHash, req.Password)
	if err != nil {
		a.logger.Error("password hash is invalid", "user_id", user.ID, "error", err)
		a.internalError(w, r, errors.New("password hash is invalid"))
		return
	}
	if !passwordOK {
		a.recordLoginFailure(r, user.ID, user.Username, "bad_password", ip)
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Неверный логин или пароль", nil)
		return
	}
	if user.Status != "active" {
		// Keep the external response indistinguishable from a wrong password:
		// the limiter must not become an account-status oracle.
		a.recordLoginFailure(r, user.ID, user.Username, "disabled", ip)
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Неверный логин или пароль", nil)
		return
	}

	a.resetLoginRateLimit(ip, username)
	settings, err := a.store.GetSettings(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	tokens, err := a.newTokenPair()
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	now := store.Now()
	device := store.Device{
		ID:         id.New(),
		UserID:     user.ID,
		Name:       truncateRunes(strings.TrimSpace(req.DeviceName), 128),
		Platform:   truncateRunes(strings.TrimSpace(req.Platform), 64),
		AppVersion: truncateRunes(strings.TrimSpace(req.AppVersion), 64),
		LastIP:     ip,
		CreatedAt:  now,
		LastSeenAt: now,
	}
	if device.Name == "" {
		device.Name = "Неизвестное устройство"
	}
	session := store.Session{
		ID:               id.New(),
		UserID:           user.ID,
		DeviceID:         &device.ID,
		AccessTokenHash:  security.HashToken(tokens.AccessToken),
		RefreshTokenHash: security.HashToken(tokens.RefreshToken),
		AccessExpiresAt:  store.FormatTime(tokens.AccessExpiresAt),
		RefreshExpiresAt: store.FormatTime(tokens.RefreshExpiresAt),
		CreatedAt:        now,
		IP:               ip,
		UserAgent:        truncateRunes(r.UserAgent(), 512),
	}
	audit := a.auditEntry(r, user.ID, "auth.login", "session", session.ID, map[string]any{
		"device_name": device.Name,
		"platform":    device.Platform,
	})
	if err := a.store.CreateLogin(r.Context(), device, session, audit); err != nil {
		a.internalError(w, r, err)
		return
	}

	a.writeJSON(w, r, http.StatusOK, loginResponse{
		User:               makeUserView(user),
		Server:             a.makeServerSummary(settings, r),
		AccessToken:        tokens.AccessToken,
		RefreshToken:       tokens.RefreshToken,
		TokenType:          "Bearer",
		AccessExpiresIn:    int64(a.cfg.AccessTokenTTL.Seconds()),
		RefreshExpiresIn:   int64(a.cfg.RefreshTokenTTL.Seconds()),
		MustChangePassword: user.MustChangePassword,
	})
}

func (a *App) recordLoginFailure(r *http.Request, actorID, username, reason, ip string) {
	a.recordLoginLimitFailure(ip, username)
	details := map[string]any{"reason": reason, "username": username}
	err := a.store.Audit(r.Context(), store.AuditEntry{
		ActorID:    actorID,
		Action:     "auth.login_failed",
		TargetType: "session",
		IP:         ip,
		RequestID:  requestIDFrom(r.Context()),
		Details:    details,
	})
	if err != nil {
		a.logger.Error("write login failure audit", "error", err, "request_id", requestIDFrom(r.Context()))
	}
}

type refreshRequest struct {
	RefreshToken string `json:"refresh_token"`
}

type refreshResponse struct {
	AccessToken        string `json:"access_token"`
	RefreshToken       string `json:"refresh_token"`
	TokenType          string `json:"token_type"`
	AccessExpiresIn    int64  `json:"access_expires_in"`
	RefreshExpiresIn   int64  `json:"refresh_expires_in"`
	MustChangePassword bool   `json:"must_change_password"`
}

func (a *App) handleRefresh(w http.ResponseWriter, r *http.Request) {
	var req refreshRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	if strings.TrimSpace(req.RefreshToken) == "" {
		a.fail(w, r, validationError(map[string]string{"refresh_token": "refresh_token обязателен"}))
		return
	}

	refreshHash := security.HashToken(strings.TrimSpace(req.RefreshToken))
	sess, err := a.store.GetSessionByRefreshHash(r.Context(), refreshHash)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Недействительный refresh-токен", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if sess.RevokedAt != nil {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_EXPIRED", "Сессия отозвана", nil)
		return
	}
	refreshExpiresAt, err := store.ParseTime(sess.RefreshExpiresAt)
	if err != nil || !time.Now().Before(refreshExpiresAt) {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_EXPIRED", "Срок действия refresh-токена истёк", nil)
		return
	}
	user, err := a.store.GetUserByID(r.Context(), sess.UserID)
	if err == store.ErrNotFound {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Недействительный refresh-токен", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if user.Status != "active" {
		_ = a.store.RevokeSession(r.Context(), sess.ID, "user_disabled")
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Учётная запись отключена", nil)
		return
	}

	tokens, err := a.newTokenPair()
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	rotated, err := a.store.RotateSession(
		r.Context(), sess.ID, refreshHash,
		security.HashToken(tokens.AccessToken), security.HashToken(tokens.RefreshToken),
		store.FormatTime(tokens.AccessExpiresAt), store.FormatTime(tokens.RefreshExpiresAt),
		store.Now(),
	)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if !rotated {
		// Reuse of an already rotated refresh token is a token-family
		// compromise signal: revoke the session and close its live WS.
		_ = a.store.RevokeSession(r.Context(), sess.ID, "refresh_reuse")
		_ = a.store.Audit(r.Context(), a.auditEntry(r, sess.UserID,
			"auth.refresh_reuse", "session", sess.ID, nil))
		a.closeWSSession(sess.UserID, sess.ID, "refresh token reuse")
		a.logger.Warn("refresh token reuse detected",
			"session_id", sess.ID, "user_id", sess.UserID,
			"request_id", requestIDFrom(r.Context()))
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Недействительный refresh-токен", nil)
		return
	}

	a.writeJSON(w, r, http.StatusOK, refreshResponse{
		AccessToken:        tokens.AccessToken,
		RefreshToken:       tokens.RefreshToken,
		TokenType:          "Bearer",
		AccessExpiresIn:    int64(a.cfg.AccessTokenTTL.Seconds()),
		RefreshExpiresIn:   int64(a.cfg.RefreshTokenTTL.Seconds()),
		MustChangePassword: user.MustChangePassword,
	})
}

type logoutRequest struct {
	RefreshToken string `json:"refresh_token"`
}

func (a *App) handleLogout(w http.ResponseWriter, r *http.Request) {
	var sess *store.Session

	if header := strings.TrimSpace(r.Header.Get("Authorization")); header != "" {
		scheme, token, ok := strings.Cut(header, " ")
		if ok && strings.EqualFold(scheme, "Bearer") && strings.TrimSpace(token) != "" {
			found, err := a.store.GetSessionByAccessHash(r.Context(), security.HashToken(strings.TrimSpace(token)))
			if err != nil && err != store.ErrNotFound {
				a.internalError(w, r, err)
				return
			}
			if err == nil {
				sess = &found
			}
		}
	}

	if sess == nil {
		var req logoutRequest
		if apiErr := decodeOptionalJSON(w, r, &req); apiErr != nil {
			a.fail(w, r, apiErr)
			return
		}
		if strings.TrimSpace(req.RefreshToken) != "" {
			found, err := a.store.GetSessionByRefreshHash(r.Context(), security.HashToken(strings.TrimSpace(req.RefreshToken)))
			if err != nil && err != store.ErrNotFound {
				a.internalError(w, r, err)
				return
			}
			if err == nil {
				sess = &found
			}
		}
	}

	if sess == nil {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID",
			"Требуется Bearer или refresh-токен", nil)
		return
	}

	if sess.RevokedAt == nil {
		if err := a.store.RevokeSession(r.Context(), sess.ID, "logout"); err != nil {
			a.internalError(w, r, err)
			return
		}
		audit := a.auditEntry(r, sess.UserID, "auth.logout", "session", sess.ID, nil)
		if err := a.store.Audit(r.Context(), audit); err != nil {
			a.logger.Error("write logout audit", "error", err, "request_id", requestIDFrom(r.Context()))
		}
	}
	a.closeWSSession(sess.UserID, sess.ID, "logout")
	w.WriteHeader(http.StatusNoContent)
}

// ---------------------------------------------------------------------------
// Current user

func (a *App) handleMe(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	a.writeJSON(w, r, http.StatusOK, map[string]any{"user": makeUserView(user)})
}

type updateMeRequest struct {
	RDPHost    *string `json:"rdp_host"`
	RDPPort    *int    `json:"rdp_port"`
	RDPEnabled *bool   `json:"rdp_enabled"`
	Hostname   *string `json:"hostname"`
}

// handleUpdateMe lets a user opt in to RDP support and set the hostname shown
// to administrators. Role, status, contacts and administrative fields are not
// mutable here.
func (a *App) handleUpdateMe(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req updateMeRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	if req.RDPHost == nil && req.RDPPort == nil && req.RDPEnabled == nil && req.Hostname == nil {
		a.fail(w, r, validationError(map[string]string{
			"body": "разрешены только rdp_host, rdp_port, rdp_enabled и hostname",
		}))
		return
	}

	fields := map[string]string{}
	changed := make([]string, 0, 4)
	oldHost, oldPort, oldEnabled, oldHostname := user.RDPHost, user.RDPPort, user.RDPEnabled, user.Hostname
	rdpHost, rdpPort, rdpEnabled, hostname := oldHost, oldPort, oldEnabled, oldHostname

	if req.RDPHost != nil {
		value := strings.TrimSpace(*req.RDPHost)
		if fieldErr := validateRDPHostField(value); fieldErr != "" {
			fields["rdp_host"] = fieldErr
		}
		rdpHost = value
		changed = append(changed, "rdp_host")
	}
	if req.RDPPort != nil {
		if *req.RDPPort < 1 || *req.RDPPort > 65535 {
			fields["rdp_port"] = "порт должен быть в диапазоне 1–65535"
		}
		rdpPort = *req.RDPPort
		changed = append(changed, "rdp_port")
	}
	if req.RDPEnabled != nil {
		rdpEnabled = *req.RDPEnabled
		changed = append(changed, "rdp_enabled")
	}
	if req.Hostname != nil {
		value := strings.TrimSpace(*req.Hostname)
		if fieldErr := validateHostnameField(value); fieldErr != "" {
			fields["hostname"] = fieldErr
		}
		hostname = value
		changed = append(changed, "hostname")
	}
	if rdpEnabled && rdpHost == "" {
		fields["rdp_host"] = "для включения RDP укажите rdp_host"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	audit := a.auditEntry(r, user.ID, "user.rdp_updated", "user", user.ID, map[string]any{
		"fields":      changed,
		"rdp_host":    rdpHost,
		"rdp_port":    rdpPort,
		"rdp_enabled": rdpEnabled,
		"hostname":    hostname,
		"old": map[string]any{
			"rdp_host": oldHost, "rdp_port": oldPort,
			"rdp_enabled": oldEnabled, "hostname": oldHostname,
		},
		"new": map[string]any{
			"rdp_host": rdpHost, "rdp_port": rdpPort,
			"rdp_enabled": rdpEnabled, "hostname": hostname,
		},
	})
	updated, err := a.store.UpdateRDPProfile(
		r.Context(), user.ID, rdpHost, hostname, rdpPort, rdpEnabled, audit,
	)
	if err != nil {
		if errors.Is(err, store.ErrNotFound) {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Пользователь не найден", nil)
			return
		}
		a.internalError(w, r, err)
		return
	}
	a.logger.Info("user updated RDP profile",
		"user_id", user.ID, "fields", strings.Join(changed, ","),
		"request_id", requestIDFrom(r.Context()),
	)
	a.writeJSON(w, r, http.StatusOK, map[string]any{"user": makeUserView(updated)})
}

type changePasswordRequest struct {
	CurrentPassword string `json:"current_password"`
	NewPassword     string `json:"new_password"`
}

func (a *App) handleChangePassword(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	sess, _ := sessionFrom(r.Context())

	var req changePasswordRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	fields := map[string]string{}
	if req.CurrentPassword == "" {
		fields["current_password"] = "текущий пароль обязателен"
	}
	if err := security.ValidatePassword(req.NewPassword); err != nil {
		fields["new_password"] = err.Error()
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	valid, err := security.VerifyPassword(user.PasswordHash, req.CurrentPassword)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if !valid {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Неверный текущий пароль", nil)
		return
	}
	newHash, err := security.HashPassword(req.NewPassword)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	audit := a.auditEntry(r, user.ID, "auth.password_changed", "user", user.ID, nil)
	if err := a.store.UpdatePassword(r.Context(), user.ID, newHash, sess.ID, audit); err != nil {
		if errors.Is(err, store.ErrNotFound) {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Пользователь не найден", nil)
			return
		}
		a.internalError(w, r, err)
		return
	}
	a.closeWSUserExcept(user.ID, sess.ID, "password changed")
	a.logger.Info("password changed", "user_id", user.ID, "request_id", requestIDFrom(r.Context()))
	w.WriteHeader(http.StatusNoContent)
}

// ---------------------------------------------------------------------------
// Brief user directory

func (a *App) handleUsers(w http.ResponseWriter, r *http.Request) {
	users, err := a.store.ListDirectoryUsers(r.Context(), r.URL.Query().Get("query"), 500)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	views := make([]briefUserView, 0, len(users))
	for _, user := range users {
		views = append(views, makeBriefUserView(user))
	}
	a.writeJSON(w, r, http.StatusOK, map[string]any{"users": views})
}

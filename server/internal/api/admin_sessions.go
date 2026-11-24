package api

import (
	"errors"
	"net/http"
	"strings"

	"lanchat/server/internal/store"
)

// handleAdminListUserSessions returns session/device history for the target
// user, including revoked sessions so an administrator can see why and when a
// device was logged out.
func (a *App) handleAdminListUserSessions(w http.ResponseWriter, r *http.Request) {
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
	current, _ := sessionFrom(r.Context())

	details, err := a.store.ListUserSessions(r.Context(), target.ID)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	items := make([]sessionView, 0, len(details))
	for _, detail := range details {
		items = append(items, makeSessionView(detail, current.ID))
	}
	a.writeJSON(w, r, http.StatusOK, map[string]any{
		"user_id": target.ID,
		"items":   items,
	})
}

// handleAdminRevokeUserSession revokes one session, but only when it belongs to
// the user in the path. A mismatch is reported as 404 so an administrator
// cannot use this endpoint to probe sessions of another account (IDOR).
func (a *App) handleAdminRevokeUserSession(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	sessionID := strings.TrimSpace(r.PathValue("sessionId"))
	if sessionID == "" {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Сессия не найдена", nil)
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

	audit := a.auditEntry(r, actor.ID, "admin.session_revoked", "session", sessionID, map[string]any{
		"user_id":  target.ID,
		"username": target.Username,
	})
	found, err := a.store.RevokeUserSession(r.Context(), target.ID, sessionID, "admin_revoked", audit)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if !found {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Сессия не найдена", nil)
		return
	}

	a.closeWSSession(target.ID, sessionID, "admin revoked session")
	a.logger.Info("admin revoked user session",
		"actor_id", actor.ID, "user_id", target.ID, "session_id", sessionID,
		"request_id", requestIDFrom(r.Context()),
	)
	w.WriteHeader(http.StatusNoContent)
}

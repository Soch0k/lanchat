package api

import (
	"net/http"
	"strings"

	"lanchat/server/internal/store"
)

type sessionView struct {
	ID            string  `json:"id"`
	UserID        string  `json:"user_id"`
	DeviceID      *string `json:"device_id"`
	DeviceName    string  `json:"device_name"`
	Platform      string  `json:"platform"`
	AppVersion    string  `json:"app_version"`
	IPAddress     string  `json:"ip_address"`
	Hostname      *string `json:"hostname"`
	CreatedAt     string  `json:"created_at"`
	LastSeenAt    *string `json:"last_seen_at"`
	ExpiresAt     string  `json:"expires_at"`
	RevokedAt     *string `json:"revoked_at"`
	RevokedReason *string `json:"revoked_reason"`
	Current       bool    `json:"current"`
}

func makeSessionView(detail store.SessionDetail, currentSessionID string) sessionView {
	deviceName := detail.DeviceName
	if deviceName == "" {
		deviceName = "Неизвестное устройство"
	}
	platform := detail.Platform
	if platform == "" {
		platform = "unknown"
	}
	lastSeen := detail.LastUsedAt
	if lastSeen == nil {
		lastSeen = detail.DeviceLastSeenAt
	}
	var revokedReason *string
	if detail.RevokedAt != nil {
		reason := detail.RevokedReason
		revokedReason = &reason
	}
	return sessionView{
		ID:            detail.ID,
		UserID:        detail.UserID,
		DeviceID:      detail.DeviceID,
		DeviceName:    deviceName,
		Platform:      platform,
		AppVersion:    detail.AppVersion,
		IPAddress:     detail.IP,
		CreatedAt:     detail.CreatedAt,
		LastSeenAt:    lastSeen,
		ExpiresAt:     detail.RefreshExpiresAt,
		RevokedAt:     detail.RevokedAt,
		RevokedReason: revokedReason,
		Current:       detail.ID == currentSessionID,
	}
}

func (a *App) handleListSessions(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	current, _ := sessionFrom(r.Context())

	details, err := a.store.ListUserSessions(r.Context(), user.ID)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	items := make([]sessionView, 0, len(details))
	for _, detail := range details {
		items = append(items, makeSessionView(detail, current.ID))
	}
	a.writeJSON(w, r, http.StatusOK, map[string]any{"items": items})
}

func (a *App) handleRevokeSession(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	current, _ := sessionFrom(r.Context())

	sessionID := strings.TrimSpace(r.PathValue("id"))
	if sessionID == "" {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Сессия не найдена", nil)
		return
	}
	audit := a.auditEntry(r, user.ID, "auth.session_revoked", "session", sessionID, map[string]any{
		"current": sessionID == current.ID,
	})
	found, err := a.store.RevokeUserSession(r.Context(), user.ID, sessionID, "user_revoked", audit)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if !found {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Сессия не найдена", nil)
		return
	}
	a.closeWSSession(user.ID, sessionID, "session revoked")
	w.WriteHeader(http.StatusNoContent)
}

package api

import (
	"context"
	"net/http"
	"strings"
	"time"

	"lanchat/server/internal/security"
	"lanchat/server/internal/store"
)

func userFrom(ctx context.Context) (store.User, bool) {
	user, ok := ctx.Value(userKey).(store.User)
	return user, ok
}

func sessionFrom(ctx context.Context) (store.Session, bool) {
	sess, ok := ctx.Value(sessionKey).(store.Session)
	return sess, ok
}

// requireAuth validates the opaque Bearer access token on every request.
func (a *App) requireAuth(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		header := strings.TrimSpace(r.Header.Get("Authorization"))
		scheme, token, ok := strings.Cut(header, " ")
		if !ok || !strings.EqualFold(scheme, "Bearer") || strings.TrimSpace(token) == "" {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
			return
		}

		sess, err := a.store.GetSessionByAccessHash(r.Context(), security.HashToken(strings.TrimSpace(token)))
		if err == store.ErrNotFound {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Недействительный токен", nil)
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
		expiresAt, err := store.ParseTime(sess.AccessExpiresAt)
		if err != nil || !time.Now().Before(expiresAt) {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_EXPIRED", "Срок действия токена истёк", nil)
			return
		}

		user, err := a.store.GetUserByID(r.Context(), sess.UserID)
		if err == store.ErrNotFound {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Недействительный токен", nil)
			return
		}
		if err != nil {
			a.internalError(w, r, err)
			return
		}
		if user.Status != "active" {
			a.writeError(w, r, http.StatusForbidden, "FORBIDDEN", "Учётная запись отключена", nil)
			return
		}
		if user.MustChangePassword && !passwordChangeAllowed(r) {
			a.writeError(w, r, http.StatusForbidden, "PASSWORD_CHANGE_REQUIRED",
				"Необходимо сменить временный пароль", nil)
			return
		}

		ctx := context.WithValue(r.Context(), userKey, user)
		ctx = context.WithValue(ctx, sessionKey, sess)
		next.ServeHTTP(w, r.WithContext(ctx))
	})
}

func passwordChangeAllowed(r *http.Request) bool {
	switch {
	case r.Method == http.MethodGet && r.URL.Path == "/api/v1/me":
		return true
	case r.Method == http.MethodPost && r.URL.Path == "/api/v1/me/password":
		return true
	default:
		return false
	}
}

// requireAdmin builds on requireAuth and checks the admin role.
func (a *App) requireAdmin(next http.Handler) http.Handler {
	return a.requireAuth(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		user, ok := userFrom(r.Context())
		if !ok {
			a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
			return
		}
		if user.Role != "admin" {
			a.writeError(w, r, http.StatusForbidden, "FORBIDDEN", "Недостаточно прав", nil)
			return
		}
		if !a.allowUserRequest(w, r, a.adminLimiter) {
			return
		}
		next.ServeHTTP(w, r)
	}))
}

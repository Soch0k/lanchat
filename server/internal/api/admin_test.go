package api_test

import (
	"context"
	"database/sql"
	"net/http"
	"strings"
	"testing"
)

func createAdminTestUser(t *testing.T, env *testEnv, adminToken, username, password string) string {
	t.Helper()
	status, data, _ := env.request("POST", "/api/v1/admin/users", map[string]any{
		"username":           username,
		"full_name":          "Тестовый Пользователь",
		"role":               "employee",
		"temporary_password": password,
	}, adminToken, "")
	if status != http.StatusCreated {
		t.Fatalf("create user %s status = %d, body = %s", username, status, data)
	}
	created := decode[struct {
		User struct {
			ID string `json:"id"`
		} `json:"user"`
	}](t, data)
	if created.User.ID == "" {
		t.Fatalf("create user %s: empty id, body = %s", username, data)
	}
	return created.User.ID
}

func TestAdminResetPassword(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	adminToken := adminLogin.AccessToken

	const oldPassword = "temporary-pass-123"
	userID := createAdminTestUser(t, env, adminToken, "petrov", oldPassword)

	status, userLogin, data := env.login("petrov", oldPassword)
	if status != http.StatusOK {
		t.Fatalf("user login = %d, body = %s", status, data)
	}
	oldAccess, oldRefresh := userLogin.AccessToken, userLogin.RefreshToken

	const newPassword = "reset-password-456"
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+userID+"/reset-password",
		map[string]any{"temporary_password": newPassword}, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("reset password status = %d, body = %s", status, data)
	}
	reset := decode[struct {
		TemporaryPassword  string `json:"temporary_password"`
		MustChangePassword bool   `json:"must_change_password"`
		User               struct {
			ID                 string `json:"id"`
			Status             string `json:"status"`
			MustChangePassword bool   `json:"must_change_password"`
		} `json:"user"`
	}](t, data)
	if reset.TemporaryPassword != newPassword || !reset.MustChangePassword ||
		reset.User.ID != userID || reset.User.Status != "active" || !reset.User.MustChangePassword {
		t.Fatalf("unexpected reset response: %s", data)
	}

	// Old password and every old token stop working.
	if status, _, _ := env.login("petrov", oldPassword); status != http.StatusUnauthorized {
		t.Fatalf("old password login status = %d, want 401", status)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, oldAccess, ""); status != http.StatusUnauthorized {
		t.Fatalf("old access status = %d, want 401", status)
	}
	if status, _, _ := env.request("POST", "/api/v1/auth/refresh",
		map[string]any{"refresh_token": oldRefresh}, "", ""); status != http.StatusUnauthorized {
		t.Fatalf("old refresh status = %d, want 401", status)
	}

	status, newLogin, data := env.login("petrov", newPassword)
	if status != http.StatusOK || !newLogin.MustChangePassword {
		t.Fatalf("new password login = %d, must_change=%v, body = %s",
			status, newLogin.MustChangePassword, data)
	}
	if status, data, _ := env.request("GET", "/api/v1/me", nil, newLogin.AccessToken, ""); status != http.StatusOK {
		t.Fatalf("me with temp password status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/users", nil, newLogin.AccessToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("protected endpoint with temp password status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "PASSWORD_CHANGE_REQUIRED" {
		t.Fatalf("unexpected must-change error: %s", data)
	}

	var mustChange int
	var changedAt sql.NullString
	if err := env.database.QueryRowContext(context.Background(),
		`SELECT must_change_password, password_changed_at FROM users WHERE id = ?`, userID,
	).Scan(&mustChange, &changedAt); err != nil {
		t.Fatalf("query password state: %v", err)
	}
	if mustChange != 1 || !changedAt.Valid || changedAt.String == "" {
		t.Fatalf("must_change_password=%d password_changed_at=%v", mustChange, changedAt)
	}
	var revoked int
	if err := env.database.QueryRowContext(context.Background(),
		`SELECT COUNT(*) FROM sessions WHERE user_id = ? AND revoked_reason = 'password_reset' AND revoked_at IS NOT NULL`,
		userID,
	).Scan(&revoked); err != nil {
		t.Fatalf("query revoked sessions: %v", err)
	}
	if revoked == 0 {
		t.Fatal("reset password did not revoke old sessions")
	}

	// An omitted body generates a 16-character temporary password.
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+userID+"/reset-password", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("generated reset status = %d, body = %s", status, data)
	}
	generated := decode[struct {
		TemporaryPassword string `json:"temporary_password"`
	}](t, data)
	if len(generated.TemporaryPassword) != 16 {
		t.Fatalf("generated password length = %d, want 16", len(generated.TemporaryPassword))
	}
	if status, generatedLogin, _ := env.login("petrov", generated.TemporaryPassword); status != http.StatusOK || !generatedLogin.MustChangePassword {
		t.Fatalf("generated password login = %d, must_change=%v", status, generatedLogin.MustChangePassword)
	}

	// Validation and conflict paths.
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+userID+"/reset-password",
		map[string]any{"temporary_password": "short"}, adminToken, ""); status != http.StatusUnprocessableEntity {
		t.Fatalf("short temporary password status = %d, want 422", status)
	}
	if status, _, _ := env.request("POST", "/api/v1/admin/users/does-not-exist/reset-password",
		nil, adminToken, ""); status != http.StatusNotFound {
		t.Fatalf("unknown user reset status = %d, want 404", status)
	}
	adminID := adminLogin.User.ID
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+adminID+"/reset-password",
		nil, adminToken, ""); status != http.StatusConflict {
		t.Fatalf("self reset status = %d, want 409", status)
	}

	// Audit contains the action but neither password.
	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?action=admin.password_reset&limit=100", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("audit status = %d, body = %s", status, auditData)
	}
	audit := decode[struct {
		Items []struct {
			Action string `json:"action"`
		} `json:"items"`
	}](t, auditData)
	if len(audit.Items) < 2 {
		t.Fatalf("expected password reset audit entries, got %s", auditData)
	}
	for _, secret := range []string{oldPassword, newPassword, generated.TemporaryPassword, oldAccess, oldRefresh} {
		if secret != "" && strings.Contains(string(auditData), secret) {
			t.Errorf("audit contains reset secret")
		}
	}
}

func TestAdminRevokeSessionsAndDisableEnable(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	adminToken := adminLogin.AccessToken

	const password = "temporary-pass-123"
	userID := createAdminTestUser(t, env, adminToken, "sidorov", password)
	status, userLogin, data := env.login("sidorov", password)
	if status != http.StatusOK {
		t.Fatalf("user login = %d, body = %s", status, data)
	}

	// Revoke all sessions without disabling the account.
	status, body, _ := env.request("POST", "/api/v1/admin/users/"+userID+"/revoke-sessions", nil, adminToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("revoke sessions status = %d, body = %s", status, body)
	}
	if len(body) != 0 {
		t.Fatalf("revoke sessions returned a body: %s", body)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, userLogin.AccessToken, ""); status != http.StatusUnauthorized {
		t.Fatalf("me after revoke status = %d, want 401", status)
	}
	status, userLogin, data = env.login("sidorov", password)
	if status != http.StatusOK {
		t.Fatalf("login after revoke = %d, body = %s", status, data)
	}

	// Semantic disable revokes the new session and blocks login.
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+userID+"/disable", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("disable status = %d, body = %s", status, data)
	}
	disabled := decode[struct {
		User struct {
			Status string `json:"status"`
		} `json:"user"`
	}](t, data)
	if disabled.User.Status != "disabled" {
		t.Fatalf("unexpected disabled user: %s", data)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, userLogin.AccessToken, ""); status != http.StatusUnauthorized {
		t.Fatalf("me after disable status = %d, want 401", status)
	}
	if status, _, _ := env.login("sidorov", password); status != http.StatusUnauthorized {
		t.Fatalf("disabled login status = %d, want 401", status)
	}
	// Idempotent repeat.
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+userID+"/disable", nil, adminToken, ""); status != http.StatusOK {
		t.Fatalf("second disable status = %d, want 200", status)
	}

	// Enable restores login; sessions are not resurrected.
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+userID+"/enable", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("enable status = %d, body = %s", status, data)
	}
	enabled := decode[struct {
		User struct {
			Status string `json:"status"`
		} `json:"user"`
	}](t, data)
	if enabled.User.Status != "active" {
		t.Fatalf("unexpected enabled user: %s", data)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, userLogin.AccessToken, ""); status != http.StatusUnauthorized {
		t.Fatalf("revoked session resurrected after enable: status = %d", status)
	}
	status, userLogin, data = env.login("sidorov", password)
	if status != http.StatusOK {
		t.Fatalf("login after enable = %d, body = %s", status, data)
	}

	// Non-admin and self/unknown target guards.
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+userID+"/revoke-sessions", nil, userLogin.AccessToken, ""); status != http.StatusForbidden {
		t.Fatalf("non-admin revoke status = %d, want 403", status)
	}
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+userID+"/disable", nil, userLogin.AccessToken, ""); status != http.StatusForbidden {
		t.Fatalf("non-admin disable status = %d, want 403", status)
	}
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+userID+"/enable", nil, userLogin.AccessToken, ""); status != http.StatusForbidden {
		t.Fatalf("non-admin enable status = %d, want 403", status)
	}
	if status, _, _ := env.request("POST", "/api/v1/admin/users/does-not-exist/disable", nil, adminToken, ""); status != http.StatusNotFound {
		t.Fatalf("unknown disable status = %d, want 404", status)
	}
	if status, _, _ := env.request("POST", "/api/v1/admin/users/"+adminLogin.User.ID+"/disable", nil, adminToken, ""); status != http.StatusConflict {
		t.Fatalf("self disable status = %d, want 409", status)
	}

	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?limit=200", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("audit status = %d, body = %s", status, auditData)
	}
	for _, action := range []string{"admin.sessions_revoked", "admin.user_disabled", "admin.user_enabled"} {
		if !strings.Contains(string(auditData), `"`+action+`"`) {
			t.Errorf("audit missing %s", action)
		}
	}
}

func TestAdminStatus(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	adminToken := adminLogin.AccessToken

	const userPassword = "temporary-pass-123"
	userID := createAdminTestUser(t, env, adminToken, "ivanov", userPassword)
	status, userLogin, data := env.login("ivanov", userPassword)
	if status != http.StatusOK {
		t.Fatalf("user login = %d, body = %s", status, data)
	}

	status, data, _ = env.request("POST", "/api/v1/chats", map[string]any{
		"type":       "direct",
		"member_ids": []string{userID},
	}, adminToken, "")
	if status != http.StatusCreated && status != http.StatusOK {
		t.Fatalf("create chat status = %d, body = %s", status, data)
	}
	chat := decode[struct {
		ID string `json:"id"`
	}](t, data)
	if chat.ID == "" {
		t.Fatalf("create chat returned no id: %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/chats/"+chat.ID+"/messages", map[string]any{
		"client_msg_id": "11111111-1111-4111-8111-111111111111",
		"text":          "hello",
	}, adminToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send message status = %d, body = %s", status, data)
	}

	status, data, _ = env.request("GET", "/api/v1/admin/status", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin status = %d, body = %s", status, data)
	}
	view := decode[struct {
		Status        string `json:"status"`
		Version       string `json:"version"`
		Protocol      int    `json:"protocol"`
		ServerEpoch   string `json:"server_epoch"`
		UptimeSeconds int64  `json:"uptime_seconds"`
		StartedAt     string `json:"started_at"`
		Time          string `json:"time"`
		DB            string `json:"db"`
		Storage       string `json:"storage"`
		Disk          struct {
			FreeBytes  int64 `json:"free_bytes"`
			TotalBytes int64 `json:"total_bytes"`
			UsedBytes  int64 `json:"used_bytes"`
		} `json:"disk"`
		Counts struct {
			Users          int64 `json:"users"`
			ActiveUsers    int64 `json:"active_users"`
			DisabledUsers  int64 `json:"disabled_users"`
			Chats          int64 `json:"chats"`
			Messages       int64 `json:"messages"`
			ActiveSessions int64 `json:"active_sessions"`
		} `json:"counts"`
		Cleanup struct {
			Running bool    `json:"running"`
			LastAt  *string `json:"last_at"`
			NextAt  string  `json:"next_at"`
		} `json:"cleanup"`
		TLS struct {
			Enabled           bool   `json:"enabled"`
			FingerprintSHA256 string `json:"fingerprint_sha256"`
		} `json:"tls"`
	}](t, data)

	if view.Status != "ok" || view.Version == "" || view.Protocol != 2 || view.ServerEpoch == "" {
		t.Fatalf("unexpected status summary: %s", data)
	}
	if view.UptimeSeconds < 0 || view.StartedAt == "" || view.Time == "" {
		t.Fatalf("unexpected uptime/time: %s", data)
	}
	if view.DB != "ok" || view.Storage != "ok" {
		t.Fatalf("unexpected db/storage status: %s", data)
	}
	if view.Disk.TotalBytes <= 0 || view.Disk.FreeBytes < 0 || view.Disk.UsedBytes < 0 {
		t.Fatalf("unexpected disk stats: %s", data)
	}
	if view.Counts.Users != 2 || view.Counts.ActiveUsers != 2 || view.Counts.DisabledUsers != 0 ||
		view.Counts.Chats != 1 || view.Counts.Messages != 1 || view.Counts.ActiveSessions != 2 {
		t.Fatalf("unexpected counts: %s", data)
	}
	if view.Cleanup.Running || view.Cleanup.NextAt == "" {
		t.Fatalf("unexpected cleanup state: %s", data)
	}
	if view.TLS.Enabled || view.TLS.FingerprintSHA256 != "" {
		t.Fatalf("unexpected TLS state in HTTP test env: %s", data)
	}
	if status, _, _ := env.request("GET", "/api/v1/admin/status", nil, userLogin.AccessToken, ""); status != http.StatusForbidden {
		t.Fatalf("non-admin status = %d, want 403", status)
	}
	for _, secret := range []string{adminLogin.AccessToken, adminLogin.RefreshToken, userLogin.AccessToken, userPassword} {
		if secret != "" && strings.Contains(string(data), secret) {
			t.Errorf("admin status contains a secret")
		}
	}
}

func TestAdminUserSessionsAndIDOR(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	adminToken := adminLogin.AccessToken

	const passwordA = "temporary-pass-aaa"
	const passwordB = "temporary-pass-bbb"
	userA := createAdminTestUser(t, env, adminToken, "alpha", passwordA)
	userB := createAdminTestUser(t, env, adminToken, "beta", passwordB)
	status, loginA, data := env.login("alpha", passwordA)
	if status != http.StatusOK {
		t.Fatalf("login alpha = %d, body = %s", status, data)
	}
	status, loginB, data := env.login("beta", passwordB)
	if status != http.StatusOK {
		t.Fatalf("login beta = %d, body = %s", status, data)
	}

	type sessionsResponse struct {
		UserID string `json:"user_id"`
		Items  []struct {
			ID            string  `json:"id"`
			UserID        string  `json:"user_id"`
			DeviceName    string  `json:"device_name"`
			RevokedAt     *string `json:"revoked_at"`
			RevokedReason *string `json:"revoked_reason"`
		} `json:"items"`
	}
	status, data, _ = env.request("GET", "/api/v1/admin/users/"+userA+"/sessions", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin list sessions A = %d, body = %s", status, data)
	}
	listA := decode[sessionsResponse](t, data)
	if listA.UserID != userA || len(listA.Items) == 0 {
		t.Fatalf("unexpected sessions A: %s", data)
	}
	sessionA := listA.Items[0].ID
	if sessionA == "" || listA.Items[0].UserID != userA || listA.Items[0].DeviceName == "" {
		t.Fatalf("unexpected session A details: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/admin/users/"+userB+"/sessions", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin list sessions B = %d, body = %s", status, data)
	}
	listB := decode[sessionsResponse](t, data)
	if len(listB.Items) == 0 {
		t.Fatalf("unexpected sessions B: %s", data)
	}
	sessionB := listB.Items[0].ID

	// Revoke one session of A.
	status, data, _ = env.request("DELETE", "/api/v1/admin/users/"+userA+"/sessions/"+sessionA, nil, adminToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("admin revoke session A = %d, body = %s", status, data)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, loginA.AccessToken, ""); status != http.StatusUnauthorized {
		t.Fatalf("me for A after revoke = %d, want 401", status)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, loginB.AccessToken, ""); status != http.StatusOK {
		t.Fatalf("me for B after revoking A = %d, want 200", status)
	}

	status, data, _ = env.request("GET", "/api/v1/admin/users/"+userA+"/sessions", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin list sessions A after revoke = %d, body = %s", status, data)
	}
	listA = decode[sessionsResponse](t, data)
	if len(listA.Items) == 0 || listA.Items[0].RevokedAt == nil ||
		listA.Items[0].RevokedReason == nil || *listA.Items[0].RevokedReason != "admin_revoked" {
		t.Fatalf("session A was not marked revoked: %s", data)
	}

	// IDOR: B's session cannot be revoked through A's path.
	status, data, _ = env.request("DELETE", "/api/v1/admin/users/"+userA+"/sessions/"+sessionB, nil, adminToken, "")
	if status != http.StatusNotFound {
		t.Fatalf("cross-user session revoke = %d, want 404, body = %s", status, data)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, loginB.AccessToken, ""); status != http.StatusOK {
		t.Fatalf("B's session was revoked by IDOR attempt: status = %d", status)
	}

	if status, _, _ := env.request("GET", "/api/v1/admin/users/"+userB+"/sessions", nil, loginB.AccessToken, ""); status != http.StatusForbidden {
		t.Fatalf("non-admin sessions list = %d, want 403", status)
	}
	if status, _, _ := env.request("DELETE", "/api/v1/admin/users/"+userB+"/sessions/"+sessionB, nil, loginB.AccessToken, ""); status != http.StatusForbidden {
		t.Fatalf("non-admin session revoke = %d, want 403", status)
	}
	if status, _, _ := env.request("GET", "/api/v1/admin/users/does-not-exist/sessions", nil, adminToken, ""); status != http.StatusNotFound {
		t.Fatalf("unknown user sessions = %d, want 404", status)
	}
	if status, _, _ := env.request("DELETE", "/api/v1/admin/users/"+userB+"/sessions/does-not-exist", nil, adminToken, ""); status != http.StatusNotFound {
		t.Fatalf("unknown session revoke = %d, want 404", status)
	}

	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?action=admin.session_revoked&limit=100", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("audit status = %d, body = %s", status, auditData)
	}
	if !strings.Contains(string(auditData), "admin.session_revoked") {
		t.Errorf("audit missing admin.session_revoked: %s", auditData)
	}
	for _, secret := range []string{loginA.AccessToken, loginB.AccessToken, passwordA, passwordB} {
		if strings.Contains(string(auditData), secret) {
			t.Errorf("session audit contains a secret")
		}
	}
}

func TestAdminDeleteUserSoftDelete(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	adminID := env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	adminToken := adminLogin.AccessToken

	const username = "to-delete"
	const password = "temporary-pass-123"
	userID := createAdminTestUser(t, env, adminToken, username, password)

	// Existing session must stop working after deletion.
	status, userLogin, data := env.login(username, password)
	if status != http.StatusOK {
		t.Fatalf("user login = %d, body = %s", status, data)
	}
	status, data, _ = env.request("DELETE", "/api/v1/admin/users/"+userID, nil, adminToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("delete user = %d, body = %s", status, data)
	}
	if status, _, _ := env.request("GET", "/api/v1/me", nil, userLogin.AccessToken, ""); status != http.StatusUnauthorized {
		t.Fatalf("deleted user access = %d, want 401", status)
	}
	if status, _, _ := env.login(username, password); status != http.StatusUnauthorized {
		t.Fatalf("deleted user login = %d, want 401", status)
	}

	var deletedAt sql.NullString
	var storedStatus, storedUsername, fullName string
	if err := env.database.QueryRowContext(context.Background(),
		`SELECT deleted_at, status, username, full_name FROM users WHERE id = ?`, userID,
	).Scan(&deletedAt, &storedStatus, &storedUsername, &fullName); err != nil {
		t.Fatalf("load deleted user: %v", err)
	}
	if !deletedAt.Valid || deletedAt.String == "" || storedStatus != "disabled" ||
		!strings.HasPrefix(storedUsername, "deleted-") || fullName != "Удалённый пользователь" {
		t.Fatalf("unexpected deleted row: deleted_at=%v status=%q username=%q full_name=%q",
			deletedAt, storedStatus, storedUsername, fullName)
	}

	// Deleted accounts disappear from directory and admin list.
	status, data, _ = env.request("GET", "/api/v1/users", nil, adminToken, "")
	if status != http.StatusOK || strings.Contains(string(data), userID) {
		t.Fatalf("directory contains deleted user: status=%d body=%s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/admin/users?query="+username, nil, adminToken, "")
	if status != http.StatusOK || strings.Contains(string(data), userID) {
		t.Fatalf("admin list contains deleted user: status=%d body=%s", status, data)
	}

	// Self-deletion is rejected explicitly.
	status, data, _ = env.request("DELETE", "/api/v1/admin/users/"+adminID, nil, adminToken, "")
	if status != http.StatusConflict {
		t.Fatalf("self delete = %d, body = %s", status, data)
	}
}

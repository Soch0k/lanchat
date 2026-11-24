package api_test

import (
	"context"
	"encoding/json"
	"net/http"
	"strconv"
	"strings"
	"testing"
	"time"

	"github.com/coder/websocket"

	"lanchat/server/internal/api"
	"lanchat/server/internal/config"
	"lanchat/server/internal/id"
	"lanchat/server/internal/store"
)

// fakeClock is shared with storage_test.go; it is injectable via api.Options.
func newFakeClock(now time.Time) *fakeClock {
	return &fakeClock{now: now}
}

func TestLoginRateLimitBurstLockoutReset(t *testing.T) {
	clock := newFakeClock(time.Now().UTC())
	env := newTestEnvWith(t, testBootstrapToken,
		func(cfg *config.Config) {
			cfg.LoginRateLimit = 3
			cfg.LoginLockout = 10 * time.Minute
		},
		func(opts *api.Options) { opts.Now = clock.Now },
	)
	env.bootstrapAdmin("admin", "admin-password-123")

	loginAttempt := func(password string) (int, errorBody, http.Header) {
		t.Helper()
		status, data, headers := env.request("POST", "/api/v1/auth/login", map[string]any{
			"username": "admin", "password": password, "device_name": "test",
		}, "", "")
		var body errorBody
		if len(data) > 0 {
			_ = jsonUnmarshal(data, &body)
		}
		return status, body, headers
	}

	for i := 0; i < 3; i++ {
		status, body, _ := loginAttempt("wrong-password")
		if status != http.StatusUnauthorized || body.Code != "AUTH_INVALID" {
			t.Fatalf("attempt %d = %d/%s, want 401 AUTH_INVALID", i+1, status, body.Code)
		}
	}

	status, body, headers := loginAttempt("wrong-password")
	if status != http.StatusTooManyRequests || body.Code != "RATE_LIMITED" {
		t.Fatalf("burst = %d/%s, want 429 RATE_LIMITED", status, body.Code)
	}
	retry, err := strconv.Atoi(headers.Get("Retry-After"))
	if err != nil || retry < 1 {
		t.Fatalf("Retry-After = %q, want positive integer", headers.Get("Retry-After"))
	}

	// A correct password must not bypass the lockout.
	if status, body, _ = loginAttempt("admin-password-123"); status != http.StatusTooManyRequests {
		t.Fatalf("correct password during lockout = %d/%s", status, body.Code)
	}

	clock.Advance(5 * time.Minute)
	if status, _, _ = loginAttempt("admin-password-123"); status != http.StatusTooManyRequests {
		t.Fatal("lockout ended too early")
	}
	clock.Advance(6 * time.Minute)
	if status, body, _ = loginAttempt("admin-password-123"); status != http.StatusOK {
		t.Fatalf("login after lockout = %d/%s, want 200", status, body.Code)
	}

	// A successful login clears both the IP and username counters. Two more
	// failures followed by success must restart the window from zero.
	for i := 0; i < 2; i++ {
		if status, _, _ = loginAttempt("wrong-password"); status != http.StatusUnauthorized {
			t.Fatalf("post-reset failure %d status = %d", i+1, status)
		}
	}
	if status, _, _ = loginAttempt("admin-password-123"); status != http.StatusOK {
		t.Fatal("successful login after reset did not work")
	}
	for i := 0; i < 3; i++ {
		if status, _, _ = loginAttempt("wrong-password"); status != http.StatusUnauthorized {
			t.Fatalf("counter was not reset on success: attempt %d = %d", i+1, status)
		}
	}
}

func TestLoginFailuresDoNotRevealAccountState(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, login, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d", status)
	}

	loginBody := func(username, password string) (int, errorBody) {
		t.Helper()
		status, data, _ := env.request("POST", "/api/v1/auth/login", map[string]any{
			"username": username, "password": password,
		}, "", "")
		var body errorBody
		_ = jsonUnmarshal(data, &body)
		return status, body
	}

	status, wrong := loginBody("admin", "wrong-password")
	if status != http.StatusUnauthorized || wrong.Code != "AUTH_INVALID" {
		t.Fatalf("wrong password = %d/%s", status, wrong.Code)
	}
	status, unknown := loginBody("ghost-user", "wrong-password")
	if status != http.StatusUnauthorized || unknown.Code != "AUTH_INVALID" {
		t.Fatalf("unknown user = %d/%s", status, unknown.Code)
	}
	if unknown.Message != wrong.Message {
		t.Fatalf("unknown user message %q differs from wrong password %q", unknown.Message, wrong.Message)
	}
	if strings.Contains(strings.ToLower(unknown.Message), "не найден") {
		t.Fatalf("unknown user message reveals account absence: %q", unknown.Message)
	}

	status, data, _ := env.request("POST", "/api/v1/admin/users", map[string]any{
		"username":           "disabled-user",
		"temporary_password": "disabled-pass-123",
		"role":               "employee",
	}, login.AccessToken, "")
	if status != http.StatusCreated {
		t.Fatalf("create disabled user = %d, body = %s", status, data)
	}
	created := decode[struct {
		User struct {
			ID string `json:"id"`
		} `json:"user"`
	}](t, data)
	status, data, _ = env.request("POST",
		"/api/v1/admin/users/"+created.User.ID+"/disable", nil, login.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("disable user = %d, body = %s", status, data)
	}

	status, disabled := loginBody("disabled-user", "disabled-pass-123")
	if status != http.StatusUnauthorized || disabled.Code != "AUTH_INVALID" {
		t.Fatalf("disabled user login = %d/%s", status, disabled.Code)
	}
	if disabled.Message != wrong.Message {
		t.Fatalf("disabled user message %q differs from wrong password %q", disabled.Message, wrong.Message)
	}
	if strings.Contains(strings.ToLower(disabled.Message), "отключена") {
		t.Fatalf("disabled user message reveals status: %q", disabled.Message)
	}
}

func TestBootstrapTTLExpiry(t *testing.T) {
	start := time.Date(2026, 11, 24, 10, 0, 0, 0, time.UTC)
	clock := newFakeClock(start)
	env := newTestEnvWith(t, testBootstrapToken,
		func(cfg *config.Config) { cfg.BootstrapTTL = 10 * time.Minute },
		func(opts *api.Options) { opts.Now = clock.Now },
	)
	if !env.bootstrap.Enabled {
		t.Fatal("bootstrap is not enabled")
	}

	clock.Advance(11 * time.Minute)
	status, data, _ := env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": env.bootstrapToken, "username": "admin", "password": "admin-password-123",
	}, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("expired bootstrap status = %d, body = %s", status, data)
	}
	if code := decode[errorBody](t, data).Code; code != "BOOTSTRAP_EXPIRED" {
		t.Fatalf("expired bootstrap code = %q, want BOOTSTRAP_EXPIRED", code)
	}

	// A wrong token remains a generic auth error even after expiry and does not
	// disclose the lifecycle state of the real token.
	status, data, _ = env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": "wrong-token", "username": "admin", "password": "admin-password-123",
	}, "", "")
	if code := decode[errorBody](t, data).Code; status != http.StatusUnauthorized || code != "AUTH_INVALID" {
		t.Fatalf("wrong token after expiry = %d/%s", status, code)
	}

	// Before the TTL the same token still works.
	clock.Set(start.Add(time.Minute))
	env.bootstrapAdmin("admin", "admin-password-123")
	status, data, _ = env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": env.bootstrapToken, "username": "other", "password": "another-password-123",
	}, "", "")
	if status != http.StatusConflict {
		t.Fatalf("bootstrap after admin = %d, body = %s", status, data)
	}
}

func TestPerUserRateLimits(t *testing.T) {
	clock := newFakeClock(time.Now().UTC())
	env := newTestEnvWith(t, testBootstrapToken,
		func(cfg *config.Config) {
			cfg.MessageRateLimit = 2
			cfg.UploadRateLimit = 2
			cfg.AdminRateLimit = 2
		},
		func(opts *api.Options) { opts.Now = clock.Now },
	)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, login, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("login = %d, body = %s", status, data)
	}
	token := login.AccessToken

	status, data, _ = env.request("GET", "/api/v1/chats", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("list chats = %d, body = %s", status, data)
	}
	saved := findChatByType(t, decode[chatPage](t, data), "saved")

	send := func() (int, http.Header, []byte) {
		t.Helper()
		status, data, headers := env.request("POST", "/api/v1/chats/"+saved.ID+"/messages", map[string]any{
			"client_msg_id": id.New(), "text": "rate limited",
		}, token, "")
		return status, headers, data
	}
	for i := 0; i < 2; i++ {
		if status, _, body := send(); status != http.StatusCreated {
			t.Fatalf("message %d = %d, body = %s", i+1, status, body)
		}
	}
	status, headers, body := send()
	if status != http.StatusTooManyRequests || decode[errorBody](t, body).Code != "RATE_LIMITED" {
		t.Fatalf("message burst = %d/%s", status, body)
	}
	if retry, err := strconv.Atoi(headers.Get("Retry-After")); err != nil || retry < 1 {
		t.Fatalf("message Retry-After = %q", headers.Get("Retry-After"))
	}
	clock.Advance(30 * time.Second)
	if status, _, body = send(); status != http.StatusCreated {
		t.Fatalf("message after refill = %d, body = %s", status, body)
	}

	startUpload := func(name string) (int, http.Header, []byte) {
		t.Helper()
		status, data, headers := env.request("POST", "/api/v1/uploads", map[string]any{
			"filename": name,
			"size":     1,
			"sha256":   strings.Repeat("a", 64),
			"mime":     "text/plain",
		}, token, "")
		return status, headers, data
	}
	for i := 0; i < 2; i++ {
		if status, _, body := startUpload("a.txt"); status != http.StatusCreated {
			t.Fatalf("upload %d = %d, body = %s", i+1, status, body)
		}
	}
	status, headers, body = startUpload("b.txt")
	if status != http.StatusTooManyRequests || decode[errorBody](t, body).Code != "RATE_LIMITED" {
		t.Fatalf("upload burst = %d/%s", status, body)
	}
	if retry, err := strconv.Atoi(headers.Get("Retry-After")); err != nil || retry < 1 {
		t.Fatalf("upload Retry-After = %q", headers.Get("Retry-After"))
	}

	for i := 0; i < 2; i++ {
		if status, _, body := env.request("GET", "/api/v1/admin/users", nil, token, ""); status != http.StatusOK {
			t.Fatalf("admin call %d = %d, body = %s", i+1, status, body)
		}
	}
	status, body, headers = env.request("GET", "/api/v1/admin/users", nil, token, "")
	if status != http.StatusTooManyRequests || decode[errorBody](t, body).Code != "RATE_LIMITED" {
		t.Fatalf("admin burst = %d/%s", status, body)
	}
	if retry, err := strconv.Atoi(headers.Get("Retry-After")); err != nil || retry < 1 {
		t.Fatalf("admin Retry-After = %q", headers.Get("Retry-After"))
	}
}

func TestAuditRetentionCleanup(t *testing.T) {
	now := time.Now().UTC()
	clock := newFakeClock(now)
	env := newTestEnvWith(t, testBootstrapToken,
		func(cfg *config.Config) { cfg.AuditRetentionDays = 30 },
		func(opts *api.Options) {
			opts.Now = clock.Now
			opts.AuditCleanupInterval = 25 * time.Millisecond
		},
	)
	env.bootstrapAdmin("admin", "admin-password-123")

	insert := func(auditID, action string, createdAt time.Time) {
		t.Helper()
		_, err := env.database.Exec(`
			INSERT INTO audit_log
				(id, action, target_type, target_id, ip, request_id, details_json, created_at)
			VALUES (?, ?, '', '', '', '', '{}', ?)`,
			auditID, action, store.FormatTime(createdAt))
		if err != nil {
			t.Fatalf("insert audit %s: %v", auditID, err)
		}
	}
	insert("audit-old", "test.old", now.Add(-31*24*time.Hour))
	insert("audit-boundary", "test.boundary", now.Add(-30*24*time.Hour))
	insert("audit-fresh", "test.fresh", now.Add(-29*24*time.Hour))

	deleted, err := env.app.CleanupAudit(context.Background())
	if err != nil {
		t.Fatalf("CleanupAudit: %v", err)
	}
	if deleted != 1 {
		t.Fatalf("deleted = %d, want 1", deleted)
	}
	for auditID, want := range map[string]int{
		"audit-old": 0, "audit-boundary": 1, "audit-fresh": 1,
	} {
		var count int
		if err := env.database.QueryRow(
			`SELECT COUNT(*) FROM audit_log WHERE id = ?`, auditID,
		).Scan(&count); err != nil {
			t.Fatalf("count %s: %v", auditID, err)
		}
		if count != want {
			t.Errorf("%s count = %d, want %d", auditID, count, want)
		}
	}

	// The background job runs once at startup and then on its interval.
	insert("audit-bg-old", "test.background", now.Add(-31*24*time.Hour))
	bgCtx, cancel := context.WithCancel(context.Background())
	env.app.StartBackground(bgCtx)
	defer func() {
		cancel()
		waitCtx, waitCancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer waitCancel()
		if err := env.app.WaitBackground(waitCtx); err != nil {
			t.Errorf("WaitBackground: %v", err)
		}
	}()

	deadline := time.Now().Add(3 * time.Second)
	for {
		var count int
		if err := env.database.QueryRow(
			`SELECT COUNT(*) FROM audit_log WHERE id = 'audit-bg-old'`,
		).Scan(&count); err != nil {
			t.Fatalf("count background audit: %v", err)
		}
		if count == 0 {
			break
		}
		if time.Now().After(deadline) {
			t.Fatal("background audit cleanup did not remove the old row")
		}
		time.Sleep(10 * time.Millisecond)
	}
}

func TestWebSocketRevokeClosesConnection(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d", status)
	}

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	wsURL := strings.Replace(env.server.URL, "http://", "ws://", 1) + "/api/v1/ws"

	dial := func(token string) *websocket.Conn {
		t.Helper()
		conn, _, err := websocket.Dial(ctx, wsURL, &websocket.DialOptions{
			HTTPHeader: http.Header{"Authorization": []string{"Bearer " + token}},
		})
		if err != nil {
			t.Fatalf("websocket dial: %v", err)
		}
		return conn
	}
	readHello := func(conn *websocket.Conn) string {
		t.Helper()
		_, payload, err := conn.Read(ctx)
		if err != nil {
			t.Fatalf("read hello: %v", err)
		}
		hello := decode[struct {
			Type      string `json:"type"`
			SessionID string `json:"session_id"`
		}](t, payload)
		if hello.Type != "hello" || hello.SessionID == "" {
			t.Fatalf("unexpected hello: %s", payload)
		}
		return hello.SessionID
	}
	expectClosed := func(conn *websocket.Conn) {
		t.Helper()
		_, _, err := conn.Read(ctx)
		if err == nil {
			t.Fatal("websocket stayed open after revoke")
		}
		if code := websocket.CloseStatus(err); code != 4403 {
			t.Fatalf("close status = %d, want 4403 (err=%v)", code, err)
		}
	}

	// Self-revoke via DELETE /me/sessions/{id}.
	adminConn := dial(adminLogin.AccessToken)
	defer adminConn.Close(websocket.StatusNormalClosure, "")
	adminSession := readHello(adminConn)
	status, data, _ := env.request("DELETE", "/api/v1/me/sessions/"+adminSession, nil, adminLogin.AccessToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("self revoke = %d, body = %s", status, data)
	}
	expectClosed(adminConn)

	// Admin revoke of another user's session.
	status, adminLogin, _ = env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin re-login = %d", status)
	}
	bobID, bobToken := env.createActiveUser(adminLogin.AccessToken, "bob", "bob-password-123")
	bobConn := dial(bobToken)
	defer bobConn.Close(websocket.StatusNormalClosure, "")
	bobSession := readHello(bobConn)
	status, data, _ = env.request("DELETE",
		"/api/v1/admin/users/"+bobID+"/sessions/"+bobSession, nil, adminLogin.AccessToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("admin session revoke = %d, body = %s", status, data)
	}
	expectClosed(bobConn)

	// Admin "revoke all sessions" closes the remaining connection too.
	status, bobLogin, _ := env.login("bob", "bob-password-123")
	if status != http.StatusOK {
		t.Fatalf("bob re-login = %d", status)
	}
	bobConn2 := dial(bobLogin.AccessToken)
	defer bobConn2.Close(websocket.StatusNormalClosure, "")
	readHello(bobConn2)
	status, data, _ = env.request("POST",
		"/api/v1/admin/users/"+bobID+"/revoke-sessions", nil, adminLogin.AccessToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("admin revoke all = %d, body = %s", status, data)
	}
	expectClosed(bobConn2)
}

// jsonUnmarshal keeps the hardening tests independent from encoding/json in
// the function signatures above.
func jsonUnmarshal(data []byte, dst any) error {
	return json.Unmarshal(data, dst)
}

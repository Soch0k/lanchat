package api_test

import (
	"bytes"
	"context"
	"database/sql"
	"encoding/json"
	"io"
	"log/slog"
	"math"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"lanchat/server/internal/api"
	"lanchat/server/internal/config"
	"lanchat/server/internal/db"
	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
	"lanchat/server/internal/version"
)

const testBootstrapToken = "test-bootstrap-token-123"

type testEnv struct {
	t              *testing.T
	server         *httptest.Server
	app            *api.App
	database       *sql.DB
	cfg            config.Config
	bootstrapToken string
	bootstrap      api.BootstrapState
}

func newTestEnv(t *testing.T, bootstrapToken string, storageOpts ...storage.Options) *testEnv {
	t.Helper()
	return newTestEnvWith(t, bootstrapToken, nil, nil, storageOpts...)
}

// newTestEnvWith allows hardening tests to override config and API options
// (fake clock, audit cleanup interval) without changing every existing test.
func newTestEnvWith(
	t *testing.T,
	bootstrapToken string,
	configureConfig func(*config.Config),
	configureOptions func(*api.Options),
	storageOpts ...storage.Options,
) *testEnv {
	t.Helper()
	dataDir := t.TempDir()
	database, err := db.Open(context.Background(), filepath.Join(dataDir, "lanchat.db"))
	if err != nil {
		t.Fatalf("open db: %v", err)
	}
	t.Cleanup(func() { _ = database.Close() })
	if _, err := db.Migrate(context.Background(), database); err != nil {
		t.Fatalf("migrate db: %v", err)
	}

	cfg := config.Config{
		HTTPAddr:        "127.0.0.1:0",
		DataDir:         dataDir,
		ServerName:      "Test LanChat",
		BootstrapToken:  bootstrapToken,
		Timezone:        "UTC",
		Location:        time.UTC,
		AccessTokenTTL:  config.AccessTokenTTL,
		RefreshTokenTTL: config.RefreshTokenTTL,
	}
	if configureConfig != nil {
		configureConfig(&cfg)
	}
	var opts storage.Options
	if len(storageOpts) > 0 {
		opts = storageOpts[0]
	}
	options := api.Options{
		Config:  cfg,
		Store:   store.New(database),
		Logger:  slog.New(slog.NewTextHandler(io.Discard, nil)),
		Storage: opts,
	}
	if configureOptions != nil {
		configureOptions(&options)
	}
	app, err := api.New(options)
	if err != nil {
		t.Fatalf("api.New: %v", err)
	}
	state, err := app.PrepareBootstrap(context.Background())
	if err != nil {
		t.Fatalf("PrepareBootstrap: %v", err)
	}
	server := httptest.NewServer(app.Handler())
	t.Cleanup(server.Close)

	return &testEnv{
		t:              t,
		server:         server,
		app:            app,
		database:       database,
		cfg:            cfg,
		bootstrapToken: state.Token,
		bootstrap:      state,
	}
}

func (e *testEnv) request(method, path string, body any, token, requestID string) (int, []byte, http.Header) {
	e.t.Helper()
	var reader io.Reader
	if body != nil {
		raw, err := json.Marshal(body)
		if err != nil {
			e.t.Fatalf("marshal request: %v", err)
		}
		reader = bytes.NewReader(raw)
	}
	req, err := http.NewRequest(method, e.server.URL+path, reader)
	if err != nil {
		e.t.Fatalf("new request: %v", err)
	}
	req.Header.Set("Content-Type", "application/json")
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	if requestID != "" {
		req.Header.Set("X-Request-ID", requestID)
	}
	resp, err := e.server.Client().Do(req)
	if err != nil {
		e.t.Fatalf("%s %s: %v", method, path, err)
	}
	defer resp.Body.Close()
	data, err := io.ReadAll(resp.Body)
	if err != nil {
		e.t.Fatalf("read response: %v", err)
	}
	return resp.StatusCode, data, resp.Header.Clone()
}

func decode[T any](t *testing.T, data []byte) T {
	t.Helper()
	var out T
	if err := json.Unmarshal(data, &out); err != nil {
		t.Fatalf("decode %s: %v", string(data), err)
	}
	return out
}

type errorBody struct {
	Code      string         `json:"code"`
	Message   string         `json:"message"`
	Details   map[string]any `json:"details"`
	RequestID string         `json:"request_id"`
}

type loginResult struct {
	User struct {
		ID                 string `json:"id"`
		Username           string `json:"username"`
		Role               string `json:"role"`
		MustChangePassword bool   `json:"must_change_password"`
	} `json:"user"`
	Server struct {
		Name        string `json:"name"`
		Version     string `json:"version"`
		Protocol    int    `json:"protocol"`
		ServerEpoch string `json:"server_epoch"`
	} `json:"server"`
	AccessToken        string `json:"access_token"`
	RefreshToken       string `json:"refresh_token"`
	AccessExpiresIn    int64  `json:"access_expires_in"`
	RefreshExpiresIn   int64  `json:"refresh_expires_in"`
	MustChangePassword bool   `json:"must_change_password"`
}

func (e *testEnv) bootstrapAdmin(username, password string) string {
	e.t.Helper()
	status, data, _ := e.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token":     e.bootstrapToken,
		"username":  username,
		"password":  password,
		"full_name": "Администратор Системы",
	}, "", "")
	if status != http.StatusCreated {
		e.t.Fatalf("bootstrap status = %d, body = %s", status, data)
	}
	out := decode[struct {
		User struct {
			ID   string `json:"id"`
			Role string `json:"role"`
		} `json:"user"`
	}](e.t, data)
	if out.User.ID == "" || out.User.Role != "admin" {
		e.t.Fatalf("unexpected bootstrap user: %s", data)
	}
	return out.User.ID
}

func (e *testEnv) login(username, password string) (int, loginResult, []byte) {
	e.t.Helper()
	status, data, _ := e.request("POST", "/api/v1/auth/login", map[string]any{
		"username":    username,
		"password":    password,
		"device_name": "test-device",
		"platform":    "linux",
		"app_version": "0.1.0",
	}, "", "")
	var out loginResult
	if len(data) > 0 {
		_ = json.Unmarshal(data, &out)
	}
	return status, out, data
}

func TestPublicEndpointsAndBootstrap(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)

	status, data, headers := env.request("GET", "/api/v1/health", nil, "", "req-health-1")
	if status != http.StatusOK {
		t.Fatalf("health status = %d, body = %s", status, data)
	}
	if headers.Get("X-Request-ID") != "req-health-1" {
		t.Errorf("X-Request-ID = %q, want echo", headers.Get("X-Request-ID"))
	}
	for _, header := range []string{"X-Content-Type-Options", "X-Frame-Options", "Content-Security-Policy", "Cache-Control"} {
		if headers.Get(header) == "" {
			t.Errorf("missing security header %s", header)
		}
	}
	health := decode[struct {
		Status  string `json:"status"`
		Version string `json:"version"`
		DB      string `json:"db"`
		Storage string `json:"storage"`
	}](t, data)
	if health.Status != "ok" || health.Version != version.Version || health.DB != "ok" || health.Storage != "ok" {
		t.Fatalf("unexpected health: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/server/info", nil, "", "")
	if status != http.StatusOK {
		t.Fatalf("server info status = %d, body = %s", status, data)
	}
	info := decode[struct {
		Name        string `json:"name"`
		Version     string `json:"version"`
		Protocol    int    `json:"protocol"`
		ServerEpoch string `json:"server_epoch"`
		Timezone    string `json:"timezone"`
		Quota       struct {
			QuotaBytes           int64 `json:"quota_bytes"`
			DailyExtraQuotaBytes int64 `json:"daily_extra_quota_bytes"`
			CleanupBytes         int64 `json:"cleanup_bytes"`
			QuotaEffectiveToday  int64 `json:"quota_effective_today"`
		} `json:"quota"`
	}](t, data)
	if info.Name != "Test LanChat" || info.Protocol != 2 || info.Version != version.Version || info.ServerEpoch == "" {
		t.Fatalf("unexpected server info: %s", data)
	}
	if info.Quota.QuotaBytes != 10<<30 || info.Quota.DailyExtraQuotaBytes != 3<<30 ||
		info.Quota.CleanupBytes != 1<<30 || info.Quota.QuotaEffectiveToday != 13<<30 {
		t.Fatalf("unexpected default quota: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/users", nil, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("unauthenticated users status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "AUTH_INVALID" {
		t.Fatalf("unexpected auth error: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/does-not-exist", nil, "", "req-404")
	if status != http.StatusNotFound {
		t.Fatalf("unknown path status = %d, body = %s", status, data)
	}
	errBody := decode[errorBody](t, data)
	if errBody.Code != "NOT_FOUND" || errBody.RequestID != "req-404" {
		t.Fatalf("unexpected 404 body: %s", data)
	}
	if strings.Contains(string(data), "404 page not found") {
		t.Fatalf("plain-text 404 leaked: %s", data)
	}

	status, data, headers = env.request("DELETE", "/api/v1/health", nil, "", "")
	if status != http.StatusMethodNotAllowed {
		t.Fatalf("method mismatch status = %d, body = %s", status, data)
	}
	if headers.Get("Allow") == "" {
		t.Errorf("405 response has no Allow header")
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "METHOD_NOT_ALLOWED" {
		t.Fatalf("unexpected 405 body: %s", data)
	}

	status, data, _ = env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": testBootstrapToken, "username": "admin", "password": "short",
	}, "", "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("short bootstrap password status = %d, body = %s", status, data)
	}

	status, data, _ = env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": "wrong-token", "username": "admin", "password": "admin-password-123",
	}, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("wrong bootstrap token status = %d, body = %s", status, data)
	}

	adminID := env.bootstrapAdmin("admin", "admin-password-123")
	if adminID == "" {
		t.Fatal("empty admin id")
	}

	status, data, _ = env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": env.bootstrapToken, "username": "another", "password": "another-password-123",
	}, "", "")
	if status != http.StatusConflict {
		t.Fatalf("repeat bootstrap status = %d, body = %s", status, data)
	}
}

func TestAuthRefreshLogoutAndAudit(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")

	status, _, _ := env.login("admin", "wrong-password")
	if status != http.StatusUnauthorized {
		t.Fatalf("wrong password status = %d", status)
	}
	status, login, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("login status = %d, body = %s", status, data)
	}
	if login.AccessToken == "" || login.RefreshToken == "" ||
		login.AccessExpiresIn <= 0 || login.RefreshExpiresIn <= 0 ||
		login.MustChangePassword || login.User.Role != "admin" || login.Server.ServerEpoch == "" {
		t.Fatalf("unexpected login response: %s", data)
	}

	status, me, _ := env.request("GET", "/api/v1/me", nil, login.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("me status = %d, body = %s", status, me)
	}
	meBody := decode[struct {
		User struct {
			ID       string `json:"id"`
			Username string `json:"username"`
		} `json:"user"`
	}](t, me)
	if meBody.User.Username != "admin" {
		t.Fatalf("unexpected me: %s", me)
	}

	status, users, _ := env.request("GET", "/api/v1/users", nil, login.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("users status = %d, body = %s", status, users)
	}
	usersBody := decode[struct {
		Users []struct {
			Username string `json:"username"`
		} `json:"users"`
	}](t, users)
	if len(usersBody.Users) != 1 || usersBody.Users[0].Username != "admin" {
		t.Fatalf("unexpected users: %s", users)
	}

	status, refreshed, _ := env.request("POST", "/api/v1/auth/refresh", map[string]any{
		"refresh_token": login.RefreshToken,
	}, "", "")
	if status != http.StatusOK {
		t.Fatalf("refresh status = %d, body = %s", status, refreshed)
	}
	refreshBody := decode[struct {
		AccessToken  string `json:"access_token"`
		RefreshToken string `json:"refresh_token"`
	}](t, refreshed)
	if refreshBody.AccessToken == "" || refreshBody.RefreshToken == "" ||
		refreshBody.AccessToken == login.AccessToken || refreshBody.RefreshToken == login.RefreshToken {
		t.Fatalf("tokens were not rotated: %s", refreshed)
	}

	status, _, _ = env.request("POST", "/api/v1/auth/refresh", map[string]any{
		"refresh_token": login.RefreshToken,
	}, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("old refresh token status = %d", status)
	}
	status, _, _ = env.request("GET", "/api/v1/me", nil, login.AccessToken, "")
	if status != http.StatusUnauthorized {
		t.Fatalf("old access token status = %d", status)
	}
	status, _, _ = env.request("GET", "/api/v1/me", nil, refreshBody.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("new access token status = %d", status)
	}

	status, _, _ = env.request("POST", "/api/v1/auth/logout", map[string]any{
		"refresh_token": refreshBody.RefreshToken,
	}, "", "")
	if status != http.StatusNoContent {
		t.Fatalf("logout by refresh status = %d", status)
	}
	status, _, _ = env.request("GET", "/api/v1/me", nil, refreshBody.AccessToken, "")
	if status != http.StatusUnauthorized {
		t.Fatalf("me after logout status = %d", status)
	}
	status, _, _ = env.request("POST", "/api/v1/auth/refresh", map[string]any{
		"refresh_token": refreshBody.RefreshToken,
	}, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("refresh after logout status = %d", status)
	}

	// Logout by Bearer is idempotent and allows a bodyless request.
	status, login, _ = env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("second login status = %d", status)
	}
	status, _, _ = env.request("POST", "/api/v1/auth/logout", nil, login.AccessToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("logout by bearer status = %d", status)
	}
	status, _, _ = env.request("GET", "/api/v1/me", nil, login.AccessToken, "")
	if status != http.StatusUnauthorized {
		t.Fatalf("me after bearer logout status = %d", status)
	}
	status, _, _ = env.request("POST", "/api/v1/auth/logout", nil, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("anonymous logout status = %d, want 401", status)
	}

	// Audit must contain security actions and must not contain secrets.
	status, login, _ = env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("audit login status = %d", status)
	}
	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?limit=200", nil, login.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("audit status = %d, body = %s", status, auditData)
	}
	audit := decode[struct {
		Items []struct {
			Action  string         `json:"action"`
			Details map[string]any `json:"details"`
		} `json:"items"`
	}](t, auditData)
	actions := map[string]bool{}
	for _, item := range audit.Items {
		actions[item.Action] = true
	}
	for _, want := range []string{"bootstrap.completed", "auth.login", "auth.login_failed", "auth.logout"} {
		if !actions[want] {
			t.Errorf("audit missing action %q", want)
		}
	}
	for _, secret := range []string{"admin-password-123", login.AccessToken, login.RefreshToken, env.bootstrapToken} {
		if secret != "" && strings.Contains(string(auditData), secret) {
			t.Errorf("audit response contains a secret")
		}
	}
}

func TestAdminUsersLifecycle(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	adminID := env.bootstrapAdmin("admin", "admin-password-123")
	status, adminLogin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	adminToken := adminLogin.AccessToken

	// Create with a caller-provided temporary password.
	status, createdData, _ := env.request("POST", "/api/v1/admin/users", map[string]any{
		"username":           "petrov",
		"full_name":          "Петров Пётр",
		"position":           "Инженер",
		"workplace":          "Офис",
		"department":         "ИТ",
		"role":               "employee",
		"temporary_password": "temporary-pass-123",
	}, adminToken, "")
	if status != http.StatusCreated {
		t.Fatalf("create user status = %d, body = %s", status, createdData)
	}
	created := decode[struct {
		User struct {
			ID                 string `json:"id"`
			Username           string `json:"username"`
			Role               string `json:"role"`
			Status             string `json:"status"`
			MustChangePassword bool   `json:"must_change_password"`
		} `json:"user"`
		TemporaryPassword string `json:"temporary_password"`
	}](t, createdData)
	if created.User.ID == "" || created.User.Role != "employee" || !created.User.MustChangePassword {
		t.Fatalf("unexpected created user: %s", createdData)
	}
	if created.TemporaryPassword != "temporary-pass-123" {
		t.Fatalf("temporary password not returned: %s", createdData)
	}
	userID := created.User.ID

	// Duplicate login and invalid role.
	status, data, _ = env.request("POST", "/api/v1/admin/users", map[string]any{
		"username": "petrov", "temporary_password": "temporary-pass-123",
	}, adminToken, "")
	if status != http.StatusConflict {
		t.Fatalf("duplicate user status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/admin/users", map[string]any{
		"username": "bad user", "role": "superadmin", "temporary_password": "temporary-pass-123",
	}, adminToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("invalid user status = %d, body = %s", status, data)
	}

	// Create without a temporary password: the server uses the well-known
	// 11111111 default, still forcing a change at first login.
	status, generatedData, _ := env.request("POST", "/api/v1/admin/users", map[string]any{
		"username": "sidorova", "full_name": "Сидорова Анна", "role": "manager",
	}, adminToken, "")
	if status != http.StatusCreated {
		t.Fatalf("create default-password user status = %d, body = %s", status, generatedData)
	}
	generated := decode[struct {
		TemporaryPassword string `json:"temporary_password"`
	}](t, generatedData)
	if generated.TemporaryPassword != "11111111" {
		t.Fatalf("default temporary password = %q, want 11111111", generated.TemporaryPassword)
	}
	status, generatedLogin, _ := env.login("sidorova", generated.TemporaryPassword)
	if status != http.StatusOK || !generatedLogin.MustChangePassword {
		t.Fatalf("default-password login = %d, must_change=%v", status, generatedLogin.MustChangePassword)
	}
	status, data, _ = env.request("GET", "/api/v1/me", nil, generatedLogin.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("default-password /me = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/users", nil, generatedLogin.AccessToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("default-password protected endpoint = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "PASSWORD_CHANGE_REQUIRED" {
		t.Fatalf("default-password error = %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/me/password", map[string]any{
		"current_password": generated.TemporaryPassword,
		"new_password":     "sidorova-new-pass-123",
	}, generatedLogin.AccessToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("default-password change = %d, body = %s", status, data)
	}
	status, generatedLogin, _ = env.login("sidorova", "sidorova-new-pass-123")
	if status != http.StatusOK || generatedLogin.MustChangePassword {
		t.Fatalf("login after default-password change = %d, must_change=%v", status, generatedLogin.MustChangePassword)
	}

	// Admin list.
	status, listData, _ := env.request("GET", "/api/v1/admin/users", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin list status = %d, body = %s", status, listData)
	}
	list := decode[struct {
		Users []struct {
			Username string `json:"username"`
			Role     string `json:"role"`
		} `json:"users"`
		Total int `json:"total"`
	}](t, listData)
	if list.Total != 3 || len(list.Users) != 3 {
		t.Fatalf("unexpected admin list: %s", listData)
	}

	// Temporary-password user can view /me and change the password, but not
	// use other endpoints until the change is done.
	status, userLogin, data := env.login("petrov", "temporary-pass-123")
	if status != http.StatusOK || !userLogin.MustChangePassword {
		t.Fatalf("user login = %d, must_change=%v, body = %s", status, userLogin.MustChangePassword, data)
	}
	status, data, _ = env.request("GET", "/api/v1/me", nil, userLogin.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("me with temp password status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/users", nil, userLogin.AccessToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("users with temp password status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "PASSWORD_CHANGE_REQUIRED" {
		t.Fatalf("unexpected must-change error: %s", data)
	}

	status, data, _ = env.request("POST", "/api/v1/me/password", map[string]any{
		"current_password": "wrong-current",
		"new_password":     "new-password-456",
	}, userLogin.AccessToken, "")
	if status != http.StatusUnauthorized {
		t.Fatalf("wrong current password status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/me/password", map[string]any{
		"current_password": "temporary-pass-123",
		"new_password":     "new-password-456",
	}, userLogin.AccessToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("change password status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/users", nil, userLogin.AccessToken, "")
	if status != http.StatusOK {
		t.Fatalf("users after password change status = %d, body = %s", status, data)
	}
	status, userLogin, _ = env.login("petrov", "new-password-456")
	if status != http.StatusOK || userLogin.MustChangePassword {
		t.Fatalf("login after password change = %d, must_change=%v", status, userLogin.MustChangePassword)
	}

	// Non-admin cannot use admin endpoints.
	status, data, _ = env.request("GET", "/api/v1/admin/users", nil, userLogin.AccessToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("non-admin admin list status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "FORBIDDEN" {
		t.Fatalf("unexpected forbidden body: %s", data)
	}

	// Admin updates profile and role. RDP opt-in is user-only and must not be
	// settable through the admin PATCH (otherwise support bypasses consent).
	status, data, _ = env.request("PATCH", "/api/v1/admin/users/"+userID, map[string]any{
		"full_name": "Петров Пётр Петрович",
		"role":      "manager",
		"hostname":  "PETROV-PC",
	}, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("patch user status = %d, body = %s", status, data)
	}
	patched := decode[struct {
		User struct {
			FullName   string `json:"full_name"`
			Role       string `json:"role"`
			RDPHost    string `json:"rdp_host"`
			RDPPort    int    `json:"rdp_port"`
			RDPEnabled bool   `json:"rdp_enabled"`
			Hostname   string `json:"hostname"`
		} `json:"user"`
	}](t, data)
	if patched.User.Role != "manager" || patched.User.RDPHost != "" ||
		patched.User.RDPPort != 3389 || patched.User.RDPEnabled || patched.User.Hostname != "PETROV-PC" {
		t.Fatalf("unexpected patched user: %s", data)
	}
	status, data, _ = env.request("PATCH", "/api/v1/admin/users/"+userID, map[string]any{
		"rdp_host": "192.168.1.50", "rdp_port": 3390, "rdp_enabled": true,
	}, adminToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("admin RDP patch must be rejected, got %d body=%s", status, data)
	}

	// Self-protection and last-admin protection.
	status, data, _ = env.request("PATCH", "/api/v1/admin/users/"+adminID, map[string]any{"status": "disabled"}, adminToken, "")
	if status != http.StatusConflict {
		t.Fatalf("self disable status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("PATCH", "/api/v1/admin/users/"+adminID, map[string]any{"role": "employee"}, adminToken, "")
	if status != http.StatusConflict {
		t.Fatalf("self demote status = %d, body = %s", status, data)
	}

	// Disabling the user revokes their existing session.
	status, data, _ = env.request("PATCH", "/api/v1/admin/users/"+userID, map[string]any{"status": "disabled"}, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("disable user status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/me", nil, userLogin.AccessToken, "")
	if status != http.StatusUnauthorized {
		t.Fatalf("disabled user me status = %d, body = %s", status, data)
	}
	status, _, _ = env.login("petrov", "new-password-456")
	if status != http.StatusUnauthorized {
		t.Fatalf("disabled user login status = %d", status)
	}

	// Audit contains admin changes without temporary passwords.
	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?limit=200", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("audit status = %d", status)
	}
	for _, secret := range []string{"temporary-pass-123", "new-password-456", "admin-password-123"} {
		if strings.Contains(string(auditData), secret) {
			t.Errorf("audit contains secret %q", secret)
		}
	}
	for _, action := range []string{"admin.user_created", "admin.user_updated"} {
		if !strings.Contains(string(auditData), `"`+action+`"`) {
			t.Errorf("audit missing %s", action)
		}
	}
}

type storageResult struct {
	QuotaBytes           int64  `json:"quota_bytes"`
	DailyExtraQuotaBytes int64  `json:"daily_extra_quota_bytes"`
	CleanupBytes         int64  `json:"cleanup_bytes"`
	QuotaEffectiveToday  int64  `json:"quota_effective_today"`
	ServerEpoch          string `json:"server_epoch"`
	Timezone             string `json:"timezone"`
}

func TestStorageSettingsAndUsage(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, login, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("login status = %d", status)
	}
	token := login.AccessToken

	status, data, _ := env.request("GET", "/api/v1/admin/storage", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("get storage status = %d, body = %s", status, data)
	}
	initial := decode[storageResult](t, data)
	if initial.QuotaBytes != 10<<30 || initial.DailyExtraQuotaBytes != 3<<30 ||
		initial.CleanupBytes != 1<<30 || initial.ServerEpoch == "" || initial.Timezone != "UTC" {
		t.Fatalf("unexpected initial storage settings: %s", data)
	}

	invalid := []struct {
		name string
		body map[string]any
	}{
		{"missing fields", map[string]any{}},
		{"quota zero", map[string]any{"quota_bytes": 0, "daily_extra_quota_bytes": 0, "cleanup_bytes": 1}},
		{"quota negative", map[string]any{"quota_bytes": -1, "daily_extra_quota_bytes": 0, "cleanup_bytes": 1}},
		{"extra negative", map[string]any{"quota_bytes": 1 << 30, "daily_extra_quota_bytes": -1, "cleanup_bytes": 1}},
		{"extra too large", map[string]any{"quota_bytes": 20 << 30, "daily_extra_quota_bytes": 11 << 30, "cleanup_bytes": 1 << 20}},
		{"cleanup zero", map[string]any{"quota_bytes": 1 << 30, "daily_extra_quota_bytes": 0, "cleanup_bytes": 0}},
		{"cleanup over quota", map[string]any{"quota_bytes": 1 << 30, "daily_extra_quota_bytes": 0, "cleanup_bytes": 2 << 30}},
		{"overflow", map[string]any{"quota_bytes": int64(math.MaxInt64 - 10), "daily_extra_quota_bytes": 100, "cleanup_bytes": 1}},
	}
	for _, tc := range invalid {
		status, data, _ := env.request("PUT", "/api/v1/admin/storage", tc.body, token, "")
		if status != http.StatusUnprocessableEntity {
			t.Errorf("%s: status = %d, want 422, body = %s", tc.name, status, data)
			continue
		}
		if errBody := decode[errorBody](t, data); errBody.Code != "VALIDATION" {
			t.Errorf("%s: code = %q, body = %s", tc.name, errBody.Code, data)
		}
	}

	// Q + E above 80% of the volume must be rejected.
	status, usageData, _ := env.request("GET", "/api/v1/admin/storage/usage", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("usage status = %d, body = %s", status, usageData)
	}
	usage := decode[struct {
		DiskTotal int64 `json:"disk_total"`
		DiskFree  int64 `json:"disk_free"`
		Used      int64 `json:"used_bytes"`
		Reserved  int64 `json:"reserved_bytes"`
		Protected int64 `json:"protected_bytes"`
		ShortUsed int64 `json:"used"`
	}](t, usageData)
	if usage.DiskTotal <= 0 || usage.DiskFree < 0 {
		t.Fatalf("unexpected disk stats: %s", usageData)
	}
	if usage.Used != 0 || usage.Reserved != 0 || usage.Protected != 0 || usage.ShortUsed != 0 {
		t.Fatalf("expected zero empty usage: %s", usageData)
	}
	status, data, _ = env.request("PUT", "/api/v1/admin/storage", map[string]any{
		"quota_bytes":             usage.DiskTotal,
		"daily_extra_quota_bytes": 0,
		"cleanup_bytes":           1,
	}, token, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("over-80%% storage status = %d, body = %s", status, data)
	}

	validQ := int64(1 << 30)
	validE := int64(512 << 20)
	validC := int64(128 << 20)
	status, data, _ = env.request("PUT", "/api/v1/admin/storage", map[string]any{
		"quota_bytes":             validQ,
		"daily_extra_quota_bytes": validE,
		"cleanup_bytes":           validC,
	}, token, "")
	if status != http.StatusOK {
		t.Fatalf("put storage status = %d, body = %s", status, data)
	}
	updated := decode[storageResult](t, data)
	if updated.QuotaBytes != validQ || updated.DailyExtraQuotaBytes != validE ||
		updated.CleanupBytes != validC || updated.QuotaEffectiveToday != validQ+validE {
		t.Fatalf("unexpected updated storage: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/admin/storage", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("get updated storage status = %d, body = %s", status, data)
	}
	persisted := decode[storageResult](t, data)
	if persisted.QuotaBytes != validQ || persisted.DailyExtraQuotaBytes != validE || persisted.CleanupBytes != validC {
		t.Fatalf("settings were not persisted: %s", data)
	}

	// E=0 is valid.
	status, data, _ = env.request("PUT", "/api/v1/admin/storage", map[string]any{
		"quota_bytes":             validQ,
		"daily_extra_quota_bytes": 0,
		"cleanup_bytes":           validC,
	}, token, "")
	if status != http.StatusOK {
		t.Fatalf("E=0 storage status = %d, body = %s", status, data)
	}

	status, usageData, _ = env.request("GET", "/api/v1/admin/storage/usage", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("usage after update status = %d, body = %s", status, usageData)
	}
	usageAfter := decode[struct {
		QuotaBytes          int64 `json:"quota_bytes"`
		QuotaEffectiveToday int64 `json:"quota_effective_today"`
		DiskTotal           int64 `json:"disk_total"`
		DiskReserve         int64 `json:"disk_reserve"`
	}](t, usageData)
	if usageAfter.QuotaBytes != validQ || usageAfter.QuotaEffectiveToday != validQ ||
		usageAfter.DiskTotal <= 0 || usageAfter.DiskReserve <= 0 {
		t.Fatalf("unexpected usage after update: %s", usageData)
	}

	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?limit=100&action=admin.storage_updated", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("storage audit status = %d, body = %s", status, auditData)
	}
	audit := decode[struct {
		Items []struct {
			Action string `json:"action"`
		} `json:"items"`
	}](t, auditData)
	if len(audit.Items) < 2 {
		t.Fatalf("expected storage audit records, got %s", auditData)
	}
}

func TestGeneratedBootstrapToken(t *testing.T) {
	env := newTestEnv(t, "")
	if !env.bootstrap.Enabled || !env.bootstrap.Generated || env.bootstrapToken == "" {
		t.Fatalf("unexpected bootstrap state: %+v", env.bootstrap)
	}
	if len(env.bootstrapToken) < 32 {
		t.Fatalf("generated bootstrap token is too short: %q", env.bootstrapToken)
	}

	status, data, _ := env.request("POST", "/api/v1/setup/bootstrap", map[string]any{
		"token": "wrong", "username": "admin", "password": "admin-password-123",
	}, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("wrong generated token status = %d, body = %s", status, data)
	}
	env.bootstrapAdmin("admin", "admin-password-123")

	state, err := env.app.PrepareBootstrap(context.Background())
	if err != nil {
		t.Fatalf("PrepareBootstrap after admin: %v", err)
	}
	if state.Enabled {
		t.Fatalf("bootstrap still enabled after admin creation: %+v", state)
	}
}

func TestMissingAuthAndInvalidToken(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")

	status, data, _ := env.request("GET", "/api/v1/me", nil, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("missing auth status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/me", nil, "not-a-real-token", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("invalid token status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "AUTH_INVALID" {
		t.Fatalf("unexpected invalid token error: %s", data)
	}
}

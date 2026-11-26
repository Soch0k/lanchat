// Package api implements the HTTP JSON API of LanChat Server.
package api

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"time"

	"lanchat/server/internal/chat"
	"lanchat/server/internal/config"
	"lanchat/server/internal/security"
	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
)

// Options are dependencies required by the API application.
type Options struct {
	Config config.Config
	Store  *store.Store
	Logger *slog.Logger
	// TLS describes the active HTTPS listener. Nil or Enabled=false disables
	// pairing and the server info TLS block.
	TLS *TLSInfo
	// Storage overrides storage service defaults (clock, disk stats, limits).
	// DB and DataDir are filled from Store/Config.
	Storage storage.Options
	// Now is injectable for deterministic bootstrap/limiter/audit tests.
	Now func() time.Time
	// AuditCleanupInterval overrides the default 24h audit retention job
	// interval (tests only; values <=0 keep the default).
	AuditCleanupInterval time.Duration
}

// App owns the HTTP handler and the one-time bootstrap token state.
type App struct {
	cfg    config.Config
	store  *store.Store
	logger *slog.Logger

	chats   *chat.Service
	storage *storage.Service
	hub     *wsHub
	tls     *TLSInfo
	// updateDir contains manifest.json and client update files. Access is
	// restricted to explicit platform names; the manifest is never served
	// directly.
	updateDir string

	now func() time.Time

	bootstrapMu       sync.Mutex
	bootstrapToken    string
	bootstrapIssuedAt time.Time

	loginLimiter   *loginLimiter
	messageLimiter *tokenBucketLimiter
	uploadLimiter  *tokenBucketLimiter
	adminLimiter   *tokenBucketLimiter

	auditRetention       time.Duration
	auditCleanupInterval time.Duration
	auditStarted         atomic.Bool
	historyStarted       atomic.Bool
	bgWG                 sync.WaitGroup

	startedAt time.Time

	dummyPasswordHash string
	handler           http.Handler
}

// New constructs the API application and initialises the embedded timezone.
func New(opts Options) (*App, error) {
	if opts.Store == nil {
		return nil, errors.New("api: store is required")
	}
	logger := opts.Logger
	if logger == nil {
		logger = slog.Default()
	}

	// A fixed dummy hash makes "user not found" and "wrong password" take
	// roughly the same time, reducing username enumeration over timing.
	dummyHash, err := security.HashPassword("lanchat-dummy-password-for-timing")
	if err != nil {
		return nil, fmt.Errorf("api: prepare password verifier: %w", err)
	}

	storageOpts := opts.Storage
	storageOpts.DB = opts.Store.DB()
	storageOpts.DataDir = opts.Config.DataDir
	if storageOpts.Location == nil {
		storageOpts.Location = opts.Config.Location
	}
	if storageOpts.Logger == nil {
		storageOpts.Logger = logger
	}
	storageService, err := storage.New(storageOpts)
	if err != nil {
		return nil, fmt.Errorf("api: storage: %w", err)
	}

	updateDir := opts.Config.UpdateDir
	if updateDir == "" {
		updateDir = filepath.Join(opts.Config.DataDir, "updates")
	}
	updateDir, err = filepath.Abs(updateDir)
	if err != nil {
		return nil, fmt.Errorf("api: resolve update dir: %w", err)
	}
	if err := os.MkdirAll(updateDir, 0o700); err != nil {
		return nil, fmt.Errorf("api: create update dir: %w", err)
	}

	nowFn := opts.Now
	if nowFn == nil {
		nowFn = time.Now
	}
	auditInterval := opts.AuditCleanupInterval
	if auditInterval <= 0 {
		auditInterval = 24 * time.Hour
	}

	app := &App{
		cfg:                  opts.Config,
		store:                opts.Store,
		logger:               logger,
		chats:                chat.NewService(opts.Store.DB()),
		storage:              storageService,
		hub:                  newWSHub(),
		tls:                  opts.TLS,
		updateDir:            updateDir,
		now:                  nowFn,
		loginLimiter:         newLoginLimiter(opts.Config.LoginRateLimit, opts.Config.LoginLockout, nowFn),
		messageLimiter:       newTokenBucketLimiter(opts.Config.MessageRateLimit, nowFn),
		uploadLimiter:        newTokenBucketLimiter(opts.Config.UploadRateLimit, nowFn),
		adminLimiter:         newTokenBucketLimiter(opts.Config.AdminRateLimit, nowFn),
		auditRetention:       time.Duration(opts.Config.AuditRetentionDays) * 24 * time.Hour,
		auditCleanupInterval: auditInterval,
		startedAt:            nowFn().UTC(),
		dummyPasswordHash:    dummyHash,
	}
	if err := app.store.SetTimezone(context.Background(), opts.Config.Timezone); err != nil {
		return nil, fmt.Errorf("api: store timezone: %w", err)
	}
	app.handler = app.buildHandler()
	return app, nil
}

// Handler returns the root HTTP handler.
func (a *App) Handler() http.Handler {
	return a.handler
}

// Storage exposes the storage service to tests and background wiring.
func (a *App) Storage() *storage.Service {
	return a.storage
}

// StartBackground starts storage retention/expiry jobs and the audit retention
// job. They stop when ctx is cancelled (server graceful shutdown).
func (a *App) StartBackground(ctx context.Context) {
	a.storage.StartBackground(ctx)
	a.startHistoryPrune(ctx)
	if a.auditRetention <= 0 || !a.auditStarted.CompareAndSwap(false, true) {
		return
	}
	a.bgWG.Add(1)
	go func() {
		defer a.bgWG.Done()
		a.auditCleanupLoop(ctx)
	}()
}

// WaitBackground waits for all background jobs to finish.
func (a *App) WaitBackground(ctx context.Context) error {
	if err := a.storage.WaitBackground(ctx); err != nil {
		return err
	}
	done := make(chan struct{})
	go func() {
		a.bgWG.Wait()
		close(done)
	}()
	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-done:
		return nil
	}
}

// BootstrapState describes the one-time administrator bootstrap token.
type BootstrapState struct {
	Enabled   bool
	Generated bool
	Token     string
}

// PrepareBootstrap checks whether an admin exists and, if not, selects the
// bootstrap token from config or generates a random one. The token is kept in
// memory only; it is discarded after successful bootstrap.
func (a *App) PrepareBootstrap(ctx context.Context) (BootstrapState, error) {
	hasAdmins, err := a.store.HasAdmins(ctx)
	if err != nil {
		return BootstrapState{}, err
	}
	if hasAdmins {
		a.bootstrapMu.Lock()
		a.bootstrapToken = ""
		a.bootstrapIssuedAt = time.Time{}
		a.bootstrapMu.Unlock()
		return BootstrapState{Enabled: false}, nil
	}

	token := a.cfg.BootstrapToken
	generated := false
	if token == "" {
		token, err = security.RandomToken(32)
		if err != nil {
			return BootstrapState{}, err
		}
		generated = true
	}

	a.bootstrapMu.Lock()
	a.bootstrapToken = token
	a.bootstrapIssuedAt = a.now()
	a.bootstrapMu.Unlock()

	return BootstrapState{Enabled: true, Generated: generated, Token: token}, nil
}

func (a *App) buildHandler() http.Handler {
	mux := http.NewServeMux()

	// Public endpoints.
	mux.HandleFunc("GET /api/v1/health", a.handleHealth)
	mux.HandleFunc("GET /api/v1/server/info", a.handleServerInfo)
	mux.HandleFunc("GET /api/v1/server/ca", a.handleServerCA)
	mux.HandleFunc("POST /api/v1/setup/bootstrap", a.handleBootstrap)
	mux.HandleFunc("POST /api/v1/auth/login", a.handleLogin)
	mux.HandleFunc("POST /api/v1/auth/refresh", a.handleRefresh)
	mux.HandleFunc("POST /api/v1/auth/logout", a.handleLogout)
	mux.HandleFunc("POST /api/v1/auth/pairing/redeem", a.handlePairingRedeem)
	mux.HandleFunc("GET /api/v1/client/update", a.handleClientUpdate)
	mux.HandleFunc("GET /api/v1/client/update/file/{platform}", a.handleClientUpdateFile)
	mux.HandleFunc("HEAD /api/v1/client/update/file/{platform}", a.handleClientUpdateFile)

	// Authenticated user endpoints.
	mux.Handle("GET /api/v1/me", a.requireAuth(http.HandlerFunc(a.handleMe)))
	mux.Handle("PATCH /api/v1/me", a.requireAuth(http.HandlerFunc(a.handleUpdateMe)))
	mux.Handle("POST /api/v1/me/password", a.requireAuth(http.HandlerFunc(a.handleChangePassword)))
	mux.Handle("GET /api/v1/me/sessions", a.requireAuth(http.HandlerFunc(a.handleListSessions)))
	mux.Handle("DELETE /api/v1/me/sessions/{id}", a.requireAuth(http.HandlerFunc(a.handleRevokeSession)))
	mux.Handle("POST /api/v1/auth/pairing/start", a.requireAuth(http.HandlerFunc(a.handlePairingStart)))
	mux.Handle("GET /api/v1/users", a.requireAuth(http.HandlerFunc(a.handleUsers)))

	// Chats, messages, read receipts, pins and realtime sync.
	mux.Handle("GET /api/v1/chats", a.requireAuth(http.HandlerFunc(a.handleListChats)))
	mux.Handle("POST /api/v1/chats", a.requireAuth(http.HandlerFunc(a.handleCreateChat)))
	mux.Handle("GET /api/v1/chats/{id}", a.requireAuth(http.HandlerFunc(a.handleGetChat)))
	mux.Handle("GET /api/v1/chats/{id}/messages", a.requireAuth(http.HandlerFunc(a.handleListMessages)))
	mux.Handle("POST /api/v1/chats/{id}/messages", a.requireAuth(http.HandlerFunc(a.handleSendMessage)))
	mux.Handle("POST /api/v1/chats/{id}/read", a.requireAuth(http.HandlerFunc(a.handleReadChat)))
	mux.Handle("POST /api/v1/chats/{id}/pin", a.requireAuth(http.HandlerFunc(a.handlePinChat)))
	mux.Handle("DELETE /api/v1/chats/{id}/pin", a.requireAuth(http.HandlerFunc(a.handleUnpinChat)))
	mux.Handle("PATCH /api/v1/messages/{id}", a.requireAuth(http.HandlerFunc(a.handleUpdateMessage)))
	mux.Handle("DELETE /api/v1/messages/{id}", a.requireAuth(http.HandlerFunc(a.handleDeleteMessage)))
	mux.Handle("POST /api/v1/messages/{id}/read", a.requireAuth(http.HandlerFunc(a.handleReadMessage)))
	mux.Handle("POST /api/v1/messages/{id}/save", a.requireAuth(http.HandlerFunc(a.handleSaveMessage)))
	mux.Handle("GET /api/v1/saved", a.requireAuth(http.HandlerFunc(a.handleListSaved)))
	mux.Handle("DELETE /api/v1/saved/{id}", a.requireAuth(http.HandlerFunc(a.handleDeleteSaved)))

	// Tasks: creation is manager/admin; visibility also includes chat members.
	mux.Handle("POST /api/v1/tasks", a.requireAuth(http.HandlerFunc(a.handleCreateTask)))
	mux.Handle("GET /api/v1/tasks", a.requireAuth(http.HandlerFunc(a.handleListTasks)))
	mux.Handle("GET /api/v1/tasks/{id}", a.requireAuth(http.HandlerFunc(a.handleGetTask)))
	mux.Handle("PATCH /api/v1/tasks/{id}", a.requireAuth(http.HandlerFunc(a.handleUpdateTask)))
	mux.Handle("POST /api/v1/tasks/{id}/status", a.requireAuth(http.HandlerFunc(a.handleTaskStatus)))
	mux.Handle("POST /api/v1/tasks/{id}/cancel", a.requireAuth(http.HandlerFunc(a.handleCancelTask)))
	mux.Handle("POST /api/v1/tasks/{id}/reopen", a.requireAuth(http.HandlerFunc(a.handleReopenTask)))

	// Files: chunked uploads, downloads, thumbnails and saved-file refs.
	mux.Handle("POST /api/v1/uploads", a.requireAuth(http.HandlerFunc(a.handleStartUpload)))
	mux.Handle("PUT /api/v1/uploads/{id}", a.requireAuth(http.HandlerFunc(a.handleUploadChunk)))
	mux.Handle("HEAD /api/v1/uploads/{id}", a.requireAuth(http.HandlerFunc(a.handleUploadProgress)))
	mux.Handle("DELETE /api/v1/uploads/{id}", a.requireAuth(http.HandlerFunc(a.handleCancelUpload)))
	mux.Handle("POST /api/v1/uploads/{id}/complete", a.requireAuth(http.HandlerFunc(a.handleCompleteUpload)))
	mux.Handle("GET /api/v1/files/{id}", a.requireAuth(http.HandlerFunc(a.handleDownloadFile)))
	mux.Handle("HEAD /api/v1/files/{id}", a.requireAuth(http.HandlerFunc(a.handleDownloadFile)))
	mux.Handle("GET /api/v1/files/{id}/thumbnail", a.requireAuth(http.HandlerFunc(a.handleFileThumbnail)))
	mux.Handle("POST /api/v1/files/{id}/save", a.requireAuth(http.HandlerFunc(a.handleSaveFile)))

	mux.Handle("GET /api/v1/sync", a.requireAuth(http.HandlerFunc(a.handleSync)))
	mux.Handle("GET /api/v1/snapshot", a.requireAuth(http.HandlerFunc(a.handleSnapshot)))
	mux.Handle("GET /api/v1/ws", a.requireAuth(http.HandlerFunc(a.handleWS)))

	// Admin endpoints.
	mux.Handle("GET /api/v1/admin/users", a.requireAdmin(http.HandlerFunc(a.handleAdminListUsers)))
	mux.Handle("POST /api/v1/admin/users", a.requireAdmin(http.HandlerFunc(a.handleAdminCreateUser)))
	mux.Handle("PATCH /api/v1/admin/users/{id}", a.requireAdmin(http.HandlerFunc(a.handleAdminPatchUser)))
	mux.Handle("POST /api/v1/admin/users/{id}/reset-password", a.requireAdmin(http.HandlerFunc(a.handleAdminResetPassword)))
	mux.Handle("POST /api/v1/admin/users/{id}/revoke-sessions", a.requireAdmin(http.HandlerFunc(a.handleAdminRevokeSessions)))
	mux.Handle("POST /api/v1/admin/users/{id}/disable", a.requireAdmin(http.HandlerFunc(a.handleAdminDisableUser)))
	mux.Handle("POST /api/v1/admin/users/{id}/enable", a.requireAdmin(http.HandlerFunc(a.handleAdminEnableUser)))
	mux.Handle("DELETE /api/v1/admin/users/{id}", a.requireAdmin(http.HandlerFunc(a.handleAdminDeleteUser)))
	mux.Handle("GET /api/v1/admin/users/{id}/sessions", a.requireAdmin(http.HandlerFunc(a.handleAdminListUserSessions)))
	mux.Handle("DELETE /api/v1/admin/users/{id}/sessions/{sessionId}", a.requireAdmin(http.HandlerFunc(a.handleAdminRevokeUserSession)))
	mux.Handle("GET /api/v1/admin/status", a.requireAdmin(http.HandlerFunc(a.handleAdminStatus)))
	mux.Handle("GET /api/v1/admin/users/{id}/support", a.requireAdmin(http.HandlerFunc(a.handleAdminSupport)))
	mux.Handle("POST /api/v1/admin/users/{id}/rdp-audit", a.requireAdmin(http.HandlerFunc(a.handleAdminRDPAudit)))
	mux.Handle("GET /api/v1/admin/storage", a.requireAdmin(http.HandlerFunc(a.handleAdminGetStorage)))
	mux.Handle("PUT /api/v1/admin/storage", a.requireAdmin(http.HandlerFunc(a.handleAdminPutStorage)))
	mux.Handle("GET /api/v1/admin/storage/usage", a.requireAdmin(http.HandlerFunc(a.handleAdminStorageUsage)))
	mux.Handle("POST /api/v1/admin/storage/cleanup", a.requireAdmin(http.HandlerFunc(a.handleAdminStorageCleanup)))
	mux.Handle("GET /api/v1/admin/audit", a.requireAdmin(http.HandlerFunc(a.handleAdminAudit)))

	var handler http.Handler = mux
	handler = a.jsonErrorResponses(handler)
	handler = a.recoverPanics(handler)
	handler = a.accessLog(handler)
	handler = a.securityHeaders(handler)
	handler = a.requestID(handler)
	return handler
}

// Package api implements the HTTP JSON API of LanChat Server.
package api

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"sync"

	"lanchat/server/internal/chat"
	"lanchat/server/internal/config"
	"lanchat/server/internal/security"
	"lanchat/server/internal/store"
)

// Options are dependencies required by the API application.
type Options struct {
	Config config.Config
	Store  *store.Store
	Logger *slog.Logger
}

// App owns the HTTP handler and the one-time bootstrap token state.
type App struct {
	cfg    config.Config
	store  *store.Store
	logger *slog.Logger

	chats *chat.Service
	hub   *wsHub

	bootstrapMu    sync.Mutex
	bootstrapToken string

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

	app := &App{
		cfg:               opts.Config,
		store:             opts.Store,
		logger:            logger,
		chats:             chat.NewService(opts.Store.DB()),
		hub:               newWSHub(),
		dummyPasswordHash: dummyHash,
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
	a.bootstrapMu.Unlock()

	return BootstrapState{Enabled: true, Generated: generated, Token: token}, nil
}

func (a *App) buildHandler() http.Handler {
	mux := http.NewServeMux()

	// Public endpoints.
	mux.HandleFunc("GET /api/v1/health", a.handleHealth)
	mux.HandleFunc("GET /api/v1/server/info", a.handleServerInfo)
	mux.HandleFunc("POST /api/v1/setup/bootstrap", a.handleBootstrap)
	mux.HandleFunc("POST /api/v1/auth/login", a.handleLogin)
	mux.HandleFunc("POST /api/v1/auth/refresh", a.handleRefresh)
	mux.HandleFunc("POST /api/v1/auth/logout", a.handleLogout)

	// Authenticated user endpoints.
	mux.Handle("GET /api/v1/me", a.requireAuth(http.HandlerFunc(a.handleMe)))
	mux.Handle("POST /api/v1/me/password", a.requireAuth(http.HandlerFunc(a.handleChangePassword)))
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
	mux.Handle("GET /api/v1/sync", a.requireAuth(http.HandlerFunc(a.handleSync)))
	mux.Handle("GET /api/v1/snapshot", a.requireAuth(http.HandlerFunc(a.handleSnapshot)))
	mux.Handle("GET /api/v1/ws", a.requireAuth(http.HandlerFunc(a.handleWS)))

	// Admin endpoints.
	mux.Handle("GET /api/v1/admin/users", a.requireAdmin(http.HandlerFunc(a.handleAdminListUsers)))
	mux.Handle("POST /api/v1/admin/users", a.requireAdmin(http.HandlerFunc(a.handleAdminCreateUser)))
	mux.Handle("PATCH /api/v1/admin/users/{id}", a.requireAdmin(http.HandlerFunc(a.handleAdminPatchUser)))
	mux.Handle("GET /api/v1/admin/storage", a.requireAdmin(http.HandlerFunc(a.handleAdminGetStorage)))
	mux.Handle("PUT /api/v1/admin/storage", a.requireAdmin(http.HandlerFunc(a.handleAdminPutStorage)))
	mux.Handle("GET /api/v1/admin/storage/usage", a.requireAdmin(http.HandlerFunc(a.handleAdminStorageUsage)))
	mux.Handle("GET /api/v1/admin/audit", a.requireAdmin(http.HandlerFunc(a.handleAdminAudit)))

	var handler http.Handler = mux
	handler = a.jsonErrorResponses(handler)
	handler = a.recoverPanics(handler)
	handler = a.accessLog(handler)
	handler = a.securityHeaders(handler)
	handler = a.requestID(handler)
	return handler
}

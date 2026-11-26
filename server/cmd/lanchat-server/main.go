// Command lanchat-server runs the LanChat LAN server.
package main

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"time"
	_ "time/tzdata" // embed IANA zoneinfo for minimal Linux images

	"lanchat/server/internal/api"
	"lanchat/server/internal/config"
	"lanchat/server/internal/db"
	"lanchat/server/internal/store"
	"lanchat/server/internal/tlsca"
	"lanchat/server/internal/version"
)

func main() {
	if err := run(); err != nil {
		slog.Error("server stopped", "error", err)
		os.Exit(1)
	}
}

func run() error {
	logger := slog.New(slog.NewJSONHandler(os.Stdout, &slog.HandlerOptions{
		Level: slog.LevelInfo,
	}))
	slog.SetDefault(logger)

	cfg, err := config.Load()
	if err != nil {
		return fmt.Errorf("load config: %w", err)
	}
	if err := os.MkdirAll(cfg.DataDir, 0o700); err != nil {
		return fmt.Errorf("create data dir: %w", err)
	}

	dbPath := filepath.Join(cfg.DataDir, "lanchat.db")
	database, err := db.Open(context.Background(), dbPath)
	if err != nil {
		return err
	}
	defer database.Close()

	schemaVersion, err := db.Migrate(context.Background(), database)
	if err != nil {
		return fmt.Errorf("migrate database: %w", err)
	}

	tlsState, err := setupTLS(cfg, logger)
	if err != nil {
		return err
	}
	var tlsOptions *api.TLSInfo
	if tlsState != nil {
		tlsOptions = &api.TLSInfo{
			Enabled:             true,
			FingerprintSHA256:   tlsca.Fingerprint(tlsState.material.ServerCert),
			CAFingerprintSHA256: tlsca.Fingerprint(tlsState.material.CACert),
			HTTPSPort:           config.AddrPort(cfg.HTTPSAddr, 8443),
			CAPEM:               tlsState.material.CACertPEM,
		}
	}

	app, err := api.New(api.Options{
		Config: cfg,
		Store:  store.New(database),
		Logger: logger,
		TLS:    tlsOptions,
	})
	if err != nil {
		return err
	}
	bootstrap, err := app.PrepareBootstrap(context.Background())
	if err != nil {
		return fmt.Errorf("prepare bootstrap: %w", err)
	}

	logger.Info("lanchat server starting",
		"version", version.Version,
		"protocol", version.Protocol,
		"http_addr", cfg.HTTPAddr,
		"https_addr", cfg.HTTPSAddr,
		"tls_mode", cfg.TLSMode,
		"tls_enabled", tlsOptions != nil,
		"data_dir", cfg.DataDir,
		"update_dir", cfg.UpdateDir,
		"timezone", cfg.Timezone,
		"schema_version", schemaVersion,
		"bootstrap_ttl", cfg.BootstrapTTL.String(),
		"login_rate_limit", cfg.LoginRateLimit,
		"login_lockout", cfg.LoginLockout.String(),
		"message_rate_limit", cfg.MessageRateLimit,
		"upload_rate_limit", cfg.UploadRateLimit,
		"admin_rate_limit", cfg.AdminRateLimit,
		"audit_retention_days", cfg.AuditRetentionDays,
	)
	if tlsState != nil {
		logger.Info("https certificate ready",
			"https_addr", cfg.HTTPSAddr,
			"fingerprint_sha256", tlsOptions.FingerprintSHA256,
			"ca_fingerprint_sha256", tlsOptions.CAFingerprintSHA256,
			"ca_file", filepath.Join(cfg.TLSDir, "ca.crt"),
			"cert_file", filepath.Join(cfg.TLSDir, "server.crt"),
			"reused", tlsState.material.Reused,
		)
	} else if cfg.TLSMode == "off" {
		logger.Info("tls disabled by configuration")
	} else {
		logger.Warn("tls disabled: automatic setup failed; pairing unavailable")
	}

	switch {
	case !bootstrap.Enabled:
		logger.Info("bootstrap disabled: an administrator already exists")
	case bootstrap.Generated:
		// This is the one deliberate exception to "no secrets in logs": the
		// operator must be able to create the first admin without a default
		// password. The token is one-time and invalidated on success.
		fmt.Fprintf(os.Stdout, "\n"+
			"============================================================\n"+
			" LANCHAT FIRST-RUN BOOTSTRAP TOKEN (one-time use)\n"+
			" %s\n"+
			" POST /api/v1/setup/bootstrap with token, username, password\n"+
			" The token is discarded after the first administrator is created.\n"+
			" Token TTL: %s (LANCHAT_BOOTSTRAP_TTL).\n"+
			"============================================================\n\n",
			bootstrap.Token, cfg.BootstrapTTL,
		)
	default:
		logger.Info("bootstrap enabled with token from LANCHAT_BOOTSTRAP_TOKEN")
	}

	httpHandler := app.Handler()
	if tlsState != nil {
		// Never expose login, refresh, pairing or the authenticated API over
		// plaintext HTTP. The HTTP listener is kept only for health/info/CA
		// discovery and development redirects.
		httpHandler = httpsOnlyHandler(app.Handler())
	}
	httpServer := newHTTPServer(cfg.HTTPAddr, httpHandler)
	var httpsServer *http.Server
	if tlsState != nil {
		httpsServer = newHTTPServer(cfg.HTTPSAddr, app.Handler())
	}

	signalCtx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	// Retention cleanup, startup catch-up and the 15-minute expired-upload
	// scan stop when the signal context is cancelled.
	app.StartBackground(signalCtx)

	serveErr := make(chan error, 2)
	go func() {
		logger.Info("http server listening", "addr", cfg.HTTPAddr)
		serveErr <- httpServer.ListenAndServe()
	}()
	if httpsServer != nil {
		go func() {
			logger.Info("https server listening", "addr", cfg.HTTPSAddr)
			serveErr <- httpsServer.Serve(tlsState.listener)
		}()
	}

	select {
	case err := <-serveErr:
		shutdownServers(httpServer, httpsServer)
		stop()
		waitBackground(app, logger)
		if err != nil && !errors.Is(err, http.ErrServerClosed) {
			return fmt.Errorf("http server: %w", err)
		}
		return nil
	case <-signalCtx.Done():
		logger.Info("shutdown signal received")
	}

	if err := shutdownServers(httpServer, httpsServer); err != nil {
		return fmt.Errorf("graceful shutdown: %w", err)
	}
	waitBackground(app, logger)
	logger.Info("server stopped gracefully")
	return nil
}

func waitBackground(app *api.App, logger *slog.Logger) {
	waitCtx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	if err := app.WaitBackground(waitCtx); err != nil {
		logger.Warn("storage background jobs did not stop in time", "error", err)
	}
}

type tlsRuntime struct {
	material *tlsca.Material
	listener net.Listener
}

func setupTLS(cfg config.Config, logger *slog.Logger) (*tlsRuntime, error) {
	if cfg.TLSMode == "off" {
		return nil, nil
	}
	extraHosts := append([]string{cfg.PublicHost}, cfg.TLSHosts...)
	material, err := tlsca.Ensure(cfg.TLSDir, extraHosts)
	if err != nil {
		if cfg.TLSMode == "on" {
			return nil, fmt.Errorf("tls: %w", err)
		}
		logger.Warn("tls certificate setup failed", "error", err)
		return nil, nil
	}
	listener, err := net.Listen("tcp", cfg.HTTPSAddr)
	if err != nil {
		if cfg.TLSMode == "on" {
			return nil, fmt.Errorf("listen https %s: %w", cfg.HTTPSAddr, err)
		}
		logger.Warn("https listen failed", "addr", cfg.HTTPSAddr, "error", err)
		return nil, nil
	}
	return &tlsRuntime{
		material: material,
		listener: tls.NewListener(listener, material.TLSConfig()),
	}, nil
}

// httpsOnlyHandler protects the plaintext listener. Only public discovery
// endpoints are allowed; credentials and authenticated data must use HTTPS.
func httpsOnlyHandler(next http.Handler) http.Handler {
	allowed := map[string]bool{
		"/api/v1/health":        true,
		"/api/v1/server/info":   true,
		"/api/v1/server/ca":     true,
		"/api/v1/client/update": true,
	}
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if !allowed[r.URL.Path] &&
			!strings.HasPrefix(r.URL.Path, "/api/v1/client/update/file/") {
			w.Header().Set("Content-Type", "application/json; charset=utf-8")
			w.Header().Set("Cache-Control", "no-store")
			w.WriteHeader(http.StatusForbidden)
			_, _ = w.Write([]byte(`{"code":"HTTPS_REQUIRED","message":"Используйте HTTPS"}`))
			return
		}
		next.ServeHTTP(w, r)
	})
}

func newHTTPServer(addr string, handler http.Handler) *http.Server {
	return &http.Server{
		Addr:              addr,
		Handler:           handler,
		ReadHeaderTimeout: 10 * time.Second,
		// A 2 GiB chunked upload/download is a long-lived body stream. Keep a
		// generous body deadline; headers and idle connections remain bounded.
		ReadTimeout:    time.Hour,
		WriteTimeout:   time.Hour,
		IdleTimeout:    120 * time.Second,
		MaxHeaderBytes: 1 << 20,
	}
}

func shutdownServers(servers ...*http.Server) error {
	shutdownCtx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	var (
		wg       sync.WaitGroup
		mu       sync.Mutex
		firstErr error
	)
	for _, server := range servers {
		if server == nil {
			continue
		}
		wg.Add(1)
		go func(server *http.Server) {
			defer wg.Done()
			if err := server.Shutdown(shutdownCtx); err != nil {
				_ = server.Close()
				mu.Lock()
				if firstErr == nil {
					firstErr = err
				}
				mu.Unlock()
			}
		}(server)
	}
	wg.Wait()
	return firstErr
}

// Command lanchat-server runs the LanChat LAN server.
package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"
	_ "time/tzdata" // embed IANA zoneinfo for minimal Linux images

	"lanchat/server/internal/api"
	"lanchat/server/internal/config"
	"lanchat/server/internal/db"
	"lanchat/server/internal/store"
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

	app, err := api.New(api.Options{
		Config: cfg,
		Store:  store.New(database),
		Logger: logger,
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
		"data_dir", cfg.DataDir,
		"timezone", cfg.Timezone,
		"schema_version", schemaVersion,
	)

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
			"============================================================\n\n",
			bootstrap.Token,
		)
	default:
		logger.Info("bootstrap enabled with token from LANCHAT_BOOTSTRAP_TOKEN")
	}

	server := &http.Server{
		Addr:              cfg.HTTPAddr,
		Handler:           app.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		WriteTimeout:      60 * time.Second,
		IdleTimeout:       120 * time.Second,
		MaxHeaderBytes:    1 << 20,
	}

	signalCtx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	serveErr := make(chan error, 1)
	go func() {
		logger.Info("http server listening", "addr", cfg.HTTPAddr)
		serveErr <- server.ListenAndServe()
	}()

	select {
	case err := <-serveErr:
		if err != nil && !errors.Is(err, http.ErrServerClosed) {
			return fmt.Errorf("http server: %w", err)
		}
		return nil
	case <-signalCtx.Done():
		logger.Info("shutdown signal received")
	}

	shutdownCtx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	if err := server.Shutdown(shutdownCtx); err != nil {
		_ = server.Close()
		return fmt.Errorf("graceful shutdown: %w", err)
	}
	logger.Info("server stopped gracefully")
	return nil
}

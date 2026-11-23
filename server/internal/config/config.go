// Package config loads server configuration from environment variables.
package config

import (
	"fmt"
	"os"
	"strings"
	"time"
)

const (
	DefaultHTTPAddr   = ":8080"
	DefaultDataDir    = "./data"
	DefaultServerName = "LanChat"

	// Access tokens are intentionally short-lived. Refresh tokens are rotated
	// on every successful refresh.
	AccessTokenTTL  = 15 * time.Minute
	RefreshTokenTTL = 30 * 24 * time.Hour
)

// Config contains all runtime settings of the server.
type Config struct {
	HTTPAddr       string
	DataDir        string
	ServerName     string
	BootstrapToken string
	Timezone       string
	Location       *time.Location

	AccessTokenTTL  time.Duration
	RefreshTokenTTL time.Duration
}

// Load reads configuration from the process environment.
func Load() (Config, error) {
	return FromEnv(os.Getenv)
}

// FromEnv reads configuration using the provided lookup function. It is
// exported for tests.
func FromEnv(get func(string) string) (Config, error) {
	cfg := Config{
		HTTPAddr:        strings.TrimSpace(get("LANCHAT_HTTP_ADDR")),
		DataDir:         strings.TrimSpace(get("LANCHAT_DATA_DIR")),
		ServerName:      strings.TrimSpace(get("LANCHAT_SERVER_NAME")),
		BootstrapToken:  get("LANCHAT_BOOTSTRAP_TOKEN"),
		Timezone:        strings.TrimSpace(get("LANCHAT_TIMEZONE")),
		AccessTokenTTL:  AccessTokenTTL,
		RefreshTokenTTL: RefreshTokenTTL,
	}
	if cfg.HTTPAddr == "" {
		cfg.HTTPAddr = DefaultHTTPAddr
	}
	if cfg.DataDir == "" {
		cfg.DataDir = DefaultDataDir
	}
	if cfg.ServerName == "" {
		cfg.ServerName = DefaultServerName
	}
	if cfg.Timezone == "" {
		cfg.Timezone = "Local"
	}

	loc, err := time.LoadLocation(cfg.Timezone)
	if err != nil {
		return Config{}, fmt.Errorf("invalid LANCHAT_TIMEZONE %q: %w", cfg.Timezone, err)
	}
	cfg.Location = loc
	return cfg, nil
}

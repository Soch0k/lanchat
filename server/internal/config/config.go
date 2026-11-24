// Package config loads server configuration from environment variables.
package config

import (
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

const (
	DefaultHTTPAddr   = ":8080"
	DefaultHTTPSAddr  = ":8443"
	DefaultDataDir    = "./data"
	DefaultServerName = "LanChat"
	DefaultTLSMode    = "auto"

	// Access tokens are intentionally short-lived. Refresh tokens are rotated
	// on every successful refresh.
	AccessTokenTTL  = 15 * time.Minute
	RefreshTokenTTL = 30 * 24 * time.Hour

	// Pairing tokens are one-time and short-lived. The protocol limits the
	// client-supplied TTL to 60..600 seconds.
	DefaultPairingTTL = 10 * time.Minute
	MinPairingTTL     = 60 * time.Second
	MaxPairingTTL     = 10 * time.Minute
)

// Config contains all runtime settings of the server.
type Config struct {
	HTTPAddr  string
	HTTPSAddr string
	// TLSMode is "auto", "on" or "off". In auto mode the server tries to
	// generate/load its local CA and certificate; on failure it continues with
	// HTTP only. On mode makes TLS mandatory.
	TLSMode string
	TLSDir  string
	// PublicHost is used in the QR payload and ca_url when set. TLSHosts is a
	// list of extra DNS names/IPs added to the server certificate SAN.
	PublicHost string
	TLSHosts   []string

	DataDir        string
	ServerName     string
	BootstrapToken string
	Timezone       string
	Location       *time.Location

	AccessTokenTTL  time.Duration
	RefreshTokenTTL time.Duration
	PairingTTL      time.Duration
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
		HTTPSAddr:       strings.TrimSpace(get("LANCHAT_HTTPS_ADDR")),
		TLSMode:         strings.ToLower(strings.TrimSpace(get("LANCHAT_TLS"))),
		TLSDir:          strings.TrimSpace(get("LANCHAT_TLS_DIR")),
		PublicHost:      strings.TrimSpace(get("LANCHAT_PUBLIC_HOST")),
		TLSHosts:        splitList(get("LANCHAT_TLS_HOSTS")),
		DataDir:         strings.TrimSpace(get("LANCHAT_DATA_DIR")),
		ServerName:      strings.TrimSpace(get("LANCHAT_SERVER_NAME")),
		BootstrapToken:  get("LANCHAT_BOOTSTRAP_TOKEN"),
		Timezone:        strings.TrimSpace(get("LANCHAT_TIMEZONE")),
		AccessTokenTTL:  AccessTokenTTL,
		RefreshTokenTTL: RefreshTokenTTL,
		PairingTTL:      DefaultPairingTTL,
	}
	if cfg.HTTPAddr == "" {
		cfg.HTTPAddr = DefaultHTTPAddr
	}
	if cfg.HTTPSAddr == "" {
		cfg.HTTPSAddr = DefaultHTTPSAddr
	}
	if cfg.TLSMode == "" {
		cfg.TLSMode = DefaultTLSMode
	}
	if cfg.DataDir == "" {
		cfg.DataDir = DefaultDataDir
	}
	if cfg.TLSDir == "" {
		cfg.TLSDir = filepath.Join(cfg.DataDir, "tls")
	}
	if cfg.ServerName == "" {
		cfg.ServerName = DefaultServerName
	}
	if cfg.Timezone == "" {
		cfg.Timezone = "Local"
	}

	switch cfg.TLSMode {
	case "auto", "on", "off":
	default:
		return Config{}, fmt.Errorf("invalid LANCHAT_TLS %q: want auto, on or off", cfg.TLSMode)
	}
	if err := validateAddr("LANCHAT_HTTP_ADDR", cfg.HTTPAddr); err != nil {
		return Config{}, err
	}
	if err := validateAddr("LANCHAT_HTTPS_ADDR", cfg.HTTPSAddr); err != nil {
		return Config{}, err
	}
	if cfg.TLSMode != "off" && cfg.HTTPAddr == cfg.HTTPSAddr {
		return Config{}, fmt.Errorf("LANCHAT_HTTP_ADDR and LANCHAT_HTTPS_ADDR must differ when TLS is enabled")
	}

	if raw := strings.TrimSpace(get("LANCHAT_PAIRING_TTL")); raw != "" {
		ttl, err := time.ParseDuration(raw)
		if err != nil {
			return Config{}, fmt.Errorf("invalid LANCHAT_PAIRING_TTL %q: %w", raw, err)
		}
		if ttl < MinPairingTTL || ttl > MaxPairingTTL {
			return Config{}, fmt.Errorf(
				"invalid LANCHAT_PAIRING_TTL %q: must be between %s and %s",
				raw, MinPairingTTL, MaxPairingTTL,
			)
		}
		cfg.PairingTTL = ttl
	}

	loc, err := time.LoadLocation(cfg.Timezone)
	if err != nil {
		return Config{}, fmt.Errorf("invalid LANCHAT_TIMEZONE %q: %w", cfg.Timezone, err)
	}
	cfg.Location = loc
	return cfg, nil
}

func splitList(raw string) []string {
	parts := strings.Split(raw, ",")
	out := make([]string, 0, len(parts))
	for _, part := range parts {
		if value := strings.TrimSpace(part); value != "" {
			out = append(out, value)
		}
	}
	return out
}

func validateAddr(name, addr string) error {
	_, port, err := net.SplitHostPort(addr)
	if err != nil {
		return fmt.Errorf("invalid %s %q: %w", name, addr, err)
	}
	number, err := strconv.Atoi(port)
	if err != nil || number < 1 || number > 65535 {
		return fmt.Errorf("invalid %s %q: bad port", name, addr)
	}
	return nil
}

// AddrPort extracts the TCP port from a listen address. It returns fallback
// when the address cannot be parsed.
func AddrPort(addr string, fallback int) int {
	_, port, err := net.SplitHostPort(addr)
	if err != nil {
		return fallback
	}
	number, err := strconv.Atoi(port)
	if err != nil || number < 1 || number > 65535 {
		return fallback
	}
	return number
}

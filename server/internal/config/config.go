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
	DefaultHTTPAddr   = "127.0.0.1:8080"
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

	// The first-run bootstrap token is kept in memory and expires even when
	// nobody uses it. 0 disables expiry (useful for controlled setups/tests).
	DefaultBootstrapTTL = 30 * time.Minute

	// Login hardening: at most 10 failures per minute per IP and per username;
	// the 10th failure locks the key for 15 minutes. A successful login clears
	// both keys. 0 disables the limiter.
	DefaultLoginRateLimit = 10
	DefaultLoginLockout   = 15 * time.Minute

	// Per-user token buckets. 0 disables the corresponding limiter.
	DefaultMessageRateLimit = 30
	DefaultUploadRateLimit  = 10
	DefaultAdminRateLimit   = 60

	// Audit rows older than this are removed by the daily background job.
	// 0 disables audit retention.
	DefaultAuditRetentionDays = 365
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

	DataDir string
	// UpdateDir contains manifest.json and client update binaries served by
	// GET /api/v1/client/update/file/{platform}. Defaults to <DataDir>/updates.
	UpdateDir      string
	ServerName     string
	BootstrapToken string
	Timezone       string
	Location       *time.Location

	AccessTokenTTL  time.Duration
	RefreshTokenTTL time.Duration
	PairingTTL      time.Duration
	BootstrapTTL    time.Duration

	LoginRateLimit int
	LoginLockout   time.Duration

	MessageRateLimit int
	UploadRateLimit  int
	AdminRateLimit   int

	AuditRetentionDays int
}

// Load reads configuration from the process environment.
func Load() (Config, error) {
	return FromEnv(os.Getenv)
}

// FromEnv reads configuration using the provided lookup function. It is
// exported for tests.
func FromEnv(get func(string) string) (Config, error) {
	cfg := Config{
		HTTPAddr:           strings.TrimSpace(get("LANCHAT_HTTP_ADDR")),
		HTTPSAddr:          strings.TrimSpace(get("LANCHAT_HTTPS_ADDR")),
		TLSMode:            strings.ToLower(strings.TrimSpace(get("LANCHAT_TLS"))),
		TLSDir:             strings.TrimSpace(get("LANCHAT_TLS_DIR")),
		PublicHost:         strings.TrimSpace(get("LANCHAT_PUBLIC_HOST")),
		TLSHosts:           splitList(get("LANCHAT_TLS_HOSTS")),
		DataDir:            strings.TrimSpace(get("LANCHAT_DATA_DIR")),
		UpdateDir:          strings.TrimSpace(get("LANCHAT_UPDATE_DIR")),
		ServerName:         strings.TrimSpace(get("LANCHAT_SERVER_NAME")),
		BootstrapToken:     get("LANCHAT_BOOTSTRAP_TOKEN"),
		Timezone:           strings.TrimSpace(get("LANCHAT_TIMEZONE")),
		AccessTokenTTL:     AccessTokenTTL,
		RefreshTokenTTL:    RefreshTokenTTL,
		PairingTTL:         DefaultPairingTTL,
		BootstrapTTL:       DefaultBootstrapTTL,
		LoginRateLimit:     DefaultLoginRateLimit,
		LoginLockout:       DefaultLoginLockout,
		MessageRateLimit:   DefaultMessageRateLimit,
		UploadRateLimit:    DefaultUploadRateLimit,
		AdminRateLimit:     DefaultAdminRateLimit,
		AuditRetentionDays: DefaultAuditRetentionDays,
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
	if cfg.UpdateDir == "" {
		cfg.UpdateDir = filepath.Join(cfg.DataDir, "updates")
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

	if raw := strings.TrimSpace(get("LANCHAT_BOOTSTRAP_TTL")); raw != "" {
		ttl, err := parseNonNegativeDuration("LANCHAT_BOOTSTRAP_TTL", raw)
		if err != nil {
			return Config{}, err
		}
		cfg.BootstrapTTL = ttl
	}
	if raw := strings.TrimSpace(get("LANCHAT_LOGIN_RATE_LIMIT")); raw != "" {
		limit, err := parseNonNegativeInt("LANCHAT_LOGIN_RATE_LIMIT", raw)
		if err != nil {
			return Config{}, err
		}
		cfg.LoginRateLimit = limit
	}
	if raw := strings.TrimSpace(get("LANCHAT_LOGIN_LOCKOUT")); raw != "" {
		lockout, err := parseNonNegativeDuration("LANCHAT_LOGIN_LOCKOUT", raw)
		if err != nil {
			return Config{}, err
		}
		cfg.LoginLockout = lockout
	}
	if raw := strings.TrimSpace(get("LANCHAT_MESSAGE_RATE_LIMIT")); raw != "" {
		limit, err := parseNonNegativeInt("LANCHAT_MESSAGE_RATE_LIMIT", raw)
		if err != nil {
			return Config{}, err
		}
		cfg.MessageRateLimit = limit
	}
	if raw := strings.TrimSpace(get("LANCHAT_UPLOAD_RATE_LIMIT")); raw != "" {
		limit, err := parseNonNegativeInt("LANCHAT_UPLOAD_RATE_LIMIT", raw)
		if err != nil {
			return Config{}, err
		}
		cfg.UploadRateLimit = limit
	}
	if raw := strings.TrimSpace(get("LANCHAT_ADMIN_RATE_LIMIT")); raw != "" {
		limit, err := parseNonNegativeInt("LANCHAT_ADMIN_RATE_LIMIT", raw)
		if err != nil {
			return Config{}, err
		}
		cfg.AdminRateLimit = limit
	}
	if raw := strings.TrimSpace(get("LANCHAT_AUDIT_RETENTION_DAYS")); raw != "" {
		days, err := parseNonNegativeInt("LANCHAT_AUDIT_RETENTION_DAYS", raw)
		if err != nil {
			return Config{}, err
		}
		// Bound the value so days*24h cannot overflow time.Duration.
		if days > 36500 {
			return Config{}, fmt.Errorf(
				"invalid LANCHAT_AUDIT_RETENTION_DAYS %q: must be at most 36500", raw,
			)
		}
		cfg.AuditRetentionDays = days
	}

	loc, err := time.LoadLocation(cfg.Timezone)
	if err != nil {
		return Config{}, fmt.Errorf("invalid LANCHAT_TIMEZONE %q: %w", cfg.Timezone, err)
	}
	cfg.Location = loc
	return cfg, nil
}

func parseNonNegativeInt(name, raw string) (int, error) {
	value, err := strconv.Atoi(raw)
	if err != nil || value < 0 {
		return 0, fmt.Errorf("invalid %s %q: want a non-negative integer", name, raw)
	}
	return value, nil
}

func parseNonNegativeDuration(name, raw string) (time.Duration, error) {
	value, err := time.ParseDuration(raw)
	if err != nil || value < 0 {
		return 0, fmt.Errorf("invalid %s %q: want a non-negative duration", name, raw)
	}
	return value, nil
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

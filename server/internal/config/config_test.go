package config

import (
	"path/filepath"
	"testing"
	"time"
)

func TestFromEnvDefaults(t *testing.T) {
	cfg, err := FromEnv(func(string) string { return "" })
	if err != nil {
		t.Fatalf("FromEnv: %v", err)
	}
	if cfg.HTTPAddr != ":8080" {
		t.Fatalf("HTTPAddr = %q", cfg.HTTPAddr)
	}
	if cfg.HTTPSAddr != ":8443" {
		t.Fatalf("HTTPSAddr = %q", cfg.HTTPSAddr)
	}
	if cfg.TLSMode != "auto" {
		t.Fatalf("TLSMode = %q", cfg.TLSMode)
	}
	if cfg.TLSDir != filepath.Join("./data", "tls") {
		t.Fatalf("TLSDir = %q", cfg.TLSDir)
	}
	if cfg.DataDir != "./data" {
		t.Fatalf("DataDir = %q", cfg.DataDir)
	}
	if cfg.ServerName != "LanChat" {
		t.Fatalf("ServerName = %q", cfg.ServerName)
	}
	if cfg.Timezone != "Local" {
		t.Fatalf("Timezone = %q", cfg.Timezone)
	}
	if cfg.BootstrapToken != "" {
		t.Fatalf("BootstrapToken = %q", cfg.BootstrapToken)
	}
	if cfg.PairingTTL != 10*time.Minute {
		t.Fatalf("PairingTTL = %s", cfg.PairingTTL)
	}
	if cfg.PublicHost != "" || len(cfg.TLSHosts) != 0 {
		t.Fatalf("unexpected public hosts: %+v", cfg)
	}
}

func TestFromEnvOverrides(t *testing.T) {
	values := map[string]string{
		"LANCHAT_HTTP_ADDR":       "127.0.0.1:9000",
		"LANCHAT_HTTPS_ADDR":      "127.0.0.1:9443",
		"LANCHAT_TLS":             "on",
		"LANCHAT_TLS_DIR":         "/tmp/lanchat-tls",
		"LANCHAT_PUBLIC_HOST":     "lanchat.office.local",
		"LANCHAT_TLS_HOSTS":       "chat.office.local, 192.168.1.10 ,",
		"LANCHAT_PAIRING_TTL":     "5m",
		"LANCHAT_DATA_DIR":        "/var/lib/lanchat",
		"LANCHAT_SERVER_NAME":     "Office",
		"LANCHAT_BOOTSTRAP_TOKEN": "secret-token",
		"LANCHAT_TIMEZONE":        "Europe/Moscow",
	}
	cfg, err := FromEnv(func(key string) string { return values[key] })
	if err != nil {
		t.Fatalf("FromEnv: %v", err)
	}
	if cfg.HTTPAddr != "127.0.0.1:9000" ||
		cfg.HTTPSAddr != "127.0.0.1:9443" ||
		cfg.TLSMode != "on" ||
		cfg.TLSDir != "/tmp/lanchat-tls" ||
		cfg.PublicHost != "lanchat.office.local" ||
		cfg.DataDir != "/var/lib/lanchat" ||
		cfg.ServerName != "Office" ||
		cfg.BootstrapToken != "secret-token" ||
		cfg.Timezone != "Europe/Moscow" {
		t.Fatalf("unexpected config: %+v", cfg)
	}
	if len(cfg.TLSHosts) != 2 || cfg.TLSHosts[0] != "chat.office.local" || cfg.TLSHosts[1] != "192.168.1.10" {
		t.Fatalf("TLSHosts = %#v", cfg.TLSHosts)
	}
	if cfg.PairingTTL != 5*time.Minute {
		t.Fatalf("PairingTTL = %s", cfg.PairingTTL)
	}
	if cfg.Location == nil || cfg.Location.String() != "Europe/Moscow" {
		t.Fatalf("unexpected location: %v", cfg.Location)
	}
}

func TestFromEnvTLSDirDefaultsToDataDir(t *testing.T) {
	cfg, err := FromEnv(func(key string) string {
		if key == "LANCHAT_DATA_DIR" {
			return "/var/lib/lanchat"
		}
		return ""
	})
	if err != nil {
		t.Fatalf("FromEnv: %v", err)
	}
	if cfg.TLSDir != "/var/lib/lanchat/tls" {
		t.Fatalf("TLSDir = %q", cfg.TLSDir)
	}
}

func TestFromEnvRejectsInvalidValues(t *testing.T) {
	cases := []map[string]string{
		{"LANCHAT_TLS": "sometimes"},
		{"LANCHAT_TIMEZONE": "Mars/Olympus"},
		{"LANCHAT_PAIRING_TTL": "30s"},
		{"LANCHAT_PAIRING_TTL": "11m"},
		{"LANCHAT_PAIRING_TTL": "soon"},
		{"LANCHAT_HTTP_ADDR": "not-an-address"},
		{"LANCHAT_HTTPS_ADDR": ":99999"},
		{"LANCHAT_HTTP_ADDR": ":8443", "LANCHAT_HTTPS_ADDR": ":8443"},
	}
	for _, values := range cases {
		if _, err := FromEnv(func(key string) string { return values[key] }); err == nil {
			t.Errorf("expected error for %#v", values)
		}
	}
}

func TestAddrPort(t *testing.T) {
	cases := map[string]int{
		":8443":          8443,
		"127.0.0.1:9443": 9443,
		"[::1]:7443":     7443,
		"bad":            8443,
		":0":             8443,
	}
	for addr, want := range cases {
		if got := AddrPort(addr, 8443); got != want {
			t.Errorf("AddrPort(%q) = %d, want %d", addr, got, want)
		}
	}
}

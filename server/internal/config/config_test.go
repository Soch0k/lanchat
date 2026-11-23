package config

import (
	"testing"
)

func TestFromEnvDefaults(t *testing.T) {
	cfg, err := FromEnv(func(string) string { return "" })
	if err != nil {
		t.Fatalf("FromEnv: %v", err)
	}
	if cfg.HTTPAddr != ":8080" {
		t.Fatalf("HTTPAddr = %q", cfg.HTTPAddr)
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
}

func TestFromEnvOverrides(t *testing.T) {
	values := map[string]string{
		"LANCHAT_HTTP_ADDR":       "127.0.0.1:9000",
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
		cfg.DataDir != "/var/lib/lanchat" ||
		cfg.ServerName != "Office" ||
		cfg.BootstrapToken != "secret-token" ||
		cfg.Timezone != "Europe/Moscow" {
		t.Fatalf("unexpected config: %+v", cfg)
	}
	if cfg.Location == nil || cfg.Location.String() != "Europe/Moscow" {
		t.Fatalf("unexpected location: %v", cfg.Location)
	}
}

func TestFromEnvInvalidTimezone(t *testing.T) {
	_, err := FromEnv(func(key string) string {
		if key == "LANCHAT_TIMEZONE" {
			return "Mars/Olympus"
		}
		return ""
	})
	if err == nil {
		t.Fatal("expected invalid timezone error")
	}
}

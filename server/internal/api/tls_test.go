package api

import (
	"net/http/httptest"
	"testing"

	"lanchat/server/internal/config"
)

func TestQRHostSelectionAndPayload(t *testing.T) {
	request := httptest.NewRequest("POST", "https://192.168.1.5:8443/api/v1/auth/pairing/start", nil)

	app := &App{cfg: config.Config{PublicHost: "lanchat.office.local"}}
	if got := app.qrHost(request, ""); got != "lanchat.office.local" {
		t.Fatalf("public host = %q", got)
	}
	if got := app.qrHost(request, "https://pair.example:9443/path"); got != "pair.example" {
		t.Fatalf("server_url host = %q", got)
	}

	app.cfg.PublicHost = ""
	if got := app.qrHost(request, ""); got != "192.168.1.5" {
		t.Fatalf("request host = %q", got)
	}
	ipv6Request := httptest.NewRequest("POST", "https://[fe80::1]:8443/", nil)
	if got := app.qrHost(ipv6Request, ""); got != "fe80::1" {
		t.Fatalf("IPv6 request host = %q", got)
	}

	if got := buildQRPayload("192.168.1.5", 8443, "abc123", "cafp123", "token-value", "user-id"); got !=
		"lanchat://192.168.1.5:8443?fp=abc123&cafp=cafp123&pair=token-value&v=2&uid=user-id" {
		t.Fatalf("QR payload = %q", got)
	}
	if got := buildQRPayload("fe80::1", 8443, "fp", "", "tok", "uid"); got !=
		"lanchat://[fe80::1]:8443?fp=fp&pair=tok&v=2&uid=uid" {
		t.Fatalf("IPv6 QR payload = %q", got)
	}

	app.tls = &TLSInfo{Enabled: true, HTTPSPort: 8443}
	if got := app.caURL(request); got != "https://192.168.1.5:8443/api/v1/server/ca" {
		t.Fatalf("ca_url = %q", got)
	}
	app.cfg.PublicHost = "lanchat.office.local"
	if got := app.caURL(request); got != "https://lanchat.office.local:8443/api/v1/server/ca" {
		t.Fatalf("public ca_url = %q", got)
	}
	app.tls = nil
	if got := app.caURL(request); got != "" {
		t.Fatalf("disabled ca_url = %q", got)
	}
}

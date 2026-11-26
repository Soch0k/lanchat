package api

import (
	"errors"
	"net"
	"net/http"
	"net/url"
	"os"
	"strconv"
	"strings"
)

// TLSInfo is the runtime TLS state supplied by the entry point after the
// listener and certificate material are ready. A nil value means TLS is off.
type TLSInfo struct {
	Enabled             bool
	FingerprintSHA256   string
	CAFingerprintSHA256 string
	HTTPSPort           int
	CAPEM               []byte
}

type tlsView struct {
	Enabled             bool   `json:"enabled"`
	FingerprintSHA256   string `json:"fingerprint_sha256"`
	CAFingerprintSHA256 string `json:"ca_fingerprint_sha256"`
	HTTPSPort           int    `json:"https_port"`
	CAURL               string `json:"ca_url"`
}

func (a *App) tlsEnabled() bool {
	return a.tls != nil && a.tls.Enabled
}

func (a *App) tlsFingerprint() string {
	if !a.tlsEnabled() {
		return ""
	}
	return a.tls.FingerprintSHA256
}

func (a *App) makeTLSView(r *http.Request) tlsView {
	if !a.tlsEnabled() {
		return tlsView{}
	}
	return tlsView{
		Enabled:             true,
		FingerprintSHA256:   a.tls.FingerprintSHA256,
		CAFingerprintSHA256: a.tls.CAFingerprintSHA256,
		HTTPSPort:           a.tls.HTTPSPort,
		CAURL:               a.caURL(r),
	}
}

// caURL returns the public URL of the CA certificate. It uses the configured
// public host when present and the request host otherwise.
func (a *App) caURL(r *http.Request) string {
	if !a.tlsEnabled() {
		return ""
	}
	host := a.qrHost(r, "")
	if host == "" {
		return ""
	}
	return "https://" + joinHostPort(host, a.tls.HTTPSPort) + "/api/v1/server/ca"
}

// qrHost selects the host written into the QR payload and ca_url:
// server_url host, then LANCHAT_PUBLIC_HOST, then the request host.
func (a *App) qrHost(r *http.Request, serverURL string) string {
	if host, err := hostFromValue(serverURL); err == nil && host != "" {
		return host
	}
	if host, err := hostFromValue(a.cfg.PublicHost); err == nil && host != "" {
		return host
	}
	host := hostFromValueOrEmpty(r.Host)
	if host == "" || isUnspecifiedHost(host) {
		if hostname, err := os.Hostname(); err == nil && strings.TrimSpace(hostname) != "" {
			return strings.TrimSpace(hostname)
		}
		return "localhost"
	}
	return host
}

func hostFromValue(raw string) (string, error) {
	value := strings.TrimSpace(raw)
	if value == "" {
		return "", nil
	}
	if !strings.Contains(value, "://") {
		value = "//" + value
	}
	parsed, err := url.Parse(value)
	if err != nil {
		return "", err
	}
	host := parsed.Hostname()
	if host == "" {
		return "", errors.New("missing host")
	}
	return host, nil
}

func hostFromValueOrEmpty(raw string) string {
	host, err := hostFromValue(raw)
	if err != nil {
		return ""
	}
	return host
}

func isUnspecifiedHost(host string) bool {
	ip := net.ParseIP(host)
	return ip != nil && ip.IsUnspecified()
}

func joinHostPort(host string, port int) string {
	if port <= 0 {
		return host
	}
	return net.JoinHostPort(host, strconv.Itoa(port))
}

func buildQRPayload(host string, port int, fingerprint, caFingerprint, token, userID string) string {
	payload := "lanchat://" + joinHostPort(host, port) +
		"?fp=" + url.QueryEscape(fingerprint)
	if caFingerprint != "" {
		payload += "&cafp=" + url.QueryEscape(caFingerprint)
	}
	return payload +
		"&pair=" + url.QueryEscape(token) +
		"&v=2" +
		"&uid=" + url.QueryEscape(userID)
}

// pairingTLSAllowed rejects pairing over plain HTTP. Pairing tokens grant a
// full session, so they must never travel unencrypted.
func (a *App) pairingTLSAllowed(w http.ResponseWriter, r *http.Request) bool {
	if !a.tlsEnabled() || r.TLS == nil {
		a.writeError(w, r, http.StatusConflict, "TLS_DISABLED",
			"Pairing доступен только через HTTPS", nil)
		return false
	}
	return true
}

// handleServerCA serves the local CA certificate for desktop import.
func (a *App) handleServerCA(w http.ResponseWriter, r *http.Request) {
	if !a.tlsEnabled() || len(a.tls.CAPEM) == 0 {
		a.writeError(w, r, http.StatusConflict, "TLS_DISABLED", "TLS не включён", nil)
		return
	}
	w.Header().Set("Content-Type", "application/x-pem-file")
	w.Header().Set("Content-Disposition", `attachment; filename="lanchat-ca.crt"`)
	w.WriteHeader(http.StatusOK)
	if _, err := w.Write(a.tls.CAPEM); err != nil {
		a.logger.Error("write CA certificate", "error", err, "request_id", requestIDFrom(r.Context()))
	}
}

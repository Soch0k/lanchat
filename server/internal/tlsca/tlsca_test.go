package tlsca

import (
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"encoding/hex"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestEnsureGeneratesValidCAAndServerCertificate(t *testing.T) {
	dir := t.TempDir()
	extra := []string{"https://public.lanchat.test:8443/path", "10.44.55.66", "[fe80::1234]:8443"}
	material, err := Ensure(dir, extra)
	if err != nil {
		t.Fatalf("Ensure: %v", err)
	}
	if material.Reused {
		t.Fatal("fresh material must not be marked reused")
	}

	for file, perm := range map[string]os.FileMode{
		"ca.crt":     0o644,
		"ca.key":     0o600,
		"server.crt": 0o644,
		"server.key": 0o600,
	} {
		info, err := os.Stat(filepath.Join(dir, file))
		if err != nil {
			t.Fatalf("stat %s: %v", file, err)
		}
		if info.Mode().Perm() != perm {
			t.Errorf("%s mode = %o, want %o", file, info.Mode().Perm(), perm)
		}
	}

	now := time.Now()
	ca := material.CACert
	if !ca.IsCA || ca.KeyUsage&x509.KeyUsageCertSign == 0 || ca.SignatureAlgorithm != x509.SHA256WithRSA {
		t.Fatalf("unexpected CA: isCA=%v keyUsage=%v sig=%v", ca.IsCA, ca.KeyUsage, ca.SignatureAlgorithm)
	}
	if material.CAKey.N.BitLen() != 2048 {
		t.Errorf("CA key bits = %d", material.CAKey.N.BitLen())
	}
	if ca.NotAfter.Before(now.Add(9*365*24*time.Hour)) || ca.NotAfter.After(now.Add(11*365*24*time.Hour)) {
		t.Errorf("CA NotAfter = %v, want ~10 years", ca.NotAfter)
	}

	server := material.ServerCert
	if server.IsCA || server.SignatureAlgorithm != x509.SHA256WithRSA {
		t.Fatalf("unexpected server certificate: isCA=%v sig=%v", server.IsCA, server.SignatureAlgorithm)
	}
	if material.ServerKey.N.BitLen() != 2048 {
		t.Errorf("server key bits = %d", material.ServerKey.N.BitLen())
	}
	if server.NotAfter.Before(now.Add(360*24*time.Hour)) || server.NotAfter.After(now.Add(366*24*time.Hour)) {
		t.Errorf("server NotAfter = %v, want ~1 year", server.NotAfter)
	}
	if err := server.CheckSignatureFrom(ca); err != nil {
		t.Fatalf("server certificate is not signed by CA: %v", err)
	}

	hosts := desiredHosts(extra)
	for _, dns := range hosts.dns {
		found := false
		for _, actual := range server.DNSNames {
			if actual == dns {
				found = true
				break
			}
		}
		if !found {
			t.Errorf("server SAN is missing DNS %q: %v", dns, server.DNSNames)
		}
	}
	for _, ip := range hosts.ips {
		found := false
		for _, actual := range server.IPAddresses {
			if actual.Equal(ip) {
				found = true
				break
			}
		}
		if !found {
			t.Errorf("server SAN is missing IP %s: %v", ip, server.IPAddresses)
		}
	}
	for _, required := range []string{"localhost", "lanchat.local", "public.lanchat.test"} {
		found := false
		for _, actual := range server.DNSNames {
			if actual == required {
				found = true
				break
			}
		}
		if !found {
			t.Errorf("server SAN is missing %q", required)
		}
	}
	for _, want := range []string{"10.44.55.66", "fe80::1234"} {
		found := false
		for _, actual := range server.IPAddresses {
			if actual.String() == want {
				found = true
				break
			}
		}
		if !found {
			t.Errorf("server SAN is missing IP %s", want)
		}
	}

	sum := sha256.Sum256(server.Raw)
	if got := Fingerprint(server); got != hex.EncodeToString(sum[:]) {
		t.Fatalf("Fingerprint = %q, want %q", got, hex.EncodeToString(sum[:]))
	}
	if len(Fingerprint(server)) != 64 {
		t.Fatalf("fingerprint is not 64 hex characters: %q", Fingerprint(server))
	}
	poolFromCA(t, material.CACertPEM)
}

func TestEnsureReusesAndRegeneratesOnlyServerCertificate(t *testing.T) {
	dir := t.TempDir()
	extra := []string{"192.168.50.10"}
	first, err := Ensure(dir, extra)
	if err != nil {
		t.Fatalf("Ensure: %v", err)
	}

	second, err := Ensure(dir, extra)
	if err != nil {
		t.Fatalf("Ensure (reuse): %v", err)
	}
	if !second.Reused {
		t.Fatal("matching certificate and SAN must be reused")
	}
	if Fingerprint(first.ServerCert) != Fingerprint(second.ServerCert) {
		t.Fatal("server certificate changed on reuse")
	}
	if string(first.CACertPEM) != string(second.CACertPEM) {
		t.Fatal("CA certificate changed on reuse")
	}

	third, err := Ensure(dir, append(extra, "new-host.lanchat.test"))
	if err != nil {
		t.Fatalf("Ensure (new SAN): %v", err)
	}
	if third.Reused {
		t.Fatal("a new SAN host must trigger server certificate regeneration")
	}
	if Fingerprint(first.ServerCert) == Fingerprint(third.ServerCert) {
		t.Fatal("server certificate was not regenerated")
	}
	if string(first.CACertPEM) != string(third.CACertPEM) {
		t.Fatal("valid CA must be reused when only the server certificate changes")
	}
	covered := false
	for _, dns := range third.ServerCert.DNSNames {
		if dns == "new-host.lanchat.test" {
			covered = true
		}
	}
	if !covered {
		t.Fatalf("new host missing from SAN: %v", third.ServerCert.DNSNames)
	}

	// A corrupt server certificate is replaced while the CA stays trusted.
	if err := os.WriteFile(filepath.Join(dir, "server.crt"), []byte("not a certificate"), 0o644); err != nil {
		t.Fatalf("corrupt server cert: %v", err)
	}
	fourth, err := Ensure(dir, append(extra, "new-host.lanchat.test"))
	if err != nil {
		t.Fatalf("Ensure (corrupt server cert): %v", err)
	}
	if string(first.CACertPEM) != string(fourth.CACertPEM) {
		t.Fatal("CA changed after a corrupt server certificate")
	}
	if err := fourth.ServerCert.CheckSignatureFrom(fourth.CACert); err != nil {
		t.Fatalf("regenerated server certificate is not signed by CA: %v", err)
	}
}

func TestEnsureRegeneratesCorruptCA(t *testing.T) {
	dir := t.TempDir()
	first, err := Ensure(dir, nil)
	if err != nil {
		t.Fatalf("Ensure: %v", err)
	}
	if err := os.WriteFile(filepath.Join(dir, "ca.key"), []byte("garbage"), 0o600); err != nil {
		t.Fatalf("corrupt CA key: %v", err)
	}
	second, err := Ensure(dir, nil)
	if err != nil {
		t.Fatalf("Ensure (corrupt CA): %v", err)
	}
	if string(first.CACertPEM) == string(second.CACertPEM) {
		t.Fatal("corrupt CA must be regenerated")
	}
	if err := second.ServerCert.CheckSignatureFrom(second.CACert); err != nil {
		t.Fatalf("server certificate is not signed by regenerated CA: %v", err)
	}
}

func TestTLSConfigServesHTTPS(t *testing.T) {
	material, err := Ensure(t.TempDir(), []string{"127.0.0.1"})
	if err != nil {
		t.Fatalf("Ensure: %v", err)
	}
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	server := &http.Server{
		Handler: http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			w.WriteHeader(http.StatusNoContent)
		}),
		ReadHeaderTimeout: 5 * time.Second,
	}
	tlsListener := tls.NewListener(listener, material.TLSConfig())
	go func() { _ = server.Serve(tlsListener) }()
	t.Cleanup(func() { _ = server.Close() })

	pool := x509.NewCertPool()
	if !pool.AppendCertsFromPEM(material.CACertPEM) {
		t.Fatal("append CA")
	}
	client := &http.Client{Transport: &http.Transport{TLSClientConfig: &tls.Config{
		RootCAs:    pool,
		MinVersion: tls.VersionTLS12,
	}}}
	resp, err := client.Get("https://" + listener.Addr().String() + "/")
	if err != nil {
		t.Fatalf("https GET: %v", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusNoContent {
		t.Fatalf("status = %d", resp.StatusCode)
	}
	if resp.TLS == nil || resp.TLS.Version < tls.VersionTLS12 {
		t.Fatalf("unexpected TLS state: %+v", resp.TLS)
	}
	if len(resp.TLS.PeerCertificates) == 0 {
		t.Fatal("peer certificate is missing")
	}
	if got := Fingerprint(resp.TLS.PeerCertificates[0]); got != Fingerprint(material.ServerCert) {
		t.Fatalf("served certificate fingerprint = %q, want %q", got, Fingerprint(material.ServerCert))
	}

	// TLS 1.1 and older must be rejected.
	legacyClient := &http.Client{Transport: &http.Transport{TLSClientConfig: &tls.Config{
		RootCAs:    pool,
		MaxVersion: tls.VersionTLS11,
	}}}
	if _, err := legacyClient.Get("https://" + listener.Addr().String() + "/"); err == nil {
		t.Fatal("TLS 1.1 handshake unexpectedly succeeded")
	}
}

func poolFromCA(t *testing.T, pem []byte) *x509.CertPool {
	t.Helper()
	pool := x509.NewCertPool()
	if !pool.AppendCertsFromPEM(pem) {
		t.Fatal("CA PEM is not parseable")
	}
	return pool
}

// Package tlsca manages the local LanChat certificate authority and the HTTPS
// server certificate. The CA is self-signed, the leaf is signed by it, and both
// live as PEM files in a single directory.
package tlsca

import (
	"crypto/rand"
	"crypto/rsa"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/hex"
	"encoding/pem"
	"errors"
	"fmt"
	"math/big"
	"net"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

const (
	caKeyBits     = 2048
	serverKeyBits = 2048

	// CAValidity is ten years; ServerValidity is one year.
	CAValidity     = 10 * 365 * 24 * time.Hour
	ServerValidity = 365 * 24 * time.Hour

	caCertFile     = "ca.crt"
	caKeyFile      = "ca.key"
	serverCertFile = "server.crt"
	serverKeyFile  = "server.key"
)

// Material is a loaded or freshly generated CA + server certificate pair.
type Material struct {
	Dir string

	CACert    *x509.Certificate
	CACertPEM []byte
	CAKey     *rsa.PrivateKey

	ServerCert    *x509.Certificate
	ServerCertPEM []byte
	ServerKey     *rsa.PrivateKey
	ServerKeyPEM  []byte

	// Reused reports whether both the CA and the server certificate were
	// loaded from disk without regeneration.
	Reused bool
}

// TLSConfig returns a TLS 1.2+ configuration with the server certificate.
func (m *Material) TLSConfig() *tls.Config {
	return &tls.Config{
		MinVersion: tls.VersionTLS12,
		Certificates: []tls.Certificate{{
			// Send the CA as well: Android pins the stable CA fingerprint and
			// needs the issuer certificate to verify the rotating leaf.
			Certificate: [][]byte{m.ServerCert.Raw, m.CACert.Raw},
			PrivateKey:  m.ServerKey,
			Leaf:        m.ServerCert,
		}},
		// The server uses net/http Serve on a TLS listener, where HTTP/2 is
		// not configured automatically. Advertise only what is actually
		// served, otherwise clients negotiating h2 would fail.
		NextProtos: []string{"http/1.1"},
	}
}

// Fingerprint returns the lowercase hex SHA-256 fingerprint of a certificate.
func Fingerprint(cert *x509.Certificate) string {
	if cert == nil {
		return ""
	}
	sum := sha256.Sum256(cert.Raw)
	return hex.EncodeToString(sum[:])
}

// Ensure loads or creates the CA and server certificate in dir. extraHosts
// (public host, LANCHAT_TLS_HOSTS) are added to the certificate SAN together
// with localhost, the machine hostname, every interface IP and lanchat.local.
// Existing material is reused when the CA is valid and the server certificate
// is valid, signed by that CA, and covers all required hosts.
func Ensure(dir string, extraHosts []string) (*Material, error) {
	if strings.TrimSpace(dir) == "" {
		return nil, errors.New("tlsca: directory is required")
	}
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return nil, fmt.Errorf("tlsca: create directory: %w", err)
	}
	hosts := desiredHosts(extraHosts)
	now := time.Now()

	ca, caErr := loadCA(dir)
	caChanged := false
	if caErr != nil || !ca.usable(now) {
		generated, err := generateCA()
		if err != nil {
			return nil, err
		}
		ca = generated
		caChanged = true
	}

	server, serverErr := loadServer(dir)
	serverChanged := false
	if serverErr != nil || !server.valid(ca, hosts, now) {
		generated, err := generateServer(ca, hosts)
		if err != nil {
			return nil, err
		}
		server = generated
		serverChanged = true
	}

	if caChanged {
		if err := writeFileAtomic(filepath.Join(dir, caCertFile), ca.certPEM, 0o644); err != nil {
			return nil, err
		}
		if err := writeFileAtomic(filepath.Join(dir, caKeyFile), ca.keyPEM, 0o600); err != nil {
			return nil, err
		}
	}
	if serverChanged {
		if err := writeFileAtomic(filepath.Join(dir, serverCertFile), server.certPEM, 0o644); err != nil {
			return nil, err
		}
		if err := writeFileAtomic(filepath.Join(dir, serverKeyFile), server.keyPEM, 0o600); err != nil {
			return nil, err
		}
	}
	// Existing key files might have been created by an older release.
	_ = os.Chmod(filepath.Join(dir, caKeyFile), 0o600)
	_ = os.Chmod(filepath.Join(dir, serverKeyFile), 0o600)

	return &Material{
		Dir:           dir,
		CACert:        ca.cert,
		CACertPEM:     ca.certPEM,
		CAKey:         ca.key,
		ServerCert:    server.cert,
		ServerCertPEM: server.certPEM,
		ServerKey:     server.key,
		ServerKeyPEM:  server.keyPEM,
		Reused:        !caChanged && !serverChanged,
	}, nil
}

type caState struct {
	cert    *x509.Certificate
	certPEM []byte
	key     *rsa.PrivateKey
	keyPEM  []byte
}

type serverState struct {
	cert    *x509.Certificate
	certPEM []byte
	key     *rsa.PrivateKey
	keyPEM  []byte
}

func (c *caState) usable(now time.Time) bool {
	if c == nil || c.cert == nil || c.key == nil {
		return false
	}
	cert := c.cert
	if !cert.IsCA || cert.KeyUsage&x509.KeyUsageCertSign == 0 {
		return false
	}
	if cert.SignatureAlgorithm != x509.SHA256WithRSA {
		return false
	}
	if now.Before(cert.NotBefore) || now.Add(time.Hour).After(cert.NotAfter) {
		return false
	}
	if c.key.N.BitLen() < caKeyBits {
		return false
	}
	if !publicKeysEqual(cert.PublicKey, &c.key.PublicKey) {
		return false
	}
	return cert.CheckSignature(cert.SignatureAlgorithm, cert.RawTBSCertificate, cert.Signature) == nil
}

func (s *serverState) valid(ca *caState, hosts hostSet, now time.Time) bool {
	if s == nil || s.cert == nil || s.key == nil || ca == nil {
		return false
	}
	cert := s.cert
	if cert.IsCA || cert.SignatureAlgorithm != x509.SHA256WithRSA {
		return false
	}
	if now.Before(cert.NotBefore) || !now.Before(cert.NotAfter) {
		return false
	}
	if cert.NotAfter.After(ca.cert.NotAfter) {
		return false
	}
	if s.key.N.BitLen() < serverKeyBits {
		return false
	}
	if !publicKeysEqual(cert.PublicKey, &s.key.PublicKey) {
		return false
	}
	if err := cert.CheckSignatureFrom(ca.cert); err != nil {
		return false
	}
	hasServerAuth := false
	for _, usage := range cert.ExtKeyUsage {
		if usage == x509.ExtKeyUsageServerAuth {
			hasServerAuth = true
			break
		}
	}
	if !hasServerAuth {
		return false
	}
	return certCoversHosts(cert, hosts)
}

type hostSet struct {
	dns []string
	ips []net.IP
}

func desiredHosts(extra []string) hostSet {
	set := hostSet{}
	addDNS := func(name string) {
		name = strings.ToLower(strings.TrimSuffix(strings.TrimSpace(name), "."))
		if name == "" {
			return
		}
		for _, existing := range set.dns {
			if existing == name {
				return
			}
		}
		set.dns = append(set.dns, name)
	}
	addIP := func(ip net.IP) {
		if ip == nil {
			return
		}
		for _, existing := range set.ips {
			if existing.Equal(ip) {
				return
			}
		}
		set.ips = append(set.ips, ip)
	}

	addDNS("localhost")
	addDNS("lanchat.local")
	if hostname, err := os.Hostname(); err == nil {
		addDNS(hostname)
		if short, _, ok := strings.Cut(hostname, "."); ok {
			addDNS(short)
		}
	}
	if addrs, err := net.InterfaceAddrs(); err == nil {
		for _, addr := range addrs {
			var ip net.IP
			switch value := addr.(type) {
			case *net.IPNet:
				ip = value.IP
			case *net.IPAddr:
				ip = value.IP
			}
			// Link-local IPv6 and multicast addresses change when an
			// interface toggles. Including them forced a new server
			// certificate (and broke leaf pins) for no client-visible reason.
			if ip == nil || ip.IsUnspecified() || ip.IsMulticast() ||
				ip.IsLinkLocalUnicast() || ip.IsLinkLocalMulticast() {
				continue
			}
			addIP(ip)
		}
	}
	for _, raw := range extra {
		host := normalizeExtraHost(raw)
		if host == "" {
			continue
		}
		if ip := net.ParseIP(host); ip != nil {
			addIP(ip)
			continue
		}
		addDNS(host)
	}
	sort.Strings(set.dns)
	sort.Slice(set.ips, func(i, j int) bool {
		return set.ips[i].String() < set.ips[j].String()
	})
	return set
}

func normalizeExtraHost(raw string) string {
	value := strings.TrimSpace(raw)
	if value == "" {
		return ""
	}
	if strings.Contains(value, "://") {
		if parsed, err := url.Parse(value); err == nil && parsed.Host != "" {
			value = parsed.Host
		}
	}
	if host, _, err := net.SplitHostPort(value); err == nil {
		value = host
	} else if strings.HasPrefix(value, "[") && strings.HasSuffix(value, "]") {
		value = strings.TrimSuffix(strings.TrimPrefix(value, "["), "]")
	}
	return strings.TrimSuffix(strings.TrimSpace(value), ".")
}

func certCoversHosts(cert *x509.Certificate, hosts hostSet) bool {
	if len(hosts.dns) == 0 && len(hosts.ips) == 0 {
		return true
	}
	for _, required := range hosts.dns {
		found := false
		for _, actual := range cert.DNSNames {
			if strings.EqualFold(strings.TrimSuffix(actual, "."), required) {
				found = true
				break
			}
		}
		if !found {
			return false
		}
	}
	for _, required := range hosts.ips {
		found := false
		for _, actual := range cert.IPAddresses {
			if actual.Equal(required) {
				found = true
				break
			}
		}
		if !found {
			return false
		}
	}
	return true
}

func generateCA() (*caState, error) {
	key, err := rsa.GenerateKey(rand.Reader, caKeyBits)
	if err != nil {
		return nil, fmt.Errorf("tlsca: generate CA key: %w", err)
	}
	serial, err := randomSerial()
	if err != nil {
		return nil, err
	}
	now := time.Now()
	template := &x509.Certificate{
		SerialNumber:          serial,
		Subject:               pkix.Name{CommonName: "LanChat Local CA", Organization: []string{"LanChat"}},
		NotBefore:             now.Add(-5 * time.Minute),
		NotAfter:              now.Add(CAValidity),
		KeyUsage:              x509.KeyUsageCertSign | x509.KeyUsageCRLSign | x509.KeyUsageDigitalSignature,
		BasicConstraintsValid: true,
		IsCA:                  true,
		MaxPathLen:            0,
		MaxPathLenZero:        true,
		SignatureAlgorithm:    x509.SHA256WithRSA,
	}
	der, err := x509.CreateCertificate(rand.Reader, template, template, &key.PublicKey, key)
	if err != nil {
		return nil, fmt.Errorf("tlsca: create CA certificate: %w", err)
	}
	cert, err := x509.ParseCertificate(der)
	if err != nil {
		return nil, fmt.Errorf("tlsca: parse CA certificate: %w", err)
	}
	keyPEM, err := encodeKey(key)
	if err != nil {
		return nil, err
	}
	return &caState{
		cert:    cert,
		certPEM: pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der}),
		key:     key,
		keyPEM:  keyPEM,
	}, nil
}

func generateServer(ca *caState, hosts hostSet) (*serverState, error) {
	key, err := rsa.GenerateKey(rand.Reader, serverKeyBits)
	if err != nil {
		return nil, fmt.Errorf("tlsca: generate server key: %w", err)
	}
	serial, err := randomSerial()
	if err != nil {
		return nil, err
	}
	now := time.Now()
	notAfter := now.Add(ServerValidity)
	if ca.cert.NotAfter.Before(notAfter) {
		notAfter = ca.cert.NotAfter.Add(-time.Minute)
	}
	commonName := "lanchat.local"
	if len(hosts.dns) > 0 {
		commonName = hosts.dns[0]
	}
	template := &x509.Certificate{
		SerialNumber:          serial,
		Subject:               pkix.Name{CommonName: commonName, Organization: []string{"LanChat"}},
		NotBefore:             now.Add(-5 * time.Minute),
		NotAfter:              notAfter,
		KeyUsage:              x509.KeyUsageDigitalSignature | x509.KeyUsageKeyEncipherment,
		ExtKeyUsage:           []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		BasicConstraintsValid: true,
		DNSNames:              append([]string(nil), hosts.dns...),
		IPAddresses:           append([]net.IP(nil), hosts.ips...),
		SignatureAlgorithm:    x509.SHA256WithRSA,
	}
	der, err := x509.CreateCertificate(rand.Reader, template, ca.cert, &key.PublicKey, ca.key)
	if err != nil {
		return nil, fmt.Errorf("tlsca: create server certificate: %w", err)
	}
	cert, err := x509.ParseCertificate(der)
	if err != nil {
		return nil, fmt.Errorf("tlsca: parse server certificate: %w", err)
	}
	keyPEM, err := encodeKey(key)
	if err != nil {
		return nil, err
	}
	return &serverState{
		cert:    cert,
		certPEM: pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der}),
		key:     key,
		keyPEM:  keyPEM,
	}, nil
}

func loadCA(dir string) (*caState, error) {
	certPEM, err := os.ReadFile(filepath.Join(dir, caCertFile))
	if err != nil {
		return nil, err
	}
	keyPEM, err := os.ReadFile(filepath.Join(dir, caKeyFile))
	if err != nil {
		return nil, err
	}
	cert, err := parseCertificate(certPEM)
	if err != nil {
		return nil, err
	}
	key, err := parseKey(keyPEM)
	if err != nil {
		return nil, err
	}
	return &caState{cert: cert, certPEM: certPEM, key: key, keyPEM: keyPEM}, nil
}

func loadServer(dir string) (*serverState, error) {
	certPEM, err := os.ReadFile(filepath.Join(dir, serverCertFile))
	if err != nil {
		return nil, err
	}
	keyPEM, err := os.ReadFile(filepath.Join(dir, serverKeyFile))
	if err != nil {
		return nil, err
	}
	cert, err := parseCertificate(certPEM)
	if err != nil {
		return nil, err
	}
	key, err := parseKey(keyPEM)
	if err != nil {
		return nil, err
	}
	return &serverState{cert: cert, certPEM: certPEM, key: key, keyPEM: keyPEM}, nil
}

func parseCertificate(data []byte) (*x509.Certificate, error) {
	block, _ := pem.Decode(data)
	if block == nil || block.Type != "CERTIFICATE" {
		return nil, errors.New("tlsca: invalid certificate PEM")
	}
	cert, err := x509.ParseCertificate(block.Bytes)
	if err != nil {
		return nil, fmt.Errorf("tlsca: parse certificate: %w", err)
	}
	return cert, nil
}

func parseKey(data []byte) (*rsa.PrivateKey, error) {
	block, _ := pem.Decode(data)
	if block == nil {
		return nil, errors.New("tlsca: invalid private key PEM")
	}
	if key, err := x509.ParsePKCS1PrivateKey(block.Bytes); err == nil {
		return key, nil
	}
	parsed, err := x509.ParsePKCS8PrivateKey(block.Bytes)
	if err != nil {
		return nil, fmt.Errorf("tlsca: parse private key: %w", err)
	}
	key, ok := parsed.(*rsa.PrivateKey)
	if !ok {
		return nil, errors.New("tlsca: private key is not RSA")
	}
	return key, nil
}

func encodeKey(key *rsa.PrivateKey) ([]byte, error) {
	der, err := x509.MarshalPKCS8PrivateKey(key)
	if err != nil {
		return nil, fmt.Errorf("tlsca: marshal private key: %w", err)
	}
	return pem.EncodeToMemory(&pem.Block{Type: "PRIVATE KEY", Bytes: der}), nil
}

func publicKeysEqual(public any, key *rsa.PublicKey) bool {
	rsaPublic, ok := public.(*rsa.PublicKey)
	if !ok {
		return false
	}
	return rsaPublic.Equal(key)
}

func randomSerial() (*big.Int, error) {
	limit := new(big.Int).Lsh(big.NewInt(1), 128)
	serial, err := rand.Int(rand.Reader, limit)
	if err != nil {
		return nil, fmt.Errorf("tlsca: generate serial: %w", err)
	}
	if serial.Sign() == 0 {
		serial = big.NewInt(1)
	}
	return serial, nil
}

func writeFileAtomic(path string, data []byte, perm os.FileMode) error {
	dir := filepath.Dir(path)
	tmp, err := os.CreateTemp(dir, ".tmp-*")
	if err != nil {
		return fmt.Errorf("tlsca: create %s: %w", path, err)
	}
	tmpName := tmp.Name()
	defer os.Remove(tmpName)
	if err := tmp.Chmod(perm); err != nil {
		tmp.Close()
		return fmt.Errorf("tlsca: chmod %s: %w", path, err)
	}
	if _, err := tmp.Write(data); err != nil {
		tmp.Close()
		return fmt.Errorf("tlsca: write %s: %w", path, err)
	}
	if err := tmp.Sync(); err != nil {
		tmp.Close()
		return fmt.Errorf("tlsca: sync %s: %w", path, err)
	}
	if err := tmp.Close(); err != nil {
		return fmt.Errorf("tlsca: close %s: %w", path, err)
	}
	if err := os.Rename(tmpName, path); err != nil {
		return fmt.Errorf("tlsca: rename %s: %w", path, err)
	}
	return nil
}

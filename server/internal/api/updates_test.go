package api_test

import (
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"lanchat/server/internal/config"
)

type updateResponse struct {
	UpdateAvailable bool   `json:"update_available"`
	LatestVersion   string `json:"latest_version"`
	DownloadURL     string `json:"download_url"`
	SHA256          string `json:"sha256"`
	Mandatory       bool   `json:"mandatory"`
	Notes           string `json:"notes"`
}

func newUpdateTestEnv(t *testing.T, updateDir string) *testEnv {
	t.Helper()
	return newTestEnvWith(t, testBootstrapToken, func(cfg *config.Config) {
		cfg.UpdateDir = updateDir
	}, nil)
}

func writeUpdateFile(t *testing.T, path string, data []byte) {
	t.Helper()
	if err := os.WriteFile(path, data, 0o600); err != nil {
		t.Fatalf("write %s: %v", path, err)
	}
}

func TestClientUpdateManifestAndDownload(t *testing.T) {
	root := t.TempDir()
	updateDir := filepath.Join(root, "updates")
	if err := os.MkdirAll(updateDir, 0o700); err != nil {
		t.Fatalf("mkdir updates: %v", err)
	}
	content := []byte("fake windows installer")
	writeUpdateFile(t, filepath.Join(updateDir, "lanchat-win10.exe"), content)
	writeUpdateFile(t, filepath.Join(updateDir, "manifest.json"), []byte(`{
		"latest": {
			"windows10": {"version":"0.3.0","file":"lanchat-win10.exe","sha256":"ABC123"},
			"windows7":  {"version":"0.3.0","file":"lanchat-win7.exe","sha256":"DEF456"},
			"linux":     {"version":"0.3.0","file":"lanchat-linux.tar.gz","sha256":"111"},
			"android":   {"version":"0.3.0","file":"lanchat.apk","sha256":"222"}
		},
		"minimum": {"windows10":"0.2.5","android":{"version":"0.2.0"}},
		"notes": "Critical fixes"
	}`))
	env := newUpdateTestEnv(t, updateDir)

	status, data, _ := env.request("GET",
		"/api/v1/client/update?platform=windows10&version=0.2.0", nil, "", "")
	if status != http.StatusOK {
		t.Fatalf("update status = %d, body = %s", status, data)
	}
	update := decode[updateResponse](t, data)
	if !update.UpdateAvailable || update.LatestVersion != "0.3.0" ||
		update.DownloadURL != "/api/v1/client/update/file/windows10" ||
		update.SHA256 != "ABC123" || !update.Mandatory || update.Notes != "Critical fixes" {
		t.Fatalf("unexpected update response: %s", data)
	}

	// Newest version: no update. Between minimum and latest: optional.
	status, data, _ = env.request("GET",
		"/api/v1/client/update?platform=windows10&version=0.3.0", nil, "", "")
	if status != http.StatusOK {
		t.Fatalf("current update status = %d, body = %s", status, data)
	}
	if current := decode[updateResponse](t, data); current.UpdateAvailable || current.Mandatory {
		t.Fatalf("update reported for current version: %s", data)
	}
	status, data, _ = env.request("GET",
		"/api/v1/client/update?platform=windows10&version=0.2.6", nil, "", "")
	if status != http.StatusOK {
		t.Fatalf("optional update status = %d, body = %s", status, data)
	}
	if optional := decode[updateResponse](t, data); !optional.UpdateAvailable || optional.Mandatory {
		t.Fatalf("unexpected optional update: %s", data)
	}
	// Android minimum may be encoded as an object too.
	status, data, _ = env.request("GET",
		"/api/v1/client/update?platform=android&version=0.1.0", nil, "", "")
	if status != http.StatusOK {
		t.Fatalf("android update status = %d, body = %s", status, data)
	}
	if android := decode[updateResponse](t, data); !android.Mandatory {
		t.Fatalf("android minimum object was not honoured: %s", data)
	}

	// Unknown and missing platform are validation errors, never guesses.
	status, data, _ = env.request("GET",
		"/api/v1/client/update?platform=windows11", nil, "", "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("unknown platform status = %d, body = %s", status, data)
	}

	status, data, headers := env.rawRequest("GET",
		"/api/v1/client/update/file/windows10", nil, "", nil)
	if status != http.StatusOK || string(data) != string(content) {
		t.Fatalf("update download = %d, body = %q", status, data)
	}
	if !strings.Contains(headers.Get("Content-Disposition"), "lanchat-win10.exe") ||
		headers.Get("X-Checksum-Sha256") != "abc123" ||
		headers.Get("X-Content-Type-Options") != "nosniff" {
		t.Fatalf("unexpected update headers: %+v", headers)
	}
	status, data, _ = env.rawRequest("HEAD",
		"/api/v1/client/update/file/windows10", nil, "", nil)
	if status != http.StatusOK {
		t.Fatalf("update HEAD = %d, body = %s", status, data)
	}
	status, _, _ = env.rawRequest("GET",
		"/api/v1/client/update/file/windows11", nil, "", nil)
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("unknown platform download = %d", status)
	}
}

func TestClientUpdateWithoutManifest(t *testing.T) {
	updateDir := filepath.Join(t.TempDir(), "empty-updates")
	if err := os.MkdirAll(updateDir, 0o700); err != nil {
		t.Fatalf("mkdir updates: %v", err)
	}
	env := newUpdateTestEnv(t, updateDir)

	status, data, _ := env.request("GET",
		"/api/v1/client/update?platform=linux&version=0.1.0", nil, "", "")
	if status != http.StatusNoContent || len(data) != 0 {
		t.Fatalf("missing manifest status = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET",
		"/api/v1/client/update/file/linux", nil, "", nil)
	if status != http.StatusNotFound {
		t.Fatalf("missing manifest download = %d, body = %s", status, data)
	}
}

func TestClientUpdateRejectsUnsafeManifestPaths(t *testing.T) {
	root := t.TempDir()
	updateDir := filepath.Join(root, "updates")
	if err := os.MkdirAll(updateDir, 0o700); err != nil {
		t.Fatalf("mkdir updates: %v", err)
	}
	writeUpdateFile(t, filepath.Join(root, "secret.txt"), []byte("must not leak"))
	manifest := map[string]any{
		"latest": map[string]any{
			"linux": map[string]any{
				"version": "9.9.9", "file": "../secret.txt", "sha256": "x",
			},
		},
	}
	raw, err := json.Marshal(manifest)
	if err != nil {
		t.Fatalf("marshal manifest: %v", err)
	}
	writeUpdateFile(t, filepath.Join(updateDir, "manifest.json"), raw)
	env := newUpdateTestEnv(t, updateDir)

	// The path is rejected as a manifest configuration error and is not
	// advertised.
	status, data, _ := env.request("GET",
		"/api/v1/client/update?platform=linux&version=0.1.0", nil, "", "")
	if status != http.StatusNoContent {
		t.Fatalf("unsafe manifest status = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET",
		"/api/v1/client/update/file/linux", nil, "", nil)
	if status != http.StatusNotFound || strings.Contains(string(data), "must not leak") {
		t.Fatalf("unsafe update file = %d, body = %q", status, data)
	}
}

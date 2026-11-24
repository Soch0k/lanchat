package api

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"mime"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
)

const (
	maxUpdateManifestBytes = 1 << 20 // 1 MiB
	updateManifestFilename = "manifest.json"
)

var errUpdateManifestMissing = errors.New("update manifest is missing")

type updateEntry struct {
	Version string `json:"version"`
	File    string `json:"file"`
	SHA256  string `json:"sha256"`
}

type updateManifest struct {
	Latest  map[string]updateEntry     `json:"latest"`
	Minimum map[string]json.RawMessage `json:"minimum"`
	Notes   string                     `json:"notes"`
}

type clientUpdateResponse struct {
	UpdateAvailable bool   `json:"update_available"`
	LatestVersion   string `json:"latest_version"`
	DownloadURL     string `json:"download_url"`
	SHA256          string `json:"sha256"`
	Mandatory       bool   `json:"mandatory"`
	Notes           string `json:"notes"`
}

// supportedUpdatePlatforms is also the download allow-list. Client-supplied
// strings never become paths or SQL values.
var supportedUpdatePlatforms = map[string]bool{
	"windows10": true,
	"windows7":  true,
	"linux":     true,
	"android":   true,
}

func normalizeUpdatePlatform(raw string) string {
	value := strings.ToLower(strings.TrimSpace(raw))
	if supportedUpdatePlatforms[value] {
		return value
	}
	return ""
}

func (a *App) loadUpdateManifest() (updateManifest, error) {
	path := filepath.Join(a.updateDir, updateManifestFilename)
	info, err := os.Lstat(path)
	if errors.Is(err, os.ErrNotExist) {
		return updateManifest{}, errUpdateManifestMissing
	}
	if err != nil {
		return updateManifest{}, fmt.Errorf("stat update manifest: %w", err)
	}
	if info.Mode()&os.ModeSymlink != 0 || !info.Mode().IsRegular() {
		return updateManifest{}, errors.New("update manifest must be a regular file")
	}
	if info.Size() > maxUpdateManifestBytes {
		return updateManifest{}, fmt.Errorf("update manifest exceeds %d bytes", maxUpdateManifestBytes)
	}
	file, err := os.Open(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return updateManifest{}, errUpdateManifestMissing
		}
		return updateManifest{}, fmt.Errorf("open update manifest: %w", err)
	}
	defer file.Close()

	var manifest updateManifest
	decoder := json.NewDecoder(io.LimitReader(file, maxUpdateManifestBytes+1))
	if err := decoder.Decode(&manifest); err != nil {
		return updateManifest{}, fmt.Errorf("decode update manifest: %w", err)
	}
	return manifest, nil
}

// minimumVersion accepts either {"windows10":"0.2.0"} or
// {"windows10":{"version":"0.2.0"}} in the manifest.
func (m updateManifest) minimumVersion(platform string) string {
	raw, ok := m.Minimum[platform]
	if !ok || len(raw) == 0 {
		return ""
	}
	var version string
	if err := json.Unmarshal(raw, &version); err == nil {
		return strings.TrimSpace(version)
	}
	var entry updateEntry
	if err := json.Unmarshal(raw, &entry); err == nil {
		return strings.TrimSpace(entry.Version)
	}
	return ""
}

func (a *App) handleClientUpdate(w http.ResponseWriter, r *http.Request) {
	platform := normalizeUpdatePlatform(r.URL.Query().Get("platform"))
	if platform == "" {
		a.fail(w, r, validationError(map[string]string{
			"platform": "допустимо windows10, windows7, linux или android",
		}))
		return
	}
	requestedVersion := strings.TrimSpace(r.URL.Query().Get("version"))

	manifest, err := a.loadUpdateManifest()
	if errors.Is(err, errUpdateManifestMissing) {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	latest, ok := manifest.Latest[platform]
	latest.Version = strings.TrimSpace(latest.Version)
	latest.File = strings.TrimSpace(latest.File)
	latest.SHA256 = strings.TrimSpace(latest.SHA256)
	if !ok || latest.Version == "" || latest.File == "" {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	if _, err := safeUpdateFilename(latest.File); err != nil {
		a.logger.Error("update manifest has unsafe file name",
			"platform", platform, "file", latest.File)
		w.WriteHeader(http.StatusNoContent)
		return
	}

	minimum := manifest.minimumVersion(platform)
	available := requestedVersion == "" || versionLess(requestedVersion, latest.Version)
	mandatory := false
	if available && requestedVersion != "" {
		mandatory = minimum != "" && versionLess(requestedVersion, minimum)
	}

	a.writeJSON(w, r, http.StatusOK, clientUpdateResponse{
		UpdateAvailable: available,
		LatestVersion:   latest.Version,
		DownloadURL:     "/api/v1/client/update/file/" + platform,
		SHA256:          latest.SHA256,
		Mandatory:       mandatory,
		Notes:           manifest.Notes,
	})
}

func (a *App) handleClientUpdateFile(w http.ResponseWriter, r *http.Request) {
	platform := normalizeUpdatePlatform(r.PathValue("platform"))
	if platform == "" {
		a.fail(w, r, validationError(map[string]string{
			"platform": "допустимо windows10, windows7, linux или android",
		}))
		return
	}
	manifest, err := a.loadUpdateManifest()
	if errors.Is(err, errUpdateManifestMissing) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	entry, ok := manifest.Latest[platform]
	if !ok {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}
	filename, err := safeUpdateFilename(entry.File)
	if err != nil {
		a.logger.Error("update manifest has unsafe file name", "platform", platform, "error", err)
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}
	path := filepath.Join(a.updateDir, filename)
	// Reject symlinked update files: a safe basename alone must not allow the
	// endpoint to serve a target outside LANCHAT_UPDATE_DIR.
	lstat, err := os.Lstat(path)
	if errors.Is(err, os.ErrNotExist) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if lstat.Mode()&os.ModeSymlink != 0 || !lstat.Mode().IsRegular() {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}
	file, err := os.Open(path)
	if errors.Is(err, os.ErrNotExist) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if info.IsDir() {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Обновление не найдено", nil)
		return
	}

	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Header().Set("Content-Disposition", contentDisposition(filename))
	if sha := strings.TrimSpace(entry.SHA256); sha != "" {
		w.Header().Set("X-Checksum-Sha256", strings.ToLower(sha))
	}
	http.ServeContent(w, r, filename, info.ModTime(), file)
}

func contentDisposition(filename string) string {
	value := mime.FormatMediaType("attachment", map[string]string{"filename": filename})
	if value == "" {
		return "attachment"
	}
	return value
}

// safeUpdateFilename allows only a single basename inside the update dir. The
// manifest is operator-controlled, but path traversal must still be impossible
// if it is edited by mistake or by a compromised deployment pipeline.
func safeUpdateFilename(name string) (string, error) {
	name = strings.TrimSpace(name)
	if name == "" || name == "." || name == ".." {
		return "", errors.New("empty update file name")
	}
	if filepath.Base(name) != name || strings.ContainsAny(name, `/\`) {
		return "", errors.New("update file name must not contain path separators")
	}
	for _, ch := range name {
		if ch < 0x20 || ch == 0x7f {
			return "", errors.New("update file name contains control characters")
		}
	}
	return name, nil
}

func versionLess(requested, latest string) bool {
	if requested == "" {
		return true
	}
	cmp, ok := compareVersions(requested, latest)
	if !ok {
		// An unparsable client version is treated as older, which is the safe
		// default for update delivery.
		return true
	}
	return cmp < 0
}

func compareVersions(a, b string) (int, bool) {
	left, ok := parseVersionParts(a)
	if !ok {
		return 0, false
	}
	right, ok := parseVersionParts(b)
	if !ok {
		return 0, false
	}
	length := len(left)
	if len(right) > length {
		length = len(right)
	}
	for i := 0; i < length; i++ {
		var lv, rv int
		if i < len(left) {
			lv = left[i]
		}
		if i < len(right) {
			rv = right[i]
		}
		if lv < rv {
			return -1, true
		}
		if lv > rv {
			return 1, true
		}
	}
	return 0, true
}

func parseVersionParts(raw string) ([]int, bool) {
	raw = strings.TrimSpace(strings.ToLower(raw))
	raw = strings.TrimPrefix(raw, "v")
	if raw == "" {
		return nil, false
	}
	if cut := strings.IndexAny(raw, "-+"); cut >= 0 {
		raw = raw[:cut]
	}
	if raw == "" {
		return nil, false
	}
	parts := strings.Split(raw, ".")
	out := make([]int, 0, len(parts))
	for _, part := range parts {
		if part == "" {
			return nil, false
		}
		value, err := strconv.Atoi(part)
		if err != nil || value < 0 {
			return nil, false
		}
		out = append(out, value)
	}
	return out, true
}

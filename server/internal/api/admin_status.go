package api

import (
	"context"
	"net/http"
	"time"

	"lanchat/server/internal/store"
	"lanchat/server/internal/version"
)

type adminStatusDisk struct {
	FreeBytes  int64 `json:"free_bytes"`
	TotalBytes int64 `json:"total_bytes"`
	UsedBytes  int64 `json:"used_bytes"`
}

type adminStatusTLS struct {
	Enabled           bool   `json:"enabled"`
	Fingerprint       string `json:"fingerprint"`
	FingerprintSHA256 string `json:"fingerprint_sha256"`
	HTTPSPort         int    `json:"https_port"`
	CAURL             string `json:"ca_url"`
}

type adminStatusCleanup struct {
	Running bool    `json:"running"`
	LastAt  *string `json:"last_at"`
	NextAt  string  `json:"next_at"`
}

type adminStatusResponse struct {
	Status        string             `json:"status"`
	Version       string             `json:"version"`
	Protocol      int                `json:"protocol"`
	ServerEpoch   string             `json:"server_epoch"`
	UptimeSeconds int64              `json:"uptime_seconds"`
	StartedAt     string             `json:"started_at"`
	Time          string             `json:"time"`
	DB            string             `json:"db"`
	Storage       string             `json:"storage"`
	Disk          adminStatusDisk    `json:"disk"`
	Counts        store.StatusCounts `json:"counts"`
	Cleanup       adminStatusCleanup `json:"cleanup"`
	TLS           adminStatusTLS     `json:"tls"`
}

// handleAdminStatus aggregates operational state for the desktop admin panel.
// It never returns token, password or key material; the TLS block only exposes
// the public leaf fingerprint and CA URL.
func (a *App) handleAdminStatus(w http.ResponseWriter, r *http.Request) {
	ctx, cancel := context.WithTimeout(r.Context(), 3*time.Second)
	defer cancel()

	settings, settingsErr := a.store.GetSettings(ctx)

	status := "ok"
	dbStatus := "ok"
	storageStatus := "ok"
	if settingsErr != nil {
		a.logger.Error("admin status settings check failed",
			"error", settingsErr, "request_id", requestIDFrom(r.Context()))
		dbStatus = "error"
		status = "degraded"
	}

	if err := a.store.Ping(ctx); err != nil {
		a.logger.Error("admin status db check failed",
			"error", err, "request_id", requestIDFrom(r.Context()))
		dbStatus = "error"
		status = "degraded"
	}

	var disk adminStatusDisk
	if free, total, err := store.DiskStats(a.cfg.DataDir); err != nil {
		a.logger.Error("admin status disk check failed",
			"error", err, "request_id", requestIDFrom(r.Context()))
		storageStatus = "error"
		status = "degraded"
	} else {
		disk.FreeBytes = free
		disk.TotalBytes = total
		if total > free {
			disk.UsedBytes = total - free
		}
	}

	lastCleanup, err := a.storage.LastCleanupAt(ctx)
	if err != nil {
		a.logger.Error("admin status cleanup check failed",
			"error", err, "request_id", requestIDFrom(r.Context()))
		storageStatus = "error"
		status = "degraded"
	}

	counts, err := a.store.StatusCounts(ctx)
	if err != nil {
		a.logger.Error("admin status counts failed",
			"error", err, "request_id", requestIDFrom(r.Context()))
		dbStatus = "error"
		status = "degraded"
	}

	startedAt := a.startedAt
	if startedAt.IsZero() {
		startedAt = time.Now().UTC()
	}
	uptime := int64(time.Since(startedAt).Seconds())
	if uptime < 0 {
		uptime = 0
	}
	httpsPort := 0
	if a.tlsEnabled() {
		httpsPort = a.tls.HTTPSPort
	}

	a.writeJSON(w, r, http.StatusOK, adminStatusResponse{
		Status:        status,
		Version:       version.Version,
		Protocol:      version.Protocol,
		ServerEpoch:   settings.ServerEpoch,
		UptimeSeconds: uptime,
		StartedAt:     store.FormatTime(startedAt),
		Time:          store.Now(),
		DB:            dbStatus,
		Storage:       storageStatus,
		Disk:          disk,
		Counts:        counts,
		Cleanup: adminStatusCleanup{
			Running: a.storage.CleanupRunning(),
			LastAt:  lastCleanup,
			NextAt:  a.storage.NextCleanupAt(),
		},
		TLS: adminStatusTLS{
			Enabled:           a.tlsEnabled(),
			Fingerprint:       a.tlsFingerprint(),
			FingerprintSHA256: a.tlsFingerprint(),
			HTTPSPort:         httpsPort,
			CAURL:             a.caURL(r),
		},
	})
}

package api

import (
	"context"
	"net/http"
	"time"

	"lanchat/server/internal/store"
	"lanchat/server/internal/version"
)

type quotaView struct {
	QuotaBytes           int64 `json:"quota_bytes"`
	DailyExtraQuotaBytes int64 `json:"daily_extra_quota_bytes"`
	CleanupBytes         int64 `json:"cleanup_bytes"`
	QuotaEffectiveToday  int64 `json:"quota_effective_today"`
}

type serverSummary struct {
	Name           string  `json:"name"`
	Version        string  `json:"version"`
	Protocol       int     `json:"protocol"`
	ServerEpoch    string  `json:"server_epoch"`
	Epoch          string  `json:"epoch"`
	TLS            tlsView `json:"tls"`
	Fingerprint    string  `json:"fingerprint"`
	TLSFingerprint string  `json:"tls_fingerprint"`
}

type serverInfoResponse struct {
	Name           string    `json:"name"`
	Version        string    `json:"version"`
	Protocol       int       `json:"protocol"`
	ServerEpoch    string    `json:"server_epoch"`
	Epoch          string    `json:"epoch"`
	Timezone       string    `json:"timezone"`
	Time           string    `json:"time"`
	Quota          quotaView `json:"quota"`
	TLS            tlsView   `json:"tls"`
	Fingerprint    string    `json:"fingerprint"`
	TLSFingerprint string    `json:"tls_fingerprint"`
}

// handleHealth is intentionally minimal and does not expose business data.
func (a *App) handleHealth(w http.ResponseWriter, r *http.Request) {
	ctx, cancel := context.WithTimeout(r.Context(), 3*time.Second)
	defer cancel()

	dbStatus := "ok"
	status := "ok"
	if err := a.store.Ping(ctx); err != nil {
		a.logger.Error("health check failed", "error", err, "request_id", requestIDFrom(r.Context()))
		dbStatus = "error"
		status = "degraded"
	}
	storageStatus := "ok"
	if _, _, err := store.DiskStats(a.cfg.DataDir); err != nil {
		a.logger.Error("health storage check failed", "error", err, "request_id", requestIDFrom(r.Context()))
		storageStatus = "error"
		status = "degraded"
	}

	httpStatus := http.StatusOK
	if status != "ok" {
		httpStatus = http.StatusServiceUnavailable
	}
	a.writeJSON(w, r, httpStatus, map[string]any{
		"status":  status,
		"version": version.Version,
		"time":    store.Now(),
		"db":      dbStatus,
		"storage": storageStatus,
	})
}

// handleServerInfo is public because clients need the name, epoch and TLS
// fingerprint before login, discovery and pairing.
func (a *App) handleServerInfo(w http.ResponseWriter, r *http.Request) {
	settings, err := a.store.GetSettings(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, serverInfoResponse{
		Name:        a.cfg.ServerName,
		Version:     version.Version,
		Protocol:    version.Protocol,
		ServerEpoch: settings.ServerEpoch,
		Epoch:       settings.ServerEpoch,
		Timezone:    a.cfg.Timezone,
		Time:        store.Now(),
		Quota: quotaView{
			QuotaBytes:           settings.QuotaBytes,
			DailyExtraQuotaBytes: settings.DailyExtraQuotaBytes,
			CleanupBytes:         settings.CleanupBytes,
			QuotaEffectiveToday:  settings.QuotaBytes + settings.DailyExtraQuotaBytes,
		},
		TLS:            a.makeTLSView(r),
		Fingerprint:    a.tlsFingerprint(),
		TLSFingerprint: a.tlsFingerprint(),
	})
}

func (a *App) makeServerSummary(settings store.Settings, r *http.Request) serverSummary {
	return serverSummary{
		Name:           a.cfg.ServerName,
		Version:        version.Version,
		Protocol:       version.Protocol,
		ServerEpoch:    settings.ServerEpoch,
		Epoch:          settings.ServerEpoch,
		TLS:            a.makeTLSView(r),
		Fingerprint:    a.tlsFingerprint(),
		TLSFingerprint: a.tlsFingerprint(),
	}
}

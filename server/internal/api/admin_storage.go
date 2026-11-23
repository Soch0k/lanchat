package api

import (
	"math"
	"net/http"

	"lanchat/server/internal/store"
)

const maxDailyExtraQuotaBytes int64 = 10 << 30 // 10 GiB, per storage spec

type storageSettingsResponse struct {
	QuotaBytes           int64  `json:"quota_bytes"`
	DailyExtraQuotaBytes int64  `json:"daily_extra_quota_bytes"`
	CleanupBytes         int64  `json:"cleanup_bytes"`
	QuotaEffectiveToday  int64  `json:"quota_effective_today"`
	ServerEpoch          string `json:"server_epoch"`
	Timezone             string `json:"timezone"`
	UpdatedAt            string `json:"updated_at"`
}

func (a *App) storageSettingsView(settings store.Settings) storageSettingsResponse {
	return storageSettingsResponse{
		QuotaBytes:           settings.QuotaBytes,
		DailyExtraQuotaBytes: settings.DailyExtraQuotaBytes,
		CleanupBytes:         settings.CleanupBytes,
		QuotaEffectiveToday:  settings.QuotaBytes + settings.DailyExtraQuotaBytes,
		ServerEpoch:          settings.ServerEpoch,
		Timezone:             a.cfg.Timezone,
		UpdatedAt:            settings.UpdatedAt,
	}
}

func (a *App) handleAdminGetStorage(w http.ResponseWriter, r *http.Request) {
	settings, err := a.store.GetSettings(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, a.storageSettingsView(settings))
}

type storageUpdateRequest struct {
	QuotaBytes           *int64 `json:"quota_bytes"`
	DailyExtraQuotaBytes *int64 `json:"daily_extra_quota_bytes"`
	CleanupBytes         *int64 `json:"cleanup_bytes"`
}

func (a *App) handleAdminPutStorage(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req storageUpdateRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}

	fields := map[string]string{}
	if req.QuotaBytes == nil {
		fields["quota_bytes"] = "обязательное поле"
	}
	if req.DailyExtraQuotaBytes == nil {
		fields["daily_extra_quota_bytes"] = "обязательное поле"
	}
	if req.CleanupBytes == nil {
		fields["cleanup_bytes"] = "обязательное поле"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}
	q, e, c := *req.QuotaBytes, *req.DailyExtraQuotaBytes, *req.CleanupBytes
	if q <= 0 {
		fields["quota_bytes"] = "Q должна быть больше 0"
	}
	if e < 0 {
		fields["daily_extra_quota_bytes"] = "E не может быть отрицательной"
	}
	if e > maxDailyExtraQuotaBytes {
		fields["daily_extra_quota_bytes"] = "E не может превышать 10 ГиБ"
	}
	if c <= 0 {
		fields["cleanup_bytes"] = "C должна быть больше 0"
	}
	if c > 0 && q > 0 && c > q {
		fields["cleanup_bytes"] = "C не может превышать Q"
	}
	if q > 0 && e >= 0 && q > math.MaxInt64-e {
		fields["quota_bytes"] = "Q + E выходит за допустимый диапазон"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	effective := q + e
	_, diskTotal, err := store.DiskStats(a.cfg.DataDir)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	// Q + E must fit comfortably on the volume (spec: <= 80%).
	if diskTotal > 0 && effective > diskTotal-diskTotal/5 {
		err := validationError(map[string]string{
			"quota_bytes": "Q + E не должна превышать 80% объёма диска",
		})
		err.Details = map[string]any{
			"fields":     map[string]string{"quota_bytes": "Q + E не должна превышать 80% объёма диска"},
			"effective":  effective,
			"disk_total": diskTotal,
			"max_bytes":  diskTotal - diskTotal/5,
		}
		a.fail(w, r, err)
		return
	}

	oldSettings, err := a.store.GetSettings(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	audit := a.auditEntry(r, actor.ID, "admin.storage_updated", "settings", "storage", map[string]any{
		"old": map[string]int64{
			"quota_bytes":             oldSettings.QuotaBytes,
			"daily_extra_quota_bytes": oldSettings.DailyExtraQuotaBytes,
			"cleanup_bytes":           oldSettings.CleanupBytes,
		},
		"new": map[string]int64{
			"quota_bytes":             q,
			"daily_extra_quota_bytes": e,
			"cleanup_bytes":           c,
		},
	})
	settings, err := a.store.UpdateStorageSettings(r.Context(), q, e, c, audit)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	a.logger.Info("storage settings updated",
		"actor_id", actor.ID,
		"quota_bytes", q,
		"daily_extra_quota_bytes", e,
		"cleanup_bytes", c,
		"request_id", requestIDFrom(r.Context()),
	)
	a.writeJSON(w, r, http.StatusOK, a.storageSettingsView(settings))
}

type storageUsageResponse struct {
	storageSettingsResponse
	UsedBytes      int64 `json:"used_bytes"`
	ReservedBytes  int64 `json:"reserved_bytes"`
	ProtectedBytes int64 `json:"protected_bytes"`
	// Short aliases match the terminology used in the protocol draft and docs.
	Used          int64 `json:"used"`
	Reserved      int64 `json:"reserved"`
	Protected     int64 `json:"protected"`
	EffectiveUsed int64 `json:"effective_used"`
	DiskFree      int64 `json:"disk_free"`
	DiskTotal     int64 `json:"disk_total"`
	DiskReserve   int64 `json:"disk_reserve"`
}

func (a *App) handleAdminStorageUsage(w http.ResponseWriter, r *http.Request) {
	settings, err := a.store.GetSettings(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	usage, err := a.store.GetUsage(r.Context(), a.cfg.DataDir)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	diskReserve := usage.DiskTotal / 10
	if diskReserve < 1<<30 {
		diskReserve = 1 << 30
	}
	a.writeJSON(w, r, http.StatusOK, storageUsageResponse{
		storageSettingsResponse: a.storageSettingsView(settings),
		UsedBytes:               usage.UsedBytes,
		ReservedBytes:           usage.ReservedBytes,
		ProtectedBytes:          usage.ProtectedBytes,
		Used:                    usage.UsedBytes,
		Reserved:                usage.ReservedBytes,
		Protected:               usage.ProtectedBytes,
		EffectiveUsed:           usage.UsedBytes + usage.ReservedBytes,
		DiskFree:                usage.DiskFree,
		DiskTotal:               usage.DiskTotal,
		DiskReserve:             diskReserve,
	})
}

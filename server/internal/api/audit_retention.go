package api

import (
	"context"
	"time"

	"lanchat/server/internal/store"
)

// CleanupAudit deletes audit rows older than the configured retention period.
// A zero/negative retention disables deletion. The job is best-effort: callers
// log the error and the next daily run retries.
func (a *App) CleanupAudit(ctx context.Context) (int64, error) {
	if a.auditRetention <= 0 {
		return 0, nil
	}
	cutoff := a.now().UTC().Add(-a.auditRetention)
	deleted, err := a.store.DeleteAuditBefore(ctx, store.FormatTime(cutoff))
	if err != nil {
		return 0, err
	}
	if deleted > 0 {
		a.logger.Info("audit retention cleanup",
			"deleted", deleted,
			"cutoff", store.FormatTime(cutoff),
			"retention_days", int(a.auditRetention/(24*time.Hour)),
		)
	}
	return deleted, nil
}

func (a *App) auditCleanupLoop(ctx context.Context) {
	if _, err := a.CleanupAudit(ctx); err != nil {
		a.logger.Warn("audit retention cleanup failed", "error", err)
	}

	ticker := time.NewTicker(a.auditCleanupInterval)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			if _, err := a.CleanupAudit(ctx); err != nil {
				a.logger.Warn("audit retention cleanup failed", "error", err)
			}
		}
	}
}

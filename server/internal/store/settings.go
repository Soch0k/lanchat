package store

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
)

// Settings is the single settings row. It contains the v2 storage quota model:
// Q = quota_bytes, E = daily_extra_quota_bytes, C = cleanup_bytes.
//
// ProtectActiveTasks/TaskGraceDays/TaskProtectionMaxDays are deprecated no-ops
// kept for schema/API compatibility: all attachments are retention candidates
// and task refs are ACL-only.
type Settings struct {
	QuotaBytes            int64
	DailyExtraQuotaBytes  int64
	CleanupBytes          int64
	ServerEpoch           string
	Timezone              string
	DiskPressureCleanup   bool
	ProtectActiveTasks    bool
	TaskGraceDays         int
	TaskProtectionMaxDays int
	HistoryPrunedYear     int
	UpdatedAt             string
}

// GetSettings returns the server settings row.
func (s *Store) GetSettings(ctx context.Context) (Settings, error) {
	var (
		settings     Settings
		diskPressure int
		protectTasks int
	)
	err := s.db.QueryRowContext(ctx, `
		SELECT quota_bytes, daily_extra_quota_bytes, cleanup_bytes,
		       server_epoch, timezone, disk_pressure_cleanup,
		       protect_active_tasks, task_grace_days,
		       task_protection_max_days, history_pruned_year, updated_at
		FROM settings WHERE id = 1`,
	).Scan(
		&settings.QuotaBytes, &settings.DailyExtraQuotaBytes,
		&settings.CleanupBytes, &settings.ServerEpoch, &settings.Timezone,
		&diskPressure, &protectTasks, &settings.TaskGraceDays,
		&settings.TaskProtectionMaxDays, &settings.HistoryPrunedYear,
		&settings.UpdatedAt,
	)
	if errors.Is(err, sql.ErrNoRows) {
		return Settings{}, fmt.Errorf("settings row is missing")
	}
	if err != nil {
		return Settings{}, fmt.Errorf("get settings: %w", err)
	}
	settings.DiskPressureCleanup = diskPressure != 0
	settings.ProtectActiveTasks = protectTasks != 0
	return settings, nil
}

// UpdateStorageSettings updates Q/E/C and writes an audit record atomically.
func (s *Store) UpdateStorageSettings(
	ctx context.Context,
	quotaBytes, dailyExtraQuotaBytes, cleanupBytes int64,
	audit AuditEntry,
) (Settings, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Settings{}, fmt.Errorf("begin storage settings: %w", err)
	}
	defer tx.Rollback()

	now := Now()
	if _, err := tx.ExecContext(ctx, `
		UPDATE settings SET
			quota_bytes = ?, daily_extra_quota_bytes = ?, cleanup_bytes = ?,
			updated_at = ?
		WHERE id = 1`,
		quotaBytes, dailyExtraQuotaBytes, cleanupBytes, now,
	); err != nil {
		return Settings{}, fmt.Errorf("update storage settings: %w", err)
	}
	if err := insertAudit(ctx, tx, audit); err != nil {
		return Settings{}, err
	}
	if err := tx.Commit(); err != nil {
		return Settings{}, fmt.Errorf("commit storage settings: %w", err)
	}
	return s.GetSettings(ctx)
}

// SetTimezone stores the configured IANA timezone for display/audit purposes.
func (s *Store) SetTimezone(ctx context.Context, timezone string) error {
	_, err := s.db.ExecContext(ctx,
		`UPDATE settings SET timezone = ? WHERE id = 1`, timezone)
	if err != nil {
		return fmt.Errorf("set timezone: %w", err)
	}
	return nil
}

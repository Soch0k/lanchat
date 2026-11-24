package store

import (
	"context"
	"fmt"
)

// Usage contains storage counters used by the admin panel. ProtectedBytes is
// kept for API compatibility and is always zero: no attachment class is
// protected from retention cleanup (task/task_source refs are ACL-only).
type Usage struct {
	UsedBytes      int64
	ReservedBytes  int64
	ProtectedBytes int64
	DiskFree       int64
	DiskTotal      int64
}

// GetUsage computes current blob usage, reservations and filesystem space.
func (s *Store) GetUsage(ctx context.Context, dataDir string) (Usage, error) {
	var usage Usage

	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(size), 0) FROM blobs
		WHERE deleted_at IS NULL AND ref_count > 0`,
	).Scan(&usage.UsedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum used bytes: %w", err)
	}

	// Completed uploads retain their reservation until the attachment is
	// linked (or the unlinked-attachment TTL expires).
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(reserved_bytes), 0) FROM upload_sessions
		WHERE status IN ('open', 'complete') AND reserved_bytes > 0`,
	).Scan(&usage.ReservedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum reserved bytes: %w", err)
	}

	// No attachment class is protected from retention cleanup anymore. The
	// legacy counter is normalised by migration 0005 and kept at zero.
	usage.ProtectedBytes = 0

	free, total, err := DiskStats(dataDir)
	if err != nil {
		return Usage{}, err
	}
	usage.DiskFree = free
	usage.DiskTotal = total
	return usage, nil
}



package store

import (
	"context"
	"fmt"
	"syscall"
)

// Usage contains storage counters used by the admin panel. Files/uploads are
// implemented in a later workstream; until then used/reserved/protected are
// normally zero.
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

	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(reserved_bytes), 0) FROM upload_sessions
		WHERE status = 'open' AND expires_at > ?`,
		Now(),
	).Scan(&usage.ReservedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum reserved bytes: %w", err)
	}

	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(size), 0) FROM blobs
		WHERE deleted_at IS NULL AND protected_ref_count > 0`,
	).Scan(&usage.ProtectedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum protected bytes: %w", err)
	}

	free, total, err := DiskStats(dataDir)
	if err != nil {
		return Usage{}, err
	}
	usage.DiskFree = free
	usage.DiskTotal = total
	return usage, nil
}

// DiskStats returns free and total bytes of the filesystem containing path.
func DiskStats(path string) (free, total int64, err error) {
	var stat syscall.Statfs_t
	if err := syscall.Statfs(path, &stat); err != nil {
		return 0, 0, fmt.Errorf("statfs %s: %w", path, err)
	}
	blockSize := int64(stat.Bsize)
	free = int64(stat.Bavail) * blockSize
	total = int64(stat.Blocks) * blockSize
	return free, total, nil
}

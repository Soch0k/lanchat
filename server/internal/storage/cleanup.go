package storage

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"time"

	"lanchat/server/internal/store"
)

// Usage reads real counters. It does not take the service lock: SQLite
// snapshots are consistent and the admin panel should stay responsive during a
// long cleanup.
func (s *Service) Usage(ctx context.Context) (Usage, error) {
	return s.usageLocked(ctx, s.Now())
}

func (s *Service) usageLocked(ctx context.Context, _ time.Time) (Usage, error) {
	var usage Usage
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(size), 0), COUNT(*) FROM blobs
		WHERE deleted_at IS NULL AND ref_count > 0`,
	).Scan(&usage.UsedBytes, &usage.ActiveBlobs); err != nil {
		return Usage{}, fmt.Errorf("sum used bytes: %w", err)
	}
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(reserved_bytes), 0) FROM upload_sessions
		WHERE status IN ('open', 'complete') AND reserved_bytes > 0`,
	).Scan(&usage.ReservedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum reserved bytes: %w", err)
	}
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(size), 0) FROM blobs
		WHERE deleted_at IS NULL AND protected_ref_count > 0`,
	).Scan(&usage.ProtectedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum protected bytes: %w", err)
	}
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(b.size), 0) FROM blobs b
		WHERE b.deleted_at IS NULL AND b.ref_count > 0
		  AND EXISTS (
		      SELECT 1 FROM attachment_refs ar
		      JOIN attachments a ON a.id = ar.attachment_id
		      WHERE a.blob_id = b.id AND ar.ref_type = 'saved'
		        AND ar.revoked_at IS NULL
		  )`,
	).Scan(&usage.SavedBytes); err != nil {
		return Usage{}, fmt.Errorf("sum saved bytes: %w", err)
	}
	if err := s.db.QueryRowContext(ctx, `
		SELECT COUNT(*) FROM attachments WHERE linked_at IS NULL AND deleted_at IS NULL`,
	).Scan(&usage.UnlinkedCount); err != nil {
		return Usage{}, fmt.Errorf("count unlinked uploads: %w", err)
	}
	free, total, err := s.diskStats(s.dataDir)
	if err != nil {
		return Usage{}, err
	}
	usage.DiskFree = free
	usage.DiskTotal = total
	usage.DiskReserve = s.diskReserve(total)
	return usage, nil
}

func (s *Service) usedBytesLocked(ctx context.Context) (int64, error) {
	var used int64
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(size), 0) FROM blobs
		WHERE deleted_at IS NULL AND ref_count > 0`).Scan(&used); err != nil {
		return 0, fmt.Errorf("sum used bytes: %w", err)
	}
	return used, nil
}

func (s *Service) reservedBytesLocked(ctx context.Context) (int64, error) {
	var reserved int64
	if err := s.db.QueryRowContext(ctx, `
		SELECT COALESCE(SUM(reserved_bytes), 0) FROM upload_sessions
		WHERE status IN ('open', 'complete') AND reserved_bytes > 0`).Scan(&reserved); err != nil {
		return 0, fmt.Errorf("sum reserved bytes: %w", err)
	}
	return reserved, nil
}

// candidate is one unprotected blob eligible for eviction.
type candidate struct {
	BlobID string
	Size   int64
}

func (s *Service) oldestCandidateLocked(ctx context.Context, exclude map[string]bool) (candidate, bool, error) {
	query := `
		SELECT b.id, b.size
		FROM blobs b
		JOIN attachments a ON a.blob_id = b.id
		JOIN attachment_refs ar ON ar.attachment_id = a.id AND ar.revoked_at IS NULL
		WHERE b.deleted_at IS NULL AND b.ref_count > 0 AND b.protected_ref_count = 0
		  AND NOT EXISTS (
		      SELECT 1 FROM attachment_refs pr
		      JOIN attachments pa ON pa.id = pr.attachment_id
		      WHERE pa.blob_id = b.id AND pr.revoked_at IS NULL
		        AND pr.ref_type IN ('task', 'task_source')
		  )`
	args := []any{}
	if len(exclude) > 0 {
		query += ` AND b.id NOT IN (` + placeholders(len(exclude)) + `)`
		for blobID := range exclude {
			args = append(args, blobID)
		}
	}
	query += `
		GROUP BY b.id, b.size, b.created_at
		ORDER BY MIN(ar.created_at) ASC, b.created_at ASC, b.id ASC
		LIMIT 1`
	var c candidate
	err := s.db.QueryRowContext(ctx, query, args...).Scan(&c.BlobID, &c.Size)
	if errors.Is(err, sql.ErrNoRows) {
		return candidate{}, false, nil
	}
	if err != nil {
		return candidate{}, false, fmt.Errorf("find cleanup candidate: %w", err)
	}
	return c, true, nil
}

func placeholders(n int) string {
	if n <= 0 {
		return "''"
	}
	out := make([]byte, 0, n*2)
	for i := 0; i < n; i++ {
		if i > 0 {
			out = append(out, ',')
		}
		out = append(out, '?')
	}
	return string(out)
}

type deletedRef struct {
	AttachmentID string
	MessageID    sql.NullString
	ChatID       sql.NullString
}

// deleteBlobLocked tombstones one blob, revokes all its refs, tombstones its
// attachments, emits file.deleted/attachment.deleted events and removes the
// physical file. The database state is rechecked inside the transaction to
// avoid racing a concurrent link.
func (s *Service) deleteBlobLocked(ctx context.Context, blobID, reason string, now time.Time) (freed int64, deletedAttachments int64, skipped bool, err error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return 0, 0, false, fmt.Errorf("begin delete blob: %w", err)
	}
	defer tx.Rollback()

	var (
		size      int64
		protected int64
		deletedAt sql.NullString
	)
	err = tx.QueryRowContext(ctx, `
		SELECT size, protected_ref_count, deleted_at
		FROM blobs WHERE id = ?`, blobID,
	).Scan(&size, &protected, &deletedAt)
	if errors.Is(err, sql.ErrNoRows) {
		return 0, 0, false, nil
	}
	if err != nil {
		return 0, 0, false, fmt.Errorf("load cleanup blob: %w", err)
	}
	if deletedAt.Valid {
		return 0, 0, false, nil
	}
	if protected > 0 {
		return 0, 0, true, nil
	}
	if reason == "unlinked" {
		// Recheck inside the write transaction: a user may link or save this
		// attachment after the candidate query but before deletion. If that
		// happened, leave the file alone; normal retention will see it later.
		var linked, activeRefs int64
		if err := tx.QueryRowContext(ctx, `
			SELECT COUNT(*) FROM attachments
			WHERE blob_id = ? AND (linked_at IS NOT NULL OR message_id IS NOT NULL)`,
			blobID).Scan(&linked); err != nil {
			return 0, 0, false, fmt.Errorf("recheck linked attachments: %w", err)
		}
		if err := tx.QueryRowContext(ctx, `
			SELECT COUNT(*) FROM attachment_refs ar
			JOIN attachments a ON a.id = ar.attachment_id
			WHERE a.blob_id = ? AND ar.revoked_at IS NULL`, blobID).Scan(&activeRefs); err != nil {
			return 0, 0, false, fmt.Errorf("recheck attachment refs: %w", err)
		}
		if linked > 0 || activeRefs > 0 {
			return 0, 0, true, nil
		}
	}
	// refCount == 0 is allowed for expired unlinked uploads and orphan cleanup:
	// the blob has no active refs and can be removed safely.

	rows, err := tx.QueryContext(ctx, `
		SELECT DISTINCT a.id, a.message_id, m.chat_id
		FROM attachments a
		LEFT JOIN messages m ON m.id = a.message_id
		WHERE a.blob_id = ?`, blobID)
	if err != nil {
		return 0, 0, false, fmt.Errorf("list cleanup attachments: %w", err)
	}
	refs := make([]deletedRef, 0, 1)
	for rows.Next() {
		var ref deletedRef
		if err := rows.Scan(&ref.AttachmentID, &ref.MessageID, &ref.ChatID); err != nil {
			rows.Close()
			return 0, 0, false, fmt.Errorf("scan cleanup attachment: %w", err)
		}
		refs = append(refs, ref)
	}
	if err := rows.Close(); err != nil {
		return 0, 0, false, fmt.Errorf("close cleanup attachments: %w", err)
	}
	if err := rows.Err(); err != nil {
		return 0, 0, false, fmt.Errorf("iterate cleanup attachments: %w", err)
	}

	ts := formatTime(now)
	if _, err := tx.ExecContext(ctx, `
		UPDATE attachment_refs SET revoked_at = ?
		WHERE attachment_id IN (SELECT id FROM attachments WHERE blob_id = ?)
		  AND revoked_at IS NULL`, ts, blobID); err != nil {
		return 0, 0, false, fmt.Errorf("revoke blob refs: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE attachments
		SET deleted_at = COALESCE(deleted_at, ?),
		    deleted_reason = CASE WHEN deleted_at IS NULL THEN ? ELSE deleted_reason END
		WHERE blob_id = ?`, ts, reason, blobID); err != nil {
		return 0, 0, false, fmt.Errorf("tombstone blob attachments: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE blobs SET deleted_at = ?, ref_count = 0, protected_ref_count = 0
		WHERE id = ?`, ts, blobID); err != nil {
		return 0, 0, false, fmt.Errorf("tombstone blob: %w", err)
	}
	// A deleted blob must not keep a completed-upload reservation alive.
	if _, err := tx.ExecContext(ctx, `
		UPDATE upload_sessions
		SET status = 'expired', reserved_bytes = 0
		WHERE reserved_bytes > 0 AND status = 'complete'
		  AND attachment_id IN (SELECT id FROM attachments WHERE blob_id = ?)`,
		blobID); err != nil {
		return 0, 0, false, fmt.Errorf("release deleted blob reservation: %w", err)
	}
	for _, ref := range refs {
		if err := insertDeletedEvent(ctx, tx, "attachment.deleted", ts, ref, reason); err != nil {
			return 0, 0, false, err
		}
		if err := insertDeletedEvent(ctx, tx, "file.deleted", ts, ref, reason); err != nil {
			return 0, 0, false, err
		}
	}
	if err := tx.Commit(); err != nil {
		return 0, 0, false, fmt.Errorf("commit delete blob: %w", err)
	}
	s.removeBlobFile(blobID)
	return size, int64(len(refs)), false, nil
}

func insertDeletedEvent(ctx context.Context, tx *sql.Tx, eventType, ts string, ref deletedRef, reason string) error {
	payload := map[string]any{
		"attachment_id": ref.AttachmentID,
		"message_id":    nil,
		"chat_id":       nil,
		"reason":        reason,
		"deleted_at":    ts,
	}
	if ref.MessageID.Valid {
		payload["message_id"] = ref.MessageID.String
	}
	if ref.ChatID.Valid {
		payload["chat_id"] = ref.ChatID.String
	}
	raw, err := json.Marshal(payload)
	if err != nil {
		return fmt.Errorf("marshal cleanup event: %w", err)
	}
	var chatID any
	if ref.ChatID.Valid {
		chatID = ref.ChatID.String
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO events (type, ts, actor_id, chat_id, data_json)
		VALUES (?, ?, NULL, ?, ?)`, eventType, ts, chatID, string(raw)); err != nil {
		return fmt.Errorf("insert %s event: %w", eventType, err)
	}
	return nil
}

// evictForQuotaLocked removes the oldest unprotected blobs until the new upload
// fits into Q + E. It records an upload_pressure cleanup run when it deletes
// anything.
func (s *Service) evictForQuotaLocked(ctx context.Context, settings store.Settings, needSize int64, now time.Time) (int64, error) {
	target := settings.QuotaBytes + settings.DailyExtraQuotaBytes
	before, err := s.usedBytesLocked(ctx)
	if err != nil {
		return 0, err
	}
	reserved, err := s.reservedBytesLocked(ctx)
	if err != nil {
		return 0, err
	}
	if before+reserved+needSize <= target {
		return 0, nil
	}

	live := before
	freed := int64(0)
	deletedBlobs := int64(0)
	deletedAttachments := int64(0)
	attempted := make(map[string]bool)
	for live+reserved+needSize > target {
		c, ok, err := s.oldestCandidateLocked(ctx, attempted)
		if err != nil {
			return freed, err
		}
		if !ok {
			break
		}
		size, attachments, skipped, err := s.deleteBlobLocked(ctx, c.BlobID, "quota_exceeded", now)
		if err != nil {
			return freed, err
		}
		if skipped || size == 0 {
			attempted[c.BlobID] = true
			continue
		}
		live -= size
		freed += size
		deletedBlobs++
		deletedAttachments += attachments
	}
	if freed > 0 {
		after, err := s.usedBytesLocked(ctx)
		if err != nil {
			return freed, err
		}
		if _, err := s.recordCleanupRun(ctx, cleanupRecord{
			Trigger: "upload_pressure", StartedAt: now.Truncate(time.Millisecond),
			Before: before, After: after, Freed: freed,
			DeletedBlobs: deletedBlobs, DeletedAttachments: deletedAttachments,
			Status: "completed", Details: map[string]any{"need_bytes": needSize, "target_bytes": target},
		}); err != nil {
			s.logger.Warn("record upload pressure cleanup", "error", err)
		}
	}
	return freed, nil
}

// RunScheduledCleanup is the 00:00 / catch-up job.
func (s *Service) RunScheduledCleanup(ctx context.Context) (CleanupRun, error) {
	return s.RunCleanup(ctx, "scheduled", "00:00")
}

// RunCleanup runs the same retention algorithm for scheduled/manual triggers.
func (s *Service) RunCleanup(ctx context.Context, trigger, reason string) (CleanupRun, error) {
	if !s.running.CompareAndSwap(false, true) {
		return CleanupRun{}, ErrCleanupInProgress
	}
	defer s.running.Store(false)

	s.mu.Lock()
	defer s.mu.Unlock()

	started := s.Now()
	if _, err := s.cleanupExpiredUploadsLocked(ctx, started); err != nil {
		s.logger.Warn("expire uploads during cleanup", "error", err)
	}
	beforeUsage, err := s.usageLocked(ctx, started)
	if err != nil {
		return CleanupRun{}, err
	}
	before := beforeUsage.UsedBytes
	settings, err := s.settings(ctx)
	if err != nil {
		return CleanupRun{}, err
	}

	freed := int64(0)
	deletedBlobs := int64(0)
	deletedAttachments := int64(0)
	skippedProtected := int64(0)
	partial := false
	attempted := make(map[string]bool)

	// Midnight rule: only when used > Q. Evict until used <= Q and at least C
	// bytes have been freed (if candidates allow it). E is not part of the
	// midnight target: the daily allowance expires.
	if before > settings.QuotaBytes {
		live := before
		for live > settings.QuotaBytes || freed < settings.CleanupBytes {
			c, ok, err := s.oldestCandidateLocked(ctx, attempted)
			if err != nil {
				return CleanupRun{}, err
			}
			if !ok {
				partial = true
				break
			}
			size, attachments, skipped, err := s.deleteBlobLocked(ctx, c.BlobID, cleanupReason(trigger), started)
			if err != nil {
				return CleanupRun{}, err
			}
			if skipped || size == 0 {
				attempted[c.BlobID] = true
				skippedProtected += c.Size
				continue
			}
			live -= size
			freed += size
			deletedBlobs++
			deletedAttachments += attachments
		}
		if live > settings.QuotaBytes {
			partial = true
			s.logger.Warn("cleanup could not reach quota",
				"used_bytes", live, "quota_bytes", settings.QuotaBytes)
		}
	}

	// Disk pressure is independent of Q. Delete oldest unprotected blobs until
	// the reserve is restored or candidates are exhausted.
	if settings.DiskPressureCleanup {
		usage, err := s.usageLocked(ctx, started)
		if err != nil {
			return CleanupRun{}, err
		}
		free := usage.DiskFree
		for free < usage.DiskReserve {
			c, ok, err := s.oldestCandidateLocked(ctx, attempted)
			if err != nil {
				return CleanupRun{}, err
			}
			if !ok {
				partial = true
				break
			}
			size, attachments, skipped, err := s.deleteBlobLocked(ctx, c.BlobID, "disk_pressure", started)
			if err != nil {
				return CleanupRun{}, err
			}
			if skipped || size == 0 {
				attempted[c.BlobID] = true
				skippedProtected += c.Size
				continue
			}
			free += size
			freed += size
			deletedBlobs++
			deletedAttachments += attachments
		}
	}

	unlinked, err := s.cleanupUnlinkedAttachmentsLocked(ctx, started)
	if err != nil {
		return CleanupRun{}, err
	}
	orphans, err := s.cleanupOrphansLocked(ctx, started)
	if err != nil {
		return CleanupRun{}, err
	}
	if err := s.reconcileCountersLocked(ctx); err != nil {
		return CleanupRun{}, err
	}

	afterUsage, err := s.usageLocked(ctx, started)
	if err != nil {
		return CleanupRun{}, err
	}
	status := "completed"
	if partial {
		status = "partial"
	}
	return s.recordCleanupRun(ctx, cleanupRecord{
		Trigger: trigger, StartedAt: started, Before: before,
		After: afterUsage.UsedBytes, Freed: freed,
		DeletedBlobs: deletedBlobs, DeletedAttachments: deletedAttachments,
		SkippedProtected: skippedProtected, Status: status,
		Details: map[string]any{
			"reason":               reason,
			"unlinked_attachments": unlinked,
			"orphans":              orphans,
			"quota_bytes":          settings.QuotaBytes,
			"cleanup_bytes":        settings.CleanupBytes,
			"partial":              partial,
		},
	})
}

func cleanupReason(trigger string) string {
	switch trigger {
	case "manual":
		return "manual"
	case "scheduled":
		return "cleanup"
	default:
		return "quota_exceeded"
	}
}

// CleanupExpiredUploads releases open sessions past their TTL and unlinked
// attachments whose 24h reservation expired.
func (s *Service) CleanupExpiredUploads(ctx context.Context) (int, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.cleanupExpiredUploadsLocked(ctx, s.Now())
}

func (s *Service) cleanupExpiredUploadsLocked(ctx context.Context, now time.Time) (int, error) {
	cutoff := formatTime(now)
	rows, err := s.db.QueryContext(ctx, `
		SELECT `+uploadColumns+` FROM upload_sessions
		WHERE status = 'open' AND expires_at <= ?`, cutoff)
	if err != nil {
		return 0, fmt.Errorf("list expired uploads: %w", err)
	}
	open := make([]UploadSession, 0, 4)
	for rows.Next() {
		up, err := scanUpload(rows)
		if err != nil {
			rows.Close()
			return 0, fmt.Errorf("scan expired upload: %w", err)
		}
		open = append(open, up)
	}
	if err := rows.Close(); err != nil {
		return 0, fmt.Errorf("close expired uploads: %w", err)
	}
	if err := rows.Err(); err != nil {
		return 0, fmt.Errorf("iterate expired uploads: %w", err)
	}
	released := 0
	for _, up := range open {
		if err := s.expireOpenLocked(ctx, up, now); err != nil {
			return released, err
		}
		released++
	}

	// Completed but unlinked uploads keep a reservation for at most TTL. When
	// it expires, remove the attachment unless a saved ref was added.
	rows, err = s.db.QueryContext(ctx, `
		SELECT `+uploadColumns+` FROM upload_sessions
		WHERE status = 'complete' AND reserved_bytes > 0 AND expires_at <= ?`, cutoff)
	if err != nil {
		return released, fmt.Errorf("list expired completed uploads: %w", err)
	}
	completed := make([]UploadSession, 0, 4)
	for rows.Next() {
		up, err := scanUpload(rows)
		if err != nil {
			rows.Close()
			return released, fmt.Errorf("scan expired completed upload: %w", err)
		}
		completed = append(completed, up)
	}
	if err := rows.Close(); err != nil {
		return released, fmt.Errorf("close expired completed uploads: %w", err)
	}
	if err := rows.Err(); err != nil {
		return released, fmt.Errorf("iterate expired completed uploads: %w", err)
	}
	for _, up := range completed {
		if err := s.expireCompletedUploadLocked(ctx, up, now); err != nil {
			return released, err
		}
		released++
	}
	return released, nil
}

func (s *Service) expireCompletedUploadLocked(ctx context.Context, up UploadSession, now time.Time) error {
	ts := formatTime(now)
	if up.AttachmentID != nil {
		var (
			blobID    string
			linkedAt  sql.NullString
			deletedAt sql.NullString
		)
		err := s.db.QueryRowContext(ctx, `
			SELECT blob_id, linked_at, deleted_at FROM attachments WHERE id = ?`,
			*up.AttachmentID).Scan(&blobID, &linkedAt, &deletedAt)
		if err != nil && !errors.Is(err, sql.ErrNoRows) {
			return fmt.Errorf("load expired attachment: %w", err)
		}
		if err == nil && !linkedAt.Valid && !deletedAt.Valid {
			var refs, protected int64
			if err := s.db.QueryRowContext(ctx, `
				SELECT ref_count, protected_ref_count FROM blobs WHERE id = ?`,
				blobID).Scan(&refs, &protected); err != nil {
				return fmt.Errorf("load expired attachment blob: %w", err)
			}
			if refs == 0 && protected == 0 {
				if _, _, _, err := s.deleteBlobLocked(ctx, blobID, "unlinked", now); err != nil {
					return err
				}
				if _, err := s.db.ExecContext(ctx, `
					UPDATE attachments SET deleted_at = COALESCE(deleted_at, ?),
						deleted_reason = CASE WHEN deleted_at IS NULL THEN 'unlinked' ELSE deleted_reason END
					WHERE id = ?`, ts, *up.AttachmentID); err != nil {
					return fmt.Errorf("mark unlinked attachment deleted: %w", err)
				}
			}
		}
	}
	if _, err := s.db.ExecContext(ctx, `
		UPDATE upload_sessions SET status = 'expired', reserved_bytes = 0
		WHERE id = ?`, up.ID); err != nil {
		return fmt.Errorf("expire completed upload: %w", err)
	}
	return nil
}

func (s *Service) cleanupUnlinkedAttachmentsLocked(ctx context.Context, now time.Time) (int, error) {
	cutoff := formatTime(now.Add(-s.uploadTTL))
	rows, err := s.db.QueryContext(ctx, `
		SELECT a.id, COALESCE(a.blob_id, ''), a.created_at
		FROM attachments a
		WHERE a.linked_at IS NULL AND a.deleted_at IS NULL AND a.created_at <= ?`,
		cutoff)
	if err != nil {
		return 0, fmt.Errorf("list unlinked attachments: %w", err)
	}
	type unlinked struct {
		id        string
		blobID    string
		createdAt string
	}
	items := make([]unlinked, 0, 4)
	for rows.Next() {
		var item unlinked
		if err := rows.Scan(&item.id, &item.blobID, &item.createdAt); err != nil {
			rows.Close()
			return 0, fmt.Errorf("scan unlinked attachment: %w", err)
		}
		items = append(items, item)
	}
	if err := rows.Close(); err != nil {
		return 0, fmt.Errorf("close unlinked attachments: %w", err)
	}
	if err := rows.Err(); err != nil {
		return 0, fmt.Errorf("iterate unlinked attachments: %w", err)
	}
	deleted := 0
	for _, item := range items {
		if item.blobID != "" {
			var refs int64
			if err := s.db.QueryRowContext(ctx,
				`SELECT ref_count FROM blobs WHERE id = ?`, item.blobID).Scan(&refs); err != nil {
				if errors.Is(err, sql.ErrNoRows) {
					continue
				}
				return deleted, fmt.Errorf("load unlinked blob: %w", err)
			}
			if refs > 0 {
				// A saved ref keeps an unlinked file alive until normal cleanup.
				continue
			}
			if _, _, _, err := s.deleteBlobLocked(ctx, item.blobID, "unlinked", now); err != nil {
				return deleted, err
			}
		}
		if _, err := s.db.ExecContext(ctx, `
			UPDATE attachments SET deleted_at = ?, deleted_reason = 'unlinked'
			WHERE id = ? AND deleted_at IS NULL`, formatTime(now), item.id); err != nil {
			return deleted, fmt.Errorf("delete unlinked attachment: %w", err)
		}
		if _, err := s.db.ExecContext(ctx, `
			UPDATE upload_sessions SET status = 'expired', reserved_bytes = 0
			WHERE attachment_id = ?`, item.id); err != nil {
			return deleted, fmt.Errorf("expire unlinked upload: %w", err)
		}
		deleted++
	}
	return deleted, nil
}

func (s *Service) cleanupOrphansLocked(ctx context.Context, now time.Time) (int, error) {
	cutoff := formatTime(now.Add(-s.uploadTTL))
	rows, err := s.db.QueryContext(ctx, `
		SELECT b.id FROM blobs b
		WHERE b.deleted_at IS NULL AND b.ref_count = 0 AND b.created_at <= ?
		  AND NOT EXISTS (
		      SELECT 1 FROM upload_sessions us
		      JOIN attachments a ON a.id = us.attachment_id
		      WHERE a.blob_id = b.id AND us.reserved_bytes > 0
		        AND us.status IN ('open', 'complete')
		  )`, cutoff)
	if err != nil {
		return 0, fmt.Errorf("list orphan blobs: %w", err)
	}
	ids := make([]string, 0, 4)
	for rows.Next() {
		var blobID string
		if err := rows.Scan(&blobID); err != nil {
			rows.Close()
			return 0, fmt.Errorf("scan orphan blob: %w", err)
		}
		ids = append(ids, blobID)
	}
	if err := rows.Close(); err != nil {
		return 0, fmt.Errorf("close orphan blobs: %w", err)
	}
	if err := rows.Err(); err != nil {
		return 0, fmt.Errorf("iterate orphan blobs: %w", err)
	}
	deleted := 0
	for _, blobID := range ids {
		_, _, skipped, err := s.deleteBlobLocked(ctx, blobID, "unlinked", now)
		if err != nil {
			return deleted, err
		}
		if skipped {
			continue
		}
		deleted++
	}
	return deleted, nil
}

func (s *Service) reconcileCountersLocked(ctx context.Context) error {
	rows, err := s.db.QueryContext(ctx, `
		SELECT id, ref_count, protected_ref_count FROM blobs`)
	if err != nil {
		return fmt.Errorf("list blob counters: %w", err)
	}
	type counter struct {
		id        string
		refs      int64
		protected int64
	}
	items := make([]counter, 0, 8)
	for rows.Next() {
		var c counter
		if err := rows.Scan(&c.id, &c.refs, &c.protected); err != nil {
			rows.Close()
			return fmt.Errorf("scan blob counters: %w", err)
		}
		items = append(items, c)
	}
	if err := rows.Close(); err != nil {
		return fmt.Errorf("close blob counters: %w", err)
	}
	if err := rows.Err(); err != nil {
		return fmt.Errorf("iterate blob counters: %w", err)
	}
	for _, c := range items {
		var refs, protected int64
		if err := s.db.QueryRowContext(ctx, `
			SELECT COUNT(*), COALESCE(SUM(CASE WHEN ar.ref_type IN ('task','task_source') THEN 1 ELSE 0 END), 0)
			FROM attachment_refs ar
			JOIN attachments a ON a.id = ar.attachment_id
			WHERE a.blob_id = ? AND ar.revoked_at IS NULL`, c.id,
		).Scan(&refs, &protected); err != nil {
			return fmt.Errorf("recount blob refs: %w", err)
		}
		if refs != c.refs || protected != c.protected {
			if _, err := s.db.ExecContext(ctx, `
				UPDATE blobs SET ref_count = ?, protected_ref_count = ? WHERE id = ?`,
				refs, protected, c.id); err != nil {
				return fmt.Errorf("reconcile blob counters: %w", err)
			}
		}
	}
	return nil
}

type cleanupRecord struct {
	Trigger            string
	StartedAt          time.Time
	Before             int64
	After              int64
	Freed              int64
	DeletedBlobs       int64
	DeletedAttachments int64
	SkippedProtected   int64
	Status             string
	Error              string
	Details            map[string]any
}

func (s *Service) recordCleanupRun(ctx context.Context, rec cleanupRecord) (CleanupRun, error) {
	now := s.Now()
	finished := formatTime(now)
	started := formatTime(rec.StartedAt)
	details := rec.Details
	if details == nil {
		details = map[string]any{}
	}
	details["deleted_blobs"] = rec.DeletedBlobs
	details["deleted_attachments"] = rec.DeletedAttachments
	details["skipped_protected_bytes"] = rec.SkippedProtected
	raw, err := json.Marshal(details)
	if err != nil {
		return CleanupRun{}, fmt.Errorf("marshal cleanup details: %w", err)
	}
	runID := newAttachmentID()
	if _, err := s.db.ExecContext(ctx, `
		INSERT INTO cleanup_runs
			(id, trigger, started_at, finished_at, usage_before, usage_after,
			 freed_bytes, deleted_count, status, error, details_json)
		VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
		runID, rec.Trigger, started, finished, rec.Before, rec.After,
		rec.Freed, rec.DeletedBlobs, rec.Status, rec.Error, string(raw),
	); err != nil {
		return CleanupRun{}, fmt.Errorf("insert cleanup run: %w", err)
	}
	after := rec.After
	finishedPtr := finished
	var errorPtr *string
	if rec.Error != "" {
		errorPtr = &rec.Error
	}
	return CleanupRun{
		ID: runID, Trigger: rec.Trigger, Status: rec.Status,
		StartedAt: started, FinishedAt: &finishedPtr,
		UsageBeforeBytes: rec.Before, UsageAfterBytes: &after,
		FreedBytes: rec.Freed, DeletedBlobs: rec.DeletedBlobs,
		DeletedAttachments:    rec.DeletedAttachments,
		SkippedProtectedBytes: rec.SkippedProtected,
		Error:                 errorPtr, Details: details,
	}, nil
}

// LastCleanupAt returns the finish time of the latest completed run.
func (s *Service) LastCleanupAt(ctx context.Context) (*string, error) {
	var raw sql.NullString
	err := s.db.QueryRowContext(ctx, `
		SELECT finished_at FROM cleanup_runs
		WHERE status IN ('completed', 'partial')
		ORDER BY started_at DESC LIMIT 1`).Scan(&raw)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	if err != nil {
		return nil, fmt.Errorf("last cleanup: %w", err)
	}
	return nullStringPtr(raw), nil
}

// NextMidnight computes the next 00:00 in the configured server location.
func NextMidnight(now time.Time, loc *time.Location) time.Time {
	if loc == nil {
		loc = time.Local
	}
	local := now.In(loc)
	next := time.Date(local.Year(), local.Month(), local.Day()+1, 0, 0, 0, 0, loc)
	return next
}

// NextCleanupAt returns the next scheduled cleanup timestamp.
func (s *Service) NextCleanupAt() string {
	return formatTime(NextMidnight(s.Now(), s.location))
}

// StartBackground starts the 15-minute expired-upload scan, startup catch-up
// and midnight scheduler. It stops when ctx is cancelled.
func (s *Service) StartBackground(ctx context.Context) {
	if !s.started.CompareAndSwap(false, true) {
		return
	}
	s.bgWG.Add(1)
	go func() {
		defer s.bgWG.Done()
		s.backgroundLoop(ctx)
	}()
}

// WaitBackground waits for the scheduler goroutine to stop after ctx is
// cancelled. It returns ctx.Err() on timeout.
func (s *Service) WaitBackground(ctx context.Context) error {
	done := make(chan struct{})
	go func() {
		s.bgWG.Wait()
		close(done)
	}()
	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-done:
		return nil
	}
}

func (s *Service) backgroundLoop(ctx context.Context) {
	if s.catchUpNeeded(ctx) {
		if _, err := s.RunScheduledCleanup(ctx); err != nil && !errors.Is(err, ErrCleanupInProgress) {
			s.logger.Warn("startup cleanup failed", "error", err)
		}
	} else if _, err := s.CleanupExpiredUploads(ctx); err != nil {
		s.logger.Warn("startup upload cleanup failed", "error", err)
	}

	ticker := time.NewTicker(s.cleanupInterval)
	defer ticker.Stop()
	for {
		wait := time.Until(NextMidnight(s.Now(), s.location))
		if wait <= 0 {
			wait = time.Second
		}
		timer := time.NewTimer(wait)
		select {
		case <-ctx.Done():
			if !timer.Stop() {
				select {
				case <-timer.C:
				default:
				}
			}
			return
		case <-ticker.C:
			if !timer.Stop() {
				select {
				case <-timer.C:
				default:
				}
			}
			if s.catchUpNeeded(ctx) {
				if _, err := s.RunScheduledCleanup(ctx); err != nil && !errors.Is(err, ErrCleanupInProgress) {
					s.logger.Warn("missed midnight cleanup failed", "error", err)
				}
			} else if _, err := s.CleanupExpiredUploads(ctx); err != nil {
				s.logger.Warn("expired upload cleanup failed", "error", err)
			}
		case <-timer.C:
			if _, err := s.RunScheduledCleanup(ctx); err != nil && !errors.Is(err, ErrCleanupInProgress) {
				s.logger.Warn("scheduled cleanup failed", "error", err)
			}
		}
	}
}

func (s *Service) catchUpNeeded(ctx context.Context) bool {
	var raw sql.NullString
	err := s.db.QueryRowContext(ctx, `
		SELECT started_at FROM cleanup_runs
		WHERE trigger = 'scheduled' AND status IN ('completed', 'partial')
		ORDER BY started_at DESC LIMIT 1`).Scan(&raw)
	if errors.Is(err, sql.ErrNoRows) {
		return true
	}
	if err != nil {
		s.logger.Warn("read last scheduled cleanup", "error", err)
		return true
	}
	last, err := parseTime(raw.String)
	if err != nil {
		return true
	}
	now := s.Now()
	lastLocal := last.In(s.location)
	nowLocal := now.In(s.location)
	return lastLocal.Year() != nowLocal.Year() ||
		lastLocal.YearDay() != nowLocal.YearDay()
}

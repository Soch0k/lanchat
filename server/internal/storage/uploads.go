package storage

import (
	"context"
	"crypto/sha256"
	"database/sql"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"time"
	"unicode/utf8"
)

// FileTooLargeError tells the client the effective maximum file size.
type FileTooLargeError struct {
	Size int64
	Max  int64
}

func (e *FileTooLargeError) Error() string { return "storage: file too large" }

// QuotaExceededError reports quota pressure after force cleanup.
type QuotaExceededError struct {
	Used      int64
	Reserved  int64
	Size      int64
	Target    int64
	Protected int64
}

func (e *QuotaExceededError) Error() string { return "storage: quota exceeded" }

// DiskFullError reports the disk admission decision.
type DiskFullError struct {
	DiskFree int64
	Size     int64
	Reserve  int64
	Reserved int64
}

func (e *DiskFullError) Error() string { return "storage: disk full" }

// StartUploadRequest is POST /api/v1/uploads.
type StartUploadRequest struct {
	Filename string
	Size     int64
	SHA256   string
	MIME     string
}

const uploadColumns = `id, user_id, filename, size, sha256, mime, received_bytes,
	reserved_bytes, chunk_size, created_at, expires_at, status, completed_at,
	attachment_id`

func scanUpload(row interface{ Scan(...any) error }) (UploadSession, error) {
	var (
		up           UploadSession
		completedAt  sql.NullString
		attachmentID sql.NullString
	)
	if err := row.Scan(
		&up.ID, &up.UserID, &up.Filename, &up.Size, &up.SHA256, &up.MIME,
		&up.ReceivedBytes, &up.ReservedBytes, &up.ChunkSize, &up.CreatedAt,
		&up.ExpiresAt, &up.Status, &completedAt, &attachmentID,
	); err != nil {
		return UploadSession{}, err
	}
	up.CompletedAt = nullStringPtr(completedAt)
	up.AttachmentID = nullStringPtr(attachmentID)
	up.UploadID = up.ID
	return up, nil
}

func nullStringPtr(value sql.NullString) *string {
	if !value.Valid {
		return nil
	}
	copied := value.String
	return &copied
}

func (s *Service) loadUploadLocked(ctx context.Context, userID, uploadID string) (UploadSession, error) {
	up, err := scanUpload(s.db.QueryRowContext(ctx, `
		SELECT `+uploadColumns+` FROM upload_sessions
		WHERE id = ? AND user_id = ?`, uploadID, userID))
	if errors.Is(err, sql.ErrNoRows) {
		return UploadSession{}, ErrNotFound
	}
	if err != nil {
		return UploadSession{}, fmt.Errorf("load upload: %w", err)
	}
	return up, nil
}

// StartUpload validates the file, applies Q+E and disk admission, and creates a
// reserved upload session.
func (s *Service) StartUpload(ctx context.Context, userID string, req StartUploadRequest) (UploadSession, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	filename, err := sanitizeFilename(req.Filename)
	if err != nil {
		return UploadSession{}, err
	}
	if req.Size <= 0 {
		return UploadSession{}, validation("size", "размер файла должен быть больше 0")
	}
	sha := strings.ToLower(strings.TrimSpace(req.SHA256))
	decoded, err := hex.DecodeString(sha)
	if err != nil || len(decoded) != sha256.Size {
		return UploadSession{}, validation("sha256", "sha256 должен быть 64 hex-символа")
	}
	mime, err := sanitizeMIME(req.MIME)
	if err != nil {
		return UploadSession{}, err
	}

	settings, err := s.settings(ctx)
	if err != nil {
		return UploadSession{}, err
	}
	maxFile := s.maxFileBytes
	if settings.QuotaBytes < maxFile {
		maxFile = settings.QuotaBytes
	}
	if req.Size > maxFile {
		return UploadSession{}, &FileTooLargeError{Size: req.Size, Max: maxFile}
	}

	now := s.Now()
	// Reclaim expired sessions before admission so stale reservations cannot
	// block a legitimate upload between 15-minute background sweeps.
	if _, err := s.cleanupExpiredUploadsLocked(ctx, now); err != nil {
		s.logger.Warn("expire uploads before admission", "error", err)
	}
	usage, err := s.usageLocked(ctx, now)
	if err != nil {
		return UploadSession{}, err
	}
	target := settings.QuotaBytes + settings.DailyExtraQuotaBytes

	// A single account must not be able to reserve the whole shared quota by
	// opening many uploads and sending no bytes. Three open uploads and at most
	// half of the daily target in reservations are enough for normal use.
	var openCount, userReserved int64
	if err := s.db.QueryRowContext(ctx, `
		SELECT COUNT(*), COALESCE(SUM(reserved_bytes), 0)
		FROM upload_sessions
		WHERE user_id = ? AND status IN ('open', 'complete') AND reserved_bytes > 0`,
		userID).Scan(&openCount, &userReserved); err != nil {
		return UploadSession{}, fmt.Errorf("count user uploads: %w", err)
	}
	if openCount >= MaxOpenUploadsPerUser ||
		(userReserved > 0 && userReserved+req.Size > target/2) {
		return UploadSession{}, ErrUploadLimit
	}

	decision := QuotaDecision{
		QuotaBytes:           settings.QuotaBytes,
		DailyExtraQuotaBytes: settings.DailyExtraQuotaBytes,
		QuotaEffectiveToday:  target,
		CleanupBytes:         settings.CleanupBytes,
		UsedBytes:            usage.UsedBytes,
		ReservedBytes:        usage.ReservedBytes,
	}

	if usage.ProtectedBytes > settings.QuotaBytes {
		// Protected files alone exceed Q: uploads must stop until an admin
		// closes a task or removes protection.
		return UploadSession{}, &QuotaExceededError{
			Used: usage.UsedBytes, Reserved: usage.ReservedBytes,
			Size: req.Size, Target: target, Protected: usage.ProtectedBytes,
		}
	}

	if usage.UsedBytes+usage.ReservedBytes+req.Size > target {
		freed, err := s.evictForQuotaLocked(ctx, settings, req.Size, now)
		if err != nil {
			return UploadSession{}, err
		}
		decision.ForceCleanupPerformed = freed > 0
		decision.FreedBytes = freed
		usage, err = s.usageLocked(ctx, now)
		if err != nil {
			return UploadSession{}, err
		}
		decision.UsedBytes = usage.UsedBytes
		decision.ReservedBytes = usage.ReservedBytes
		if usage.UsedBytes+usage.ReservedBytes+req.Size > target {
			return UploadSession{}, &QuotaExceededError{
				Used: usage.UsedBytes, Reserved: usage.ReservedBytes,
				Size: req.Size, Target: target, Protected: usage.ProtectedBytes,
			}
		}
	}

	free, total, err := s.diskStats(s.dataDir)
	if err != nil {
		return UploadSession{}, fmt.Errorf("disk stats: %w", err)
	}
	reserve := s.diskReserve(total)
	if free-req.Size-reserve-usage.ReservedBytes < 0 {
		return UploadSession{}, &DiskFullError{
			DiskFree: free, Size: req.Size, Reserve: reserve,
			Reserved: usage.ReservedBytes,
		}
	}

	uploadID := newAttachmentID()
	tempPath := s.tempPath(uploadID)
	if err := os.MkdirAll(filepath.Dir(tempPath), 0o700); err != nil {
		return UploadSession{}, fmt.Errorf("create upload temp dir: %w", err)
	}
	file, err := os.OpenFile(tempPath, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o600)
	if err != nil {
		return UploadSession{}, fmt.Errorf("create upload temp: %w", err)
	}
	if err := file.Close(); err != nil {
		_ = os.Remove(tempPath)
		return UploadSession{}, fmt.Errorf("close upload temp: %w", err)
	}

	ts := formatTime(now)
	expires := formatTime(now.Add(s.uploadTTL))
	if _, err := s.db.ExecContext(ctx, `
		INSERT INTO upload_sessions
			(id, user_id, filename, size, sha256, mime, temp_path,
			 received_bytes, reserved_bytes, chunk_size, created_at, expires_at, status)
		VALUES (?, ?, ?, ?, ?, ?, ?, 0, ?, ?, ?, ?, 'open')`,
		uploadID, userID, filename, req.Size, sha, mime, tempPath,
		req.Size, s.chunkSize, ts, expires,
	); err != nil {
		_ = os.Remove(tempPath)
		return UploadSession{}, fmt.Errorf("insert upload session: %w", err)
	}

	up, err := s.loadUploadLocked(ctx, userID, uploadID)
	if err != nil {
		return UploadSession{}, err
	}
	up.Quota = &decision
	return up, nil
}

// GetUpload returns upload progress. Expired open sessions are released and
// reported as ErrUploadExpired (HTTP 410).
func (s *Service) GetUpload(ctx context.Context, userID, uploadID string) (UploadSession, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	up, err := s.loadUploadLocked(ctx, userID, uploadID)
	if err != nil {
		return UploadSession{}, err
	}
	expires, _ := parseTime(up.ExpiresAt)
	if up.Status == "open" && s.Now().After(expires) {
		_ = s.expireOpenLocked(ctx, up, s.Now())
		return UploadSession{}, ErrUploadExpired
	}
	if up.Status == "expired" {
		return UploadSession{}, ErrUploadExpired
	}
	return up, nil
}

// WriteChunk appends one Content-Range chunk. Repeating an already received
// chunk is idempotent and returns the current received size.
func (s *Service) WriteChunk(
	ctx context.Context,
	userID, uploadID string,
	start, end, total int64,
	body io.Reader,
) (int64, error) {
	if start < 0 || end < start || total <= 0 {
		return 0, validation("content_range", "некорректный Content-Range")
	}
	chunkLen := end - start + 1

	// Per-upload lock: one slow HTTP body must not block every other upload
	// behind the global storage mutex.
	unlockUpload := s.lockUpload(uploadID)
	defer unlockUpload()

	s.mu.Lock()
	up, err := s.loadUploadLocked(ctx, userID, uploadID)
	if err != nil {
		s.mu.Unlock()
		return 0, err
	}
	expires, _ := parseTime(up.ExpiresAt)
	now := s.Now()
	if up.Status == "open" && now.After(expires) {
		_ = s.expireOpenLocked(ctx, up, now)
		s.mu.Unlock()
		return 0, ErrUploadExpired
	}
	switch up.Status {
	case "open":
	case "expired":
		s.mu.Unlock()
		return 0, ErrUploadExpired
	default:
		s.mu.Unlock()
		return 0, ErrConflict
	}
	if total != up.Size {
		s.mu.Unlock()
		return 0, validation("content_range", "total не совпадает с declared_size")
	}
	if chunkLen > up.Size || start+chunkLen > up.Size {
		s.mu.Unlock()
		return 0, ErrChunkTooLarge
	}
	if start != up.ReceivedBytes {
		// A completely repeated range is idempotent. Partial overlap or a gap
		// is not: clients must resume from X-Upload-Received.
		if start+chunkLen <= up.ReceivedBytes {
			received := up.ReceivedBytes
			s.mu.Unlock()
			return received, nil
		}
		expected := up.ReceivedBytes
		s.mu.Unlock()
		return 0, &OffsetMismatchError{Expected: expected, Received: start}
	}
	expected := up.ReceivedBytes
	path := s.tempPath(up.ID)
	s.mu.Unlock()

	file, err := os.OpenFile(path, os.O_CREATE|os.O_WRONLY, 0o600)
	if err != nil {
		return 0, fmt.Errorf("open upload temp: %w", err)
	}
	if _, err := file.Seek(start, io.SeekStart); err != nil {
		_ = file.Close()
		return 0, fmt.Errorf("seek upload temp: %w", err)
	}
	limited := io.LimitReader(body, chunkLen+1)
	written, err := io.Copy(file, limited)
	if err != nil {
		_ = file.Truncate(expected)
		_ = file.Close()
		return 0, fmt.Errorf("write upload chunk: %w", err)
	}
	if written > chunkLen {
		_ = file.Truncate(expected)
		_ = file.Close()
		return 0, ErrChunkTooLarge
	}
	if written != chunkLen {
		_ = file.Truncate(expected)
		_ = file.Close()
		return 0, validation("content_range", "длина тела не совпадает с Content-Range")
	}
	if err := file.Sync(); err != nil {
		_ = file.Close()
		return 0, fmt.Errorf("sync upload temp: %w", err)
	}
	if err := file.Close(); err != nil {
		return 0, fmt.Errorf("close upload temp: %w", err)
	}

	s.mu.Lock()
	defer s.mu.Unlock()
	received := start + chunkLen
	result, err := s.db.ExecContext(ctx, `
		UPDATE upload_sessions SET received_bytes = ?
		WHERE id = ? AND status = 'open' AND received_bytes = ?`,
		received, up.ID, expected)
	if err != nil {
		_ = os.Truncate(path, expected)
		return 0, fmt.Errorf("update upload progress: %w", err)
	}
	affected, _ := result.RowsAffected()
	if affected == 0 {
		_ = os.Truncate(path, expected)
		return 0, ErrConflict
	}
	return received, nil
}

// CancelUpload releases the reservation and removes the temp file. Cancelling
// an already cancelled/expired session is idempotent.
func (s *Service) CancelUpload(ctx context.Context, userID, uploadID string) error {
	unlockUpload := s.lockUpload(uploadID)
	defer unlockUpload()

	s.mu.Lock()
	defer s.mu.Unlock()

	up, err := s.loadUploadLocked(ctx, userID, uploadID)
	if err != nil {
		return err
	}
	switch up.Status {
	case "cancelled", "expired":
		return nil
	case "complete":
		if up.AttachmentID != nil {
			var linkedAt sql.NullString
			err := s.db.QueryRowContext(ctx,
				`SELECT linked_at FROM attachments WHERE id = ?`, *up.AttachmentID).Scan(&linkedAt)
			if err != nil && !errors.Is(err, sql.ErrNoRows) {
				return fmt.Errorf("load completed attachment: %w", err)
			}
			if err == nil && linkedAt.Valid {
				return ErrConflict
			}
			var blobID sql.NullString
			if err := s.db.QueryRowContext(ctx,
				`SELECT blob_id FROM attachments WHERE id = ?`, *up.AttachmentID).Scan(&blobID); err != nil && !errors.Is(err, sql.ErrNoRows) {
				return fmt.Errorf("load completed attachment blob: %w", err)
			}
			if blobID.Valid && blobID.String != "" {
				var refs, protected int64
				if err := s.db.QueryRowContext(ctx,
					`SELECT ref_count, protected_ref_count FROM blobs WHERE id = ?`,
					blobID.String).Scan(&refs, &protected); err != nil && !errors.Is(err, sql.ErrNoRows) {
					return fmt.Errorf("load completed attachment counters: %w", err)
				}
				if refs > 0 || protected > 0 {
					return ErrConflict
				}
				if _, _, _, err := s.deleteBlobLocked(ctx, blobID.String, "manual", s.Now()); err != nil {
					return err
				}
			}
		}
		ts := s.nowString()
		if _, err := s.db.ExecContext(ctx, `
			UPDATE upload_sessions
			SET status = 'cancelled', reserved_bytes = 0, completed_at = ?
			WHERE id = ?`, ts, up.ID); err != nil {
			return fmt.Errorf("cancel completed upload: %w", err)
		}
		s.removeTemp(up.ID)
		return nil
	}
	ts := s.nowString()
	if _, err := s.db.ExecContext(ctx, `
		UPDATE upload_sessions
		SET status = 'cancelled', reserved_bytes = 0, completed_at = ?
		WHERE id = ?`, ts, up.ID); err != nil {
		return fmt.Errorf("cancel upload: %w", err)
	}
	s.removeTemp(up.ID)
	return nil
}

// CompleteUpload verifies size and SHA-256, moves the temp file into the blob
// tree and creates an unlinked attachment. The reservation is retained until
// the attachment is linked to a message.
func (s *Service) CompleteUpload(ctx context.Context, userID, uploadID, clientSHA string) (UploadSession, Attachment, error) {
	unlockUpload := s.lockUpload(uploadID)
	defer unlockUpload()

	s.mu.Lock()
	defer s.mu.Unlock()

	up, err := s.loadUploadLocked(ctx, userID, uploadID)
	if err != nil {
		return UploadSession{}, Attachment{}, err
	}
	if up.Status == "complete" && up.AttachmentID != nil {
		attachment, err := s.loadAttachmentLocked(ctx, *up.AttachmentID)
		if err != nil {
			return UploadSession{}, Attachment{}, err
		}
		return up, attachment, nil
	}
	now := s.Now()
	expires, _ := parseTime(up.ExpiresAt)
	if up.Status == "open" && now.After(expires) {
		_ = s.expireOpenLocked(ctx, up, now)
		return UploadSession{}, Attachment{}, ErrUploadExpired
	}
	if up.Status != "open" {
		if up.Status == "expired" {
			return UploadSession{}, Attachment{}, ErrUploadExpired
		}
		return UploadSession{}, Attachment{}, ErrConflict
	}
	if clientSHA != "" && !strings.EqualFold(strings.TrimSpace(clientSHA), up.SHA256) {
		_ = s.expireOpenLocked(ctx, up, now)
		return UploadSession{}, Attachment{}, validation("sha256", "sha256 не совпадает с заявленным")
	}
	if up.ReceivedBytes != up.Size {
		return UploadSession{}, Attachment{}, &UploadIncompleteError{
			Received: up.ReceivedBytes, Declared: up.Size,
		}
	}

	tempPath := s.tempPath(up.ID)
	info, err := os.Stat(tempPath)
	if err != nil || info.Size() != up.Size {
		return UploadSession{}, Attachment{}, &UploadIncompleteError{
			Received: up.ReceivedBytes, Declared: up.Size,
		}
	}
	sum, err := hashFile(tempPath)
	if err != nil {
		return UploadSession{}, Attachment{}, err
	}
	if !strings.EqualFold(sum, up.SHA256) {
		_ = s.expireOpenLocked(ctx, up, now)
		return UploadSession{}, Attachment{}, ErrHashMismatch
	}

	blobID := newAttachmentID()
	attachmentID := newAttachmentID()
	blobPath := s.BlobPath(blobID)
	if err := os.MkdirAll(filepath.Dir(blobPath), 0o700); err != nil {
		return UploadSession{}, Attachment{}, fmt.Errorf("create blob dir: %w", err)
	}
	if err := os.Rename(tempPath, blobPath); err != nil {
		return UploadSession{}, Attachment{}, fmt.Errorf("move upload to blob: %w", err)
	}
	syncDir(filepath.Dir(blobPath))

	ts := formatTime(now)
	retainedUntil := formatTime(now.Add(s.uploadTTL))
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		s.removeBlobFile(blobID)
		return UploadSession{}, Attachment{}, fmt.Errorf("begin complete upload: %w", err)
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO blobs
			(id, sha256, size, path, ref_count, protected_ref_count, created_at)
		VALUES (?, ?, ?, ?, 0, 0, ?)`,
		blobID, up.SHA256, up.Size, blobPath, ts,
	); err != nil {
		s.removeBlobFile(blobID)
		return UploadSession{}, Attachment{}, fmt.Errorf("insert blob: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO attachments
			(id, message_id, blob_id, filename, mime, size, uploaded_by,
			 linked_at, created_at)
		VALUES (?, NULL, ?, ?, ?, ?, ?, NULL, ?)`,
		attachmentID, blobID, up.Filename, up.MIME, up.Size, userID, ts,
	); err != nil {
		s.removeBlobFile(blobID)
		return UploadSession{}, Attachment{}, fmt.Errorf("insert attachment: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE upload_sessions
		SET status = 'complete', completed_at = ?, expires_at = ?,
		    attachment_id = ?, reserved_bytes = size
		WHERE id = ?`, ts, retainedUntil, attachmentID, up.ID,
	); err != nil {
		s.removeBlobFile(blobID)
		return UploadSession{}, Attachment{}, fmt.Errorf("complete upload session: %w", err)
	}
	if err := tx.Commit(); err != nil {
		s.removeBlobFile(blobID)
		return UploadSession{}, Attachment{}, fmt.Errorf("commit complete upload: %w", err)
	}

	attachment, err := s.loadAttachmentLocked(ctx, attachmentID)
	if err != nil {
		return UploadSession{}, Attachment{}, err
	}
	up, err = s.loadUploadLocked(ctx, userID, uploadID)
	if err != nil {
		return UploadSession{}, Attachment{}, err
	}
	return up, attachment, nil
}

func (s *Service) expireOpenLocked(ctx context.Context, up UploadSession, now time.Time) error {
	ts := formatTime(now)
	if _, err := s.db.ExecContext(ctx, `
		UPDATE upload_sessions
		SET status = 'expired', reserved_bytes = 0, completed_at = ?
		WHERE id = ? AND status = 'open'`, ts, up.ID); err != nil {
		return fmt.Errorf("expire upload: %w", err)
	}
	s.removeTemp(up.ID)
	return nil
}

func hashFile(path string) (string, error) {
	file, err := os.Open(path)
	if err != nil {
		return "", fmt.Errorf("open upload for hash: %w", err)
	}
	defer file.Close()
	hasher := sha256.New()
	if _, err := io.Copy(hasher, file); err != nil {
		return "", fmt.Errorf("hash upload: %w", err)
	}
	return hex.EncodeToString(hasher.Sum(nil)), nil
}

func syncDir(path string) {
	dir, err := os.Open(path)
	if err != nil {
		return
	}
	defer dir.Close()
	_ = dir.Sync()
}

func sanitizeFilename(value string) (string, error) {
	value = strings.TrimSpace(value)
	if value == "" {
		return "", validation("filename", "имя файла обязательно")
	}
	if !utf8.ValidString(value) {
		return "", validation("filename", "имя файла должно быть корректным UTF-8")
	}
	if strings.ContainsAny(value, "\r\n\x00/\\") {
		return "", validation("filename", "имя файла содержит недопустимые символы")
	}
	if value == "." || value == ".." {
		return "", validation("filename", "недопустимое имя файла")
	}
	if utf8.RuneCountInString(value) > 255 {
		return "", validation("filename", "имя файла не должно превышать 255 символов")
	}
	return value, nil
}

func sanitizeMIME(value string) (string, error) {
	value = strings.TrimSpace(value)
	if utf8.RuneCountInString(value) > 255 {
		return "", validation("mime", "mime не должен превышать 255 символов")
	}
	for _, r := range value {
		if r < 0x20 || r == 0x7f {
			return "", validation("mime", "mime содержит недопустимые символы")
		}
	}
	return value, nil
}

func (s *Service) diskReserve(total int64) int64 {
	if s.diskReserveBytes > 0 {
		return s.diskReserveBytes
	}
	reserve := total / 10
	if reserve < DefaultDiskReserve {
		reserve = DefaultDiskReserve
	}
	return reserve
}

// DiskReserve exposes the effective reserve for the admin usage response.
func (s *Service) DiskReserve(total int64) int64 { return s.diskReserve(total) }

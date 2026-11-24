package storage

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"mime"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

// Queryer is implemented by *sql.DB, *sql.Tx and *sql.Conn.
type Queryer interface {
	QueryContext(ctx context.Context, query string, args ...any) (*sql.Rows, error)
}

const attachmentColumns = `a.id, a.message_id, a.filename, a.mime, a.size,
	a.uploaded_by, a.linked_at, a.created_at, a.deleted_at, a.deleted_reason,
	COALESCE(b.sha256, ''), COALESCE(b.protected_ref_count, 0), COALESCE(b.ref_count, 0),
	EXISTS(SELECT 1 FROM attachment_refs sr
	       WHERE sr.attachment_id = a.id AND sr.ref_type = 'saved'
	         AND sr.revoked_at IS NULL)`

func scanAttachment(row interface{ Scan(...any) error }) (Attachment, error) {
	var (
		a          Attachment
		messageID  sql.NullString
		uploadedBy sql.NullString
		linkedAt   sql.NullString
		deletedAt  sql.NullString
		deletedWhy sql.NullString
		protected  int
		refCount   int64
		saved      int
	)
	if err := row.Scan(
		&a.ID, &messageID, &a.Filename, &a.MIME, &a.Size, &uploadedBy,
		&linkedAt, &a.CreatedAt, &deletedAt, &deletedWhy, &a.SHA256,
		&protected, &refCount, &saved,
	); err != nil {
		return Attachment{}, err
	}
	a.MessageID = nullStringPtr(messageID)
	a.UploadedBy = uploadedBy.String
	a.LinkedAt = nullStringPtr(linkedAt)
	a.DeletedAt = nullStringPtr(deletedAt)
	a.DeletedReason = nullStringPtr(deletedWhy)
	a.Protected = protected > 0
	a.SavedReference = saved != 0
	a.Kind = attachmentKind(a.MIME, a.Filename)
	return a, nil
}

// LoadAttachments returns attachments grouped by message ID. It is exported so
// the chat package can embed file metadata in message responses without
// exposing blob identifiers.
func LoadAttachments(ctx context.Context, q Queryer, messageIDs []string) (map[string][]Attachment, error) {
	out := make(map[string][]Attachment)
	if len(messageIDs) == 0 {
		return out, nil
	}
	ids := uniqueIDs(messageIDs)
	placeholders := strings.TrimSuffix(strings.Repeat("?,", len(ids)), ",")
	args := make([]any, len(ids))
	for i, value := range ids {
		args[i] = value
	}
	rows, err := q.QueryContext(ctx, `
		SELECT `+attachmentColumns+`
		FROM attachments a
		LEFT JOIN blobs b ON b.id = a.blob_id
		WHERE a.message_id IN (`+placeholders+`)
		ORDER BY a.created_at, a.id`, args...)
	if err != nil {
		return nil, fmt.Errorf("list message attachments: %w", err)
	}
	defer rows.Close()
	for rows.Next() {
		a, err := scanAttachment(rows)
		if err != nil {
			return nil, fmt.Errorf("scan attachment: %w", err)
		}
		if a.MessageID != nil {
			out[*a.MessageID] = append(out[*a.MessageID], a)
		}
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate attachments: %w", err)
	}
	return out, nil
}

func uniqueIDs(values []string) []string {
	seen := make(map[string]bool, len(values))
	out := make([]string, 0, len(values))
	for _, value := range values {
		value = strings.TrimSpace(value)
		if value == "" || seen[value] {
			continue
		}
		seen[value] = true
		out = append(out, value)
	}
	sort.Strings(out)
	return out
}

func (s *Service) loadAttachmentLocked(ctx context.Context, attachmentID string) (Attachment, error) {
	a, err := scanAttachment(s.db.QueryRowContext(ctx, `
		SELECT `+attachmentColumns+`
		FROM attachments a
		LEFT JOIN blobs b ON b.id = a.blob_id
		WHERE a.id = ?`, attachmentID))
	if errors.Is(err, sql.ErrNoRows) {
		return Attachment{}, ErrNotFound
	}
	if err != nil {
		return Attachment{}, fmt.Errorf("load attachment: %w", err)
	}
	return a, nil
}

// LinkAttachmentsToMessage validates ownership/completeness/unlinked state,
// creates message refs, releases reservations and recomputes blob counters.
// It must be called from inside the message transaction.
func LinkAttachmentsToMessage(
	ctx context.Context,
	tx *sql.Tx,
	userID, messageID string,
	attachmentIDs []string,
	now time.Time,
) ([]Attachment, error) {
	ids := uniqueIDs(attachmentIDs)
	if len(ids) != len(attachmentIDs) {
		return nil, validation("attachment_ids", "attachment_ids содержит повторы")
	}
	if len(ids) > MaxAttachmentsPerMessage {
		return nil, validation("attachment_ids", "не более 10 вложений на сообщение")
	}
	if len(ids) == 0 {
		return []Attachment{}, nil
	}
	ts := formatTime(now)
	blobIDs := make(map[string]bool, len(ids))
	for _, attachmentID := range ids {
		var (
			blobID     string
			uploadedBy sql.NullString
			linkedAt   sql.NullString
			deletedAt  sql.NullString
			blobGone   sql.NullString
			messageFor sql.NullString
		)
		// A LEFT JOIN keeps a tombstoned blob visible so the error is a
		// deterministic validation instead of an internal join miss.
		err := tx.QueryRowContext(ctx, `
			SELECT a.blob_id, a.uploaded_by, a.linked_at, a.deleted_at,
			       b.deleted_at, a.message_id
			FROM attachments a
			LEFT JOIN blobs b ON b.id = a.blob_id
			WHERE a.id = ?`, attachmentID,
		).Scan(&blobID, &uploadedBy, &linkedAt, &deletedAt, &blobGone, &messageFor)
		if errors.Is(err, sql.ErrNoRows) {
			return nil, validation("attachment_ids", "вложение не найдено")
		}
		if err != nil {
			return nil, fmt.Errorf("load attachment for link: %w", err)
		}
		if !uploadedBy.Valid || uploadedBy.String != userID {
			return nil, validation("attachment_ids", "вложение принадлежит другому пользователю")
		}
		if deletedAt.Valid || blobGone.Valid {
			return nil, ErrGone
		}
		if linkedAt.Valid {
			if messageFor.Valid && messageFor.String == messageID {
				continue
			}
			return nil, validation("attachment_ids", "вложение уже привязано")
		}
		var sessionStatus string
		err = tx.QueryRowContext(ctx, `
			SELECT status FROM upload_sessions WHERE attachment_id = ?`,
			attachmentID).Scan(&sessionStatus)
		if err != nil && !errors.Is(err, sql.ErrNoRows) {
			return nil, fmt.Errorf("load upload session for link: %w", err)
		}
		if err == nil && sessionStatus != "complete" {
			return nil, validation("attachment_ids", "загрузка вложения не завершена")
		}

		result, err := tx.ExecContext(ctx, `
			UPDATE attachments SET message_id = ?, linked_at = ?
			WHERE id = ? AND linked_at IS NULL AND deleted_at IS NULL`,
			messageID, ts, attachmentID)
		if err != nil {
			return nil, fmt.Errorf("link attachment: %w", err)
		}
		affected, _ := result.RowsAffected()
		if affected == 0 {
			return nil, validation("attachment_ids", "вложение уже привязано")
		}
		if _, err := tx.ExecContext(ctx, `
			INSERT INTO attachment_refs
				(id, attachment_id, ref_type, ref_id, user_id, created_at)
			VALUES (?, ?, 'message', ?, ?, ?)`,
			newAttachmentID(), attachmentID, messageID, userID, ts,
		); err != nil {
			return nil, fmt.Errorf("insert attachment ref: %w", err)
		}
		if _, err := tx.ExecContext(ctx, `
			UPDATE upload_sessions SET reserved_bytes = 0
			WHERE attachment_id = ? AND status = 'complete'`,
			attachmentID); err != nil {
			return nil, fmt.Errorf("release attachment reservation: %w", err)
		}
		blobIDs[blobID] = true
	}
	for blobID := range blobIDs {
		if _, err := RecomputeBlobCounters(ctx, tx, blobID); err != nil {
			return nil, err
		}
	}
	return loadAttachmentsByMessageTx(ctx, tx, messageID)
}

func loadAttachmentsByMessageTx(ctx context.Context, tx *sql.Tx, messageID string) ([]Attachment, error) {
	rows, err := tx.QueryContext(ctx, `
		SELECT `+attachmentColumns+`
		FROM attachments a
		LEFT JOIN blobs b ON b.id = a.blob_id
		WHERE a.message_id = ?
		ORDER BY a.created_at, a.id`, messageID)
	if err != nil {
		return nil, fmt.Errorf("load message attachments: %w", err)
	}
	defer rows.Close()
	items := make([]Attachment, 0, 2)
	for rows.Next() {
		a, err := scanAttachment(rows)
		if err != nil {
			return nil, fmt.Errorf("scan message attachment: %w", err)
		}
		items = append(items, a)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate message attachments: %w", err)
	}
	return items, nil
}

// RevokeMessageAttachmentRefs removes message refs when a message is
// tombstoned. Blobs with no remaining refs become candidates for orphan
// cleanup; if a saved ref remains the file stays downloadable from «Избранное».
func RevokeMessageAttachmentRefs(ctx context.Context, tx *sql.Tx, messageID string, now time.Time) error {
	rows, err := tx.QueryContext(ctx, `
		SELECT DISTINCT blob_id FROM attachments WHERE message_id = ?`, messageID)
	if err != nil {
		return fmt.Errorf("list message attachment blobs: %w", err)
	}
	blobIDs := make([]string, 0, 2)
	for rows.Next() {
		var blobID sql.NullString
		if err := rows.Scan(&blobID); err != nil {
			rows.Close()
			return fmt.Errorf("scan message attachment blob: %w", err)
		}
		if blobID.Valid {
			blobIDs = append(blobIDs, blobID.String)
		}
	}
	if err := rows.Close(); err != nil {
		return fmt.Errorf("close message attachment blobs: %w", err)
	}
	if err := rows.Err(); err != nil {
		return fmt.Errorf("iterate message attachment blobs: %w", err)
	}

	ts := formatTime(now)
	if _, err := tx.ExecContext(ctx, `
		UPDATE attachment_refs SET revoked_at = ?
		WHERE ref_type = 'message' AND ref_id = ? AND revoked_at IS NULL`,
		ts, messageID); err != nil {
		return fmt.Errorf("revoke message attachment refs: %w", err)
	}
	for _, blobID := range blobIDs {
		refs, err := RecomputeBlobCounters(ctx, tx, blobID)
		if err != nil {
			return err
		}
		if refs == 0 {
			if _, err := tx.ExecContext(ctx, `
				UPDATE attachments
				SET deleted_at = COALESCE(deleted_at, ?),
				    deleted_reason = CASE WHEN deleted_at IS NULL THEN 'message_deleted'
				                         ELSE deleted_reason END
				WHERE message_id = ? AND deleted_at IS NULL`, ts, messageID); err != nil {
				return fmt.Errorf("tombstone message attachments: %w", err)
			}
		}
	}
	return nil
}

// RecomputeBlobCounters makes ref_count/protected_ref_count match active
// attachment_refs. It returns the new ref_count.
func RecomputeBlobCounters(ctx context.Context, tx *sql.Tx, blobID string) (int64, error) {
	if _, err := tx.ExecContext(ctx, `
		UPDATE blobs SET
			ref_count = (
				SELECT COUNT(*) FROM attachment_refs ar
				JOIN attachments a ON a.id = ar.attachment_id
				WHERE a.blob_id = ? AND ar.revoked_at IS NULL
			),
			protected_ref_count = (
				SELECT COUNT(*) FROM attachment_refs ar
				JOIN attachments a ON a.id = ar.attachment_id
				WHERE a.blob_id = ? AND ar.revoked_at IS NULL
				  AND ar.ref_type IN ('task', 'task_source')
			)
		WHERE id = ?`, blobID, blobID, blobID); err != nil {
		return 0, fmt.Errorf("recompute blob counters: %w", err)
	}
	var refCount int64
	if err := tx.QueryRowContext(ctx,
		`SELECT ref_count FROM blobs WHERE id = ?`, blobID).Scan(&refCount); err != nil {
		return 0, fmt.Errorf("read blob ref count: %w", err)
	}
	return refCount, nil
}

// OpenFile resolves an attachment for download and enforces the ACL: chat
// member, saved owner or active task participant. Blob IDs and paths are never
// returned to clients.
func (s *Service) OpenFile(ctx context.Context, userID, attachmentID string) (File, error) {
	attachment, err := s.loadAttachmentLocked(ctx, attachmentID)
	if err != nil {
		return File{}, err
	}
	var (
		blobID      string
		blobGone    sql.NullString
		blobRefs    int64
		chatID      sql.NullString
		messageGone sql.NullString
	)
	err = s.db.QueryRowContext(ctx, `
		SELECT a.blob_id, b.deleted_at, COALESCE(b.ref_count, 0),
		       m.chat_id, m.deleted_at
		FROM attachments a
		LEFT JOIN blobs b ON b.id = a.blob_id
		LEFT JOIN messages m ON m.id = a.message_id
		WHERE a.id = ?`, attachmentID,
	).Scan(&blobID, &blobGone, &blobRefs, &chatID, &messageGone)
	if errors.Is(err, sql.ErrNoRows) {
		return File{}, ErrNotFound
	}
	if err != nil {
		return File{}, fmt.Errorf("load file: %w", err)
	}
	if attachment.DeletedAt != nil || blobGone.Valid {
		return File{}, ErrGone
	}
	if blobRefs == 0 {
		return File{}, ErrGone
	}

	allowed := false
	if chatID.Valid && !messageGone.Valid {
		var member int
		err := s.db.QueryRowContext(ctx, `
			SELECT 1 FROM chat_members WHERE chat_id = ? AND user_id = ?`,
			chatID.String, userID).Scan(&member)
		if err == nil {
			allowed = true
		} else if !errors.Is(err, sql.ErrNoRows) {
			return File{}, fmt.Errorf("check file chat membership: %w", err)
		}
	}
	if !allowed {
		var saved int
		err := s.db.QueryRowContext(ctx, `
			SELECT 1 FROM attachment_refs
			WHERE attachment_id = ? AND ref_type = 'saved'
			  AND user_id = ? AND revoked_at IS NULL LIMIT 1`,
			attachmentID, userID).Scan(&saved)
		if err == nil {
			allowed = true
		} else if !errors.Is(err, sql.ErrNoRows) {
			return File{}, fmt.Errorf("check saved access: %w", err)
		}
	}
	if !allowed {
		var task int
		// Active task participants may read explicit task and source
		// attachments even if they are not in the card chat.
		err := s.db.QueryRowContext(ctx, `
			SELECT 1 FROM attachment_refs ar
			JOIN tasks t ON t.id = ar.ref_id
			WHERE ar.attachment_id = ? AND ar.revoked_at IS NULL
			  AND ar.ref_type IN ('task', 'task_source')
			  AND (t.creator_id = ? OR t.assignee_id = ?)
			  AND t.status IN ('new', 'in_progress')
			LIMIT 1`, attachmentID, userID, userID).Scan(&task)
		if err == nil {
			allowed = true
		} else if !errors.Is(err, sql.ErrNoRows) {
			return File{}, fmt.Errorf("check task access: %w", err)
		}
	}
	if !allowed {
		// Admin sees files explicitly attached to a task card, but never
		// files of the source message (task_source) from a foreign chat.
		var adminTask int
		err := s.db.QueryRowContext(ctx, `
			SELECT 1 FROM attachments a
			JOIN messages m ON m.id = a.message_id
			JOIN users u ON u.id = ? AND u.role = 'admin'
			WHERE a.id = ? AND m.kind = 'task'
			LIMIT 1`, userID, attachmentID).Scan(&adminTask)
		if err == nil {
			allowed = true
		} else if !errors.Is(err, sql.ErrNoRows) {
			return File{}, fmt.Errorf("check admin task access: %w", err)
		}
	}
	if !allowed {
		return File{}, ErrForbidden
	}

	path := s.BlobPath(blobID)
	if path == "" {
		return File{}, ErrNotFound
	}
	info, err := os.Stat(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			s.logger.Error("blob file missing", "attachment_id", attachmentID, "blob_id", blobID)
			return File{}, ErrNotFound
		}
		return File{}, fmt.Errorf("stat blob: %w", err)
	}
	return File{
		Attachment: attachment,
		BlobID:     blobID,
		Path:       filepath.Clean(path),
		ModTime:    info.ModTime(),
	}, nil
}

// ContentDisposition builds a safe attachment header for RFC 6266 clients.
func ContentDisposition(filename string) string {
	filename = strings.TrimSpace(filename)
	if filename == "" {
		filename = "file"
	}
	value := mime.FormatMediaType("attachment", map[string]string{"filename": filename})
	if value == "" {
		return "attachment"
	}
	return value
}

// ---------------------------------------------------------------------------
// «Избранное» (not an archive; saved refs are never protected)

func savedItemColumns() string {
	return `id, user_id, message_id, attachment_id, created_at`
}

func scanSavedItem(row interface{ Scan(...any) error }) (SavedItem, error) {
	var (
		item         SavedItem
		messageID    sql.NullString
		attachmentID sql.NullString
	)
	if err := row.Scan(&item.ID, &item.UserID, &messageID, &attachmentID, &item.CreatedAt); err != nil {
		return SavedItem{}, err
	}
	item.MessageID = nullStringPtr(messageID)
	item.AttachmentID = nullStringPtr(attachmentID)
	item.Protected = false
	item.RetentionNotice = RetentionNotice
	return item, nil
}

// SaveMessage creates saved_items and saved refs (never protected).
func (s *Service) SaveMessage(ctx context.Context, userID, messageID string, attachmentIDs []string) (SavedItemsResponse, bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	var chatID string
	var deletedAt sql.NullString
	err := s.db.QueryRowContext(ctx, `
		SELECT chat_id, deleted_at FROM messages WHERE id = ?`, messageID,
	).Scan(&chatID, &deletedAt)
	if errors.Is(err, sql.ErrNoRows) {
		return SavedItemsResponse{}, false, ErrNotFound
	}
	if err != nil {
		return SavedItemsResponse{}, false, fmt.Errorf("load saved message: %w", err)
	}
	if deletedAt.Valid {
		return SavedItemsResponse{}, false, ErrNotFound
	}
	var member int
	err = s.db.QueryRowContext(ctx, `
		SELECT 1 FROM chat_members WHERE chat_id = ? AND user_id = ?`,
		chatID, userID).Scan(&member)
	if errors.Is(err, sql.ErrNoRows) {
		return SavedItemsResponse{}, false, ErrForbidden
	}
	if err != nil {
		return SavedItemsResponse{}, false, fmt.Errorf("check saved message access: %w", err)
	}

	ids := uniqueIDs(attachmentIDs)
	if len(ids) != len(attachmentIDs) {
		return SavedItemsResponse{}, false, validation("attachment_ids", "attachment_ids содержит повторы")
	}
	if len(ids) > MaxAttachmentsPerMessage {
		return SavedItemsResponse{}, false, validation("attachment_ids", "не более 10 вложений")
	}
	now := s.Now()
	ts := formatTime(now)
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return SavedItemsResponse{}, false, fmt.Errorf("begin save message: %w", err)
	}
	defer tx.Rollback()

	items := make([]SavedItem, 0, max(1, len(ids)))
	created := false
	if len(ids) == 0 {
		var existingID string
		err := tx.QueryRowContext(ctx, `
			SELECT id FROM saved_items
			WHERE user_id = ? AND message_id = ? AND attachment_id IS NULL`,
			userID, messageID).Scan(&existingID)
		switch {
		case err == nil:
			items = append(items, SavedItem{ID: existingID})
		case errors.Is(err, sql.ErrNoRows):
			itemID := newAttachmentID()
			if _, err := tx.ExecContext(ctx, `
				INSERT INTO saved_items (id, user_id, message_id, attachment_id, created_at)
				VALUES (?, ?, ?, NULL, ?)`, itemID, userID, messageID, ts); err != nil {
				return SavedItemsResponse{}, false, fmt.Errorf("insert saved message: %w", err)
			}
			items = append(items, SavedItem{ID: itemID})
			created = true
		default:
			return SavedItemsResponse{}, false, fmt.Errorf("find saved message: %w", err)
		}
	} else {
		for _, attachmentID := range ids {
			var ownerMessage sql.NullString
			var attachmentGone sql.NullString
			err := tx.QueryRowContext(ctx, `
				SELECT message_id, deleted_at FROM attachments WHERE id = ?`,
				attachmentID).Scan(&ownerMessage, &attachmentGone)
			if errors.Is(err, sql.ErrNoRows) {
				return SavedItemsResponse{}, false, validation("attachment_ids", "вложение не найдено")
			}
			if err != nil {
				return SavedItemsResponse{}, false, fmt.Errorf("load saved attachment: %w", err)
			}
			if attachmentGone.Valid {
				return SavedItemsResponse{}, false, ErrNotFound
			}
			if !ownerMessage.Valid || ownerMessage.String != messageID {
				return SavedItemsResponse{}, false, validation("attachment_ids", "вложение не принадлежит сообщению")
			}

			var existingID string
			err = tx.QueryRowContext(ctx, `
				SELECT id FROM saved_items
				WHERE user_id = ? AND message_id = ? AND attachment_id = ?`,
				userID, messageID, attachmentID).Scan(&existingID)
			switch {
			case err == nil:
				items = append(items, SavedItem{ID: existingID})
			case errors.Is(err, sql.ErrNoRows):
				itemID := newAttachmentID()
				if _, err := tx.ExecContext(ctx, `
					INSERT INTO saved_items (id, user_id, message_id, attachment_id, created_at)
					VALUES (?, ?, ?, ?, ?)`, itemID, userID, messageID, attachmentID, ts); err != nil {
					return SavedItemsResponse{}, false, fmt.Errorf("insert saved attachment: %w", err)
				}
				if err := ensureSavedRef(ctx, tx, attachmentID, userID, itemID, ts); err != nil {
					return SavedItemsResponse{}, false, err
				}
				var blobID string
				if err := tx.QueryRowContext(ctx,
					`SELECT blob_id FROM attachments WHERE id = ?`, attachmentID).Scan(&blobID); err != nil {
					return SavedItemsResponse{}, false, fmt.Errorf("load saved blob: %w", err)
				}
				if _, err := RecomputeBlobCounters(ctx, tx, blobID); err != nil {
					return SavedItemsResponse{}, false, err
				}
				items = append(items, SavedItem{ID: itemID})
				created = true
			default:
				return SavedItemsResponse{}, false, fmt.Errorf("find saved attachment: %w", err)
			}
		}
	}
	if err := tx.Commit(); err != nil {
		return SavedItemsResponse{}, false, fmt.Errorf("commit save message: %w", err)
	}

	loaded := make([]SavedItem, 0, len(items))
	for _, item := range items {
		full, err := s.loadSavedItem(ctx, userID, item.ID)
		if err != nil {
			return SavedItemsResponse{}, false, err
		}
		loaded = append(loaded, full)
	}
	return SavedItemsResponse{Items: loaded, RetentionNotice: RetentionNotice}, created, nil
}

// SaveFile saves one accessible attachment to «Избранное».
func (s *Service) SaveFile(ctx context.Context, userID, attachmentID string) (SavedItem, bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	attachment, err := s.loadAttachmentLocked(ctx, attachmentID)
	if err != nil {
		return SavedItem{}, false, err
	}
	if attachment.DeletedAt != nil {
		return SavedItem{}, false, ErrNotFound
	}
	// Reuse the download ACL, but an uploader may save their own completed
	// upload before it is linked to a message (blob ref_count is still zero).
	if _, err := s.OpenFile(ctx, userID, attachmentID); err != nil {
		if (errors.Is(err, ErrForbidden) || errors.Is(err, ErrGone)) &&
			attachment.UploadedBy == userID {
			// allowed
		} else {
			return SavedItem{}, false, err
		}
	}

	var existingID string
	err = s.db.QueryRowContext(ctx, `
		SELECT id FROM saved_items
		WHERE user_id = ? AND attachment_id = ?
		ORDER BY created_at, id LIMIT 1`,
		userID, attachmentID).Scan(&existingID)
	if err == nil {
		item, err := s.loadSavedItem(ctx, userID, existingID)
		return item, false, err
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return SavedItem{}, false, fmt.Errorf("find saved file: %w", err)
	}

	now := s.Now()
	ts := formatTime(now)
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return SavedItem{}, false, fmt.Errorf("begin save file: %w", err)
	}
	defer tx.Rollback()
	itemID := newAttachmentID()
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO saved_items (id, user_id, message_id, attachment_id, created_at)
		VALUES (?, ?, NULL, ?, ?)`, itemID, userID, attachmentID, ts); err != nil {
		return SavedItem{}, false, fmt.Errorf("insert saved file: %w", err)
	}
	if err := ensureSavedRef(ctx, tx, attachmentID, userID, itemID, ts); err != nil {
		return SavedItem{}, false, err
	}
	var blobID string
	if err := tx.QueryRowContext(ctx,
		`SELECT blob_id FROM attachments WHERE id = ?`, attachmentID).Scan(&blobID); err != nil {
		return SavedItem{}, false, fmt.Errorf("load saved file blob: %w", err)
	}
	if _, err := RecomputeBlobCounters(ctx, tx, blobID); err != nil {
		return SavedItem{}, false, err
	}
	if err := tx.Commit(); err != nil {
		return SavedItem{}, false, fmt.Errorf("commit save file: %w", err)
	}
	item, err := s.loadSavedItem(ctx, userID, itemID)
	return item, true, err
}

func ensureSavedRef(ctx context.Context, tx *sql.Tx, attachmentID, userID, savedItemID, ts string) error {
	var exists int
	err := tx.QueryRowContext(ctx, `
		SELECT 1 FROM attachment_refs
		WHERE attachment_id = ? AND ref_type = 'saved' AND user_id = ?
		  AND revoked_at IS NULL LIMIT 1`,
		attachmentID, userID).Scan(&exists)
	if err == nil {
		return nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return fmt.Errorf("find saved ref: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO attachment_refs
			(id, attachment_id, ref_type, ref_id, user_id, created_at)
		VALUES (?, ?, 'saved', ?, ?, ?)`,
		newAttachmentID(), attachmentID, savedItemID, userID, ts); err != nil {
		return fmt.Errorf("insert saved ref: %w", err)
	}
	return nil
}

func (s *Service) loadSavedItem(ctx context.Context, userID, itemID string) (SavedItem, error) {
	item, err := scanSavedItem(s.db.QueryRowContext(ctx, `
		SELECT `+savedItemColumns()+` FROM saved_items
		WHERE id = ? AND user_id = ?`, itemID, userID))
	if errors.Is(err, sql.ErrNoRows) {
		return SavedItem{}, ErrNotFound
	}
	if err != nil {
		return SavedItem{}, fmt.Errorf("load saved item: %w", err)
	}
	if item.MessageID != nil {
		message, err := s.loadSavedMessage(ctx, *item.MessageID)
		if err != nil {
			return SavedItem{}, err
		}
		item.Message = message
	}
	if item.AttachmentID != nil {
		attachment, err := s.loadAttachmentLocked(ctx, *item.AttachmentID)
		if err != nil {
			return SavedItem{}, err
		}
		item.Attachment = &attachment
	}
	item.Protected = false
	item.RetentionNotice = RetentionNotice
	return item, nil
}

func (s *Service) loadSavedMessage(ctx context.Context, messageID string) (*SavedMessage, error) {
	var (
		msg       SavedMessage
		senderID  sql.NullString
		text      sql.NullString
		replyTo   sql.NullString
		editedAt  sql.NullString
		deletedAt sql.NullString
		deletedBy sql.NullString
		clientID  sql.NullString
	)
	err := s.db.QueryRowContext(ctx, `
		SELECT id, chat_id, COALESCE(seq, 0), sender_id, kind, text, reply_to_id,
		       created_at, edited_at, deleted_at, deleted_by, client_msg_id
		FROM messages WHERE id = ?`, messageID,
	).Scan(&msg.ID, &msg.ChatID, &msg.Seq, &senderID, &msg.Type, &text,
		&replyTo, &msg.CreatedAt, &editedAt, &deletedAt, &deletedBy, &clientID)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	if err != nil {
		return nil, fmt.Errorf("load saved message row: %w", err)
	}
	msg.SenderID = nullStringPtr(senderID)
	msg.ReplyToID = nullStringPtr(replyTo)
	msg.EditedAt = nullStringPtr(editedAt)
	msg.DeletedAt = nullStringPtr(deletedAt)
	msg.DeletedBy = nullStringPtr(deletedBy)
	msg.ClientMsgID = nullStringPtr(clientID)
	if deletedAt.Valid {
		msg.Text = nil
	} else {
		msg.Text = nullStringPtr(text)
	}
	attachments, err := LoadAttachments(ctx, s.db, []string{messageID})
	if err != nil {
		return nil, err
	}
	msg.Attachments = attachments[messageID]
	if msg.Attachments == nil {
		msg.Attachments = []Attachment{}
	}
	return &msg, nil
}

// ListSaved returns the caller's forwarding inbox, newest first.
func (s *Service) ListSaved(ctx context.Context, userID string, limit, offset int) (SavedPage, error) {
	if limit <= 0 {
		limit = 50
	}
	if limit > 100 {
		limit = 100
	}
	if offset < 0 {
		offset = 0
	}
	rows, err := s.db.QueryContext(ctx, `
		SELECT `+savedItemColumns()+` FROM saved_items
		WHERE user_id = ?
		ORDER BY created_at DESC, id DESC
		LIMIT ? OFFSET ?`, userID, limit+1, offset)
	if err != nil {
		return SavedPage{}, fmt.Errorf("list saved items: %w", err)
	}
	ids := make([]string, 0, limit+1)
	for rows.Next() {
		item, err := scanSavedItem(rows)
		if err != nil {
			rows.Close()
			return SavedPage{}, fmt.Errorf("scan saved item: %w", err)
		}
		ids = append(ids, item.ID)
	}
	if err := rows.Close(); err != nil {
		return SavedPage{}, fmt.Errorf("close saved items: %w", err)
	}
	if err := rows.Err(); err != nil {
		return SavedPage{}, fmt.Errorf("iterate saved items: %w", err)
	}
	page := SavedPage{Items: make([]SavedItem, 0, limit), RetentionNotice: RetentionNotice}
	if len(ids) > limit {
		ids = ids[:limit]
		page.HasMore = true
	}
	for _, itemID := range ids {
		item, err := s.loadSavedItem(ctx, userID, itemID)
		if err != nil {
			return SavedPage{}, err
		}
		page.Items = append(page.Items, item)
	}
	if page.HasMore {
		next := fmt.Sprintf("%d", offset+len(page.Items))
		page.NextCursor = &next
	}
	return page, nil
}

// DeleteSaved removes one saved item and revokes its saved ref. If no refs
// remain the blob is deleted immediately.
func (s *Service) DeleteSaved(ctx context.Context, userID, itemID string) error {
	s.mu.Lock()
	defer s.mu.Unlock()

	var attachmentID sql.NullString
	err := s.db.QueryRowContext(ctx, `
		SELECT attachment_id FROM saved_items WHERE id = ? AND user_id = ?`,
		itemID, userID).Scan(&attachmentID)
	if errors.Is(err, sql.ErrNoRows) {
		return ErrNotFound
	}
	if err != nil {
		return fmt.Errorf("load saved item to delete: %w", err)
	}
	now := s.Now()
	ts := formatTime(now)
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin delete saved: %w", err)
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx,
		`DELETE FROM saved_items WHERE id = ? AND user_id = ?`, itemID, userID); err != nil {
		return fmt.Errorf("delete saved item: %w", err)
	}
	blobID := ""
	tombstoned := false
	if attachmentID.Valid {
		// A user may have another saved item for the same attachment. Move the
		// active saved ref to that item; only revoke it when this was the last
		// copy in «Избранном».
		var remainingID string
		remainingErr := tx.QueryRowContext(ctx, `
			SELECT id FROM saved_items
			WHERE user_id = ? AND attachment_id = ?
			ORDER BY created_at, id LIMIT 1`,
			userID, attachmentID.String).Scan(&remainingID)
		switch {
		case remainingErr == nil:
			if _, err := tx.ExecContext(ctx, `
				UPDATE attachment_refs SET ref_id = ?
				WHERE attachment_id = ? AND ref_type = 'saved' AND user_id = ?
				  AND revoked_at IS NULL`,
				remainingID, attachmentID.String, userID); err != nil {
				return fmt.Errorf("retarget saved ref: %w", err)
			}
		case errors.Is(remainingErr, sql.ErrNoRows):
			if _, err := tx.ExecContext(ctx, `
				UPDATE attachment_refs SET revoked_at = ?
				WHERE attachment_id = ? AND ref_type = 'saved' AND user_id = ?
				  AND revoked_at IS NULL`,
				ts, attachmentID.String, userID); err != nil {
				return fmt.Errorf("revoke saved ref: %w", err)
			}
		default:
			return fmt.Errorf("find remaining saved item: %w", remainingErr)
		}
		if err := tx.QueryRowContext(ctx,
			`SELECT blob_id FROM attachments WHERE id = ?`, attachmentID.String).Scan(&blobID); err != nil {
			if !errors.Is(err, sql.ErrNoRows) {
				return fmt.Errorf("load saved blob: %w", err)
			}
			blobID = ""
		}
	}
	if blobID != "" {
		refs, err := RecomputeBlobCounters(ctx, tx, blobID)
		if err != nil {
			return err
		}
		if refs == 0 {
			if _, err := tx.ExecContext(ctx, `
				UPDATE attachments SET deleted_at = COALESCE(deleted_at, ?),
					deleted_reason = CASE WHEN deleted_at IS NULL THEN 'manual' ELSE deleted_reason END
				WHERE blob_id = ? AND deleted_at IS NULL`, ts, blobID); err != nil {
				return fmt.Errorf("tombstone saved blob attachments: %w", err)
			}
			if _, err := tx.ExecContext(ctx, `
				UPDATE blobs SET deleted_at = COALESCE(deleted_at, ?), ref_count = 0,
					protected_ref_count = 0
				WHERE id = ?`, ts, blobID); err != nil {
				return fmt.Errorf("tombstone saved blob: %w", err)
			}
			if _, err := tx.ExecContext(ctx, `
				UPDATE upload_sessions SET status = 'expired', reserved_bytes = 0
				WHERE status = 'complete' AND reserved_bytes > 0 AND attachment_id = ?`,
				attachmentID.String); err != nil {
				return fmt.Errorf("release saved blob reservation: %w", err)
			}
			tombstoned = true
		}
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit delete saved: %w", err)
	}
	if tombstoned {
		// Best effort removal after the row is tombstoned. Open downloads keep
		// their file descriptor and can finish on Linux.
		s.removeBlobFile(blobID)
	}
	return nil
}

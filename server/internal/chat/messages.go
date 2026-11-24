package chat

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"strings"
	"unicode/utf8"

	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
)

// SendMessage stores a text message and its message.created event in one
// transaction. Repeating client_msg_id with identical content returns the
// existing message (created=false); different content is an idempotency
// mismatch.
func (s *Service) SendMessage(
	ctx context.Context,
	userID, chatID, text, clientMsgID, replyToID string,
	attachmentIDs []string,
) (Message, []Event, bool, error) {
	if !validUUID(strings.TrimSpace(clientMsgID)) {
		return Message{}, nil, false, validation("client_msg_id", "client_msg_id должен быть UUID")
	}
	clientMsgID = strings.TrimSpace(clientMsgID)
	rawText := strings.TrimSpace(text)
	if rawText == "" && len(attachmentIDs) == 0 {
		return Message{}, nil, false, validation("text", "текст сообщения обязателен")
	}
	normalizedText := rawText
	if utf8.RuneCountInString(normalizedText) > MaxMessageRunes {
		return Message{}, nil, false, validation("text", "текст не должен превышать 10000 символов")
	}
	if len(attachmentIDs) > storage.MaxAttachmentsPerMessage {
		return Message{}, nil, false, validation("attachment_ids", "не более 10 вложений на сообщение")
	}
	replyToID = strings.TrimSpace(replyToID)
	if replyToID != "" && !validUUID(replyToID) {
		return Message{}, nil, false, validation("reply_to_id", "reply_to_id должен быть UUID")
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Message{}, nil, false, fmt.Errorf("begin send message: %w", err)
	}
	defer tx.Rollback()

	if _, err := loadMember(ctx, tx, chatID, userID); err != nil {
		return Message{}, nil, false, err
	}

	existing, err := scanMessage(tx.QueryRowContext(ctx, `
		SELECT `+messageColumns+` FROM messages
		WHERE sender_id = ? AND client_msg_id = ?`, userID, clientMsgID))
	if err == nil {
		if attachErr := attachToMessages(ctx, tx, []*Message{&existing}); attachErr != nil {
			return Message{}, nil, false, attachErr
		}
		if !sameMessageContent(existing, chatID, normalizedText, replyToID, attachmentIDs) {
			return Message{}, nil, false, ErrIdempotencyMismatch
		}
		if err := commit(tx); err != nil {
			return Message{}, nil, false, err
		}
		return existing, nil, false, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return Message{}, nil, false, fmt.Errorf("check idempotency: %w", err)
	}

	if replyToID != "" {
		var exists int
		err := tx.QueryRowContext(ctx,
			`SELECT 1 FROM messages WHERE id = ? AND chat_id = ?`,
			replyToID, chatID).Scan(&exists)
		if errors.Is(err, sql.ErrNoRows) {
			return Message{}, nil, false, validation("reply_to_id", "сообщение для ответа не найдено в этом чате")
		}
		if err != nil {
			return Message{}, nil, false, fmt.Errorf("check reply target: %w", err)
		}
	}

	ts := now()
	messageID := generateID()
	kind := "text"
	if len(attachmentIDs) > 0 {
		kind = "file"
	}
	var reply any
	if replyToID != "" {
		reply = replyToID
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO messages
			(id, chat_id, sender_id, kind, text, client_msg_id, reply_to_id, created_at)
		VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
		messageID, chatID, userID, kind, normalizedText, clientMsgID, reply, ts,
	); err != nil {
		if isUniqueViolation(err) {
			// The same client_msg_id was inserted concurrently. The request is
			// a retry; return the winner rather than a duplicate.
			_ = tx.Rollback()
			var existing Message
			scanErr := func() error {
				row := s.db.QueryRowContext(ctx, `
					SELECT `+messageColumns+` FROM messages
					WHERE sender_id = ? AND client_msg_id = ?`, userID, clientMsgID)
				msg, scanErr := scanMessage(row)
				existing = msg
				if scanErr != nil {
					return scanErr
				}
				return attachToMessages(ctx, s.db, []*Message{&existing})
			}()
			if scanErr != nil {
				return Message{}, nil, false, ErrConflict
			}
			if !sameMessageContent(existing, chatID, normalizedText, replyToID, attachmentIDs) {
				return Message{}, nil, false, ErrIdempotencyMismatch
			}
			return existing, nil, false, nil
		}
		return Message{}, nil, false, fmt.Errorf("insert message: %w", err)
	}

	if len(attachmentIDs) > 0 {
		nowTime, parseErr := store.ParseTime(ts)
		if parseErr != nil {
			return Message{}, nil, false, fmt.Errorf("parse message timestamp: %w", parseErr)
		}
		if _, err := storage.LinkAttachmentsToMessage(
			ctx, tx, userID, messageID, attachmentIDs, nowTime,
		); err != nil {
			return Message{}, nil, false, err
		}
	}

	seq, err := insertEvent(ctx, tx, "message.created", userID, chatID, ts)
	if err != nil {
		return Message{}, nil, false, err
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE messages SET seq = ? WHERE id = ?`, seq, messageID); err != nil {
		return Message{}, nil, false, fmt.Errorf("set message seq: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE chats SET updated_at = ? WHERE id = ?`, ts, chatID); err != nil {
		return Message{}, nil, false, fmt.Errorf("touch chat: %w", err)
	}
	// The sender has implicitly read their own message.
	if _, err := tx.ExecContext(ctx, `
		UPDATE chat_members SET last_read_seq = ?
		WHERE chat_id = ? AND user_id = ? AND last_read_seq < ?`,
		seq, chatID, userID, seq); err != nil {
		return Message{}, nil, false, fmt.Errorf("advance sender read seq: %w", err)
	}

	message, err := loadMessage(ctx, tx, messageID)
	if err != nil {
		return Message{}, nil, false, err
	}
	if err := setEventData(ctx, tx, seq, map[string]any{"message": message}); err != nil {
		return Message{}, nil, false, err
	}
	recipients, err := chatRecipients(ctx, tx, chatID)
	if err != nil {
		return Message{}, nil, false, err
	}
	event, err := makeEvent(seq, "message.created", ts, chatID,
		map[string]any{"message": message}, recipients)
	if err != nil {
		return Message{}, nil, false, err
	}
	if err := commit(tx); err != nil {
		return Message{}, nil, false, err
	}
	return message, []Event{event}, true, nil
}

func sameMessageContent(message Message, chatID, text, replyToID string, attachmentIDs []string) bool {
	if message.ChatID != chatID || message.DeletedAt != nil {
		return false
	}
	existingText := ""
	if message.Text != nil {
		existingText = *message.Text
	}
	if existingText != text {
		return false
	}
	existingReply := ""
	if message.ReplyToID != nil {
		existingReply = *message.ReplyToID
	}
	if existingReply != replyToID {
		return false
	}
	want := make(map[string]bool, len(attachmentIDs))
	for _, attachmentID := range attachmentIDs {
		want[strings.TrimSpace(attachmentID)] = true
	}
	if len(want) != len(message.Attachments) {
		return false
	}
	for _, attachment := range message.Attachments {
		if !want[attachment.ID] {
			return false
		}
	}
	return true
}

// ListChatMessages returns a newest-first page of chat history. Tombstones are
// included with an empty text and deleted_at set.
func (s *Service) ListChatMessages(
	ctx context.Context,
	userID, chatID, beforeID string,
	limit int,
) (MessagePage, error) {
	if _, err := loadMember(ctx, s.db, chatID, userID); err != nil {
		return MessagePage{}, err
	}
	limit = normalizeLimit(limit, DefaultPageSize, MaxPageSize)
	return listMessages(ctx, s.db, chatID, strings.TrimSpace(beforeID), limit)
}

// UpdateMessage edits the text of the author's message and writes
// message.updated in the same transaction.
func (s *Service) UpdateMessage(
	ctx context.Context,
	userID, messageID, text string,
) (Message, []Event, error) {
	normalizedText, err := normalizeText(text)
	if err != nil {
		return Message{}, nil, err
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Message{}, nil, fmt.Errorf("begin edit message: %w", err)
	}
	defer tx.Rollback()

	message, err := loadMessage(ctx, tx, messageID)
	if err != nil {
		return Message{}, nil, err
	}
	if _, err := loadMember(ctx, tx, message.ChatID, userID); err != nil {
		return Message{}, nil, err
	}
	if message.SenderID == nil || *message.SenderID != userID {
		return Message{}, nil, ErrForbidden
	}
	if message.Type == "task" {
		return Message{}, nil, ErrConflict
	}
	if message.DeletedAt != nil {
		return Message{}, nil, ErrConflict
	}

	ts := now()
	if _, err := tx.ExecContext(ctx,
		`UPDATE messages SET text = ?, edited_at = ? WHERE id = ?`,
		normalizedText, ts, messageID); err != nil {
		return Message{}, nil, fmt.Errorf("update message: %w", err)
	}
	updated, err := loadMessage(ctx, tx, messageID)
	if err != nil {
		return Message{}, nil, err
	}
	recipients, err := chatRecipients(ctx, tx, message.ChatID)
	if err != nil {
		return Message{}, nil, err
	}
	event, err := newEvent(ctx, tx, "message.updated", userID, message.ChatID, ts,
		map[string]any{
			"message":        updated,
			"changed_fields": []string{"text"},
		}, recipients)
	if err != nil {
		return Message{}, nil, err
	}
	if err := commit(tx); err != nil {
		return Message{}, nil, err
	}
	return updated, []Event{event}, nil
}

// DeleteMessage tombstones a message. The author may delete their own message;
// the owner of a group chat may moderate any message. Admin override is not
// implemented (protocol says admins do not delete other people's messages).
func (s *Service) DeleteMessage(ctx context.Context, userID, messageID string) ([]Event, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, fmt.Errorf("begin delete message: %w", err)
	}
	defer tx.Rollback()

	message, err := loadMessage(ctx, tx, messageID)
	if err != nil {
		return nil, err
	}
	if _, err := loadMember(ctx, tx, message.ChatID, userID); err != nil {
		return nil, err
	}

	var chatType string
	var ownerID sql.NullString
	if err := tx.QueryRowContext(ctx,
		`SELECT type, owner_id FROM chats WHERE id = ?`, message.ChatID,
	).Scan(&chatType, &ownerID); err != nil {
		return nil, fmt.Errorf("load chat for delete: %w", err)
	}

	reason := ""
	switch {
	case message.SenderID != nil && *message.SenderID == userID:
		reason = "author"
	case chatType == "group" && ownerID.Valid && ownerID.String == userID:
		reason = "chat_owner"
	default:
		return nil, ErrForbidden
	}
	if message.Type == "task" {
		// Task cards are cancelled through the task API, never tombstoned.
		return nil, ErrConflict
	}

	if message.DeletedAt != nil {
		if err := commit(tx); err != nil {
			return nil, err
		}
		return nil, nil
	}

	ts := now()
	if _, err := tx.ExecContext(ctx,
		`UPDATE messages SET text = '', deleted_at = ?, deleted_by = ? WHERE id = ?`,
		ts, userID, messageID); err != nil {
		return nil, fmt.Errorf("tombstone message: %w", err)
	}
	nowTime, err := store.ParseTime(ts)
	if err != nil {
		return nil, fmt.Errorf("parse delete timestamp: %w", err)
	}
	if err := storage.RevokeMessageAttachmentRefs(ctx, tx, messageID, nowTime); err != nil {
		return nil, err
	}
	recipients, err := chatRecipients(ctx, tx, message.ChatID)
	if err != nil {
		return nil, err
	}
	event, err := newEvent(ctx, tx, "message.deleted", userID, message.ChatID, ts,
		map[string]any{
			"message_id": messageID,
			"chat_id":    message.ChatID,
			"deleted_at": ts,
			"deleted_by": userID,
			"reason":     reason,
		}, recipients)
	if err != nil {
		return nil, err
	}
	if err := commit(tx); err != nil {
		return nil, err
	}
	return []Event{event}, nil
}

// MarkRead advances the member's last_read_seq, clamped to the latest message
// seq in the chat. It is idempotent and writes read.updated to the user's own
// devices.
func (s *Service) MarkRead(ctx context.Context, userID, chatID string, lastReadSeq int64) (ReadReceipt, []Event, error) {
	if lastReadSeq < 0 {
		return ReadReceipt{}, nil, validation("last_read_seq", "last_read_seq не может быть отрицательным")
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return ReadReceipt{}, nil, fmt.Errorf("begin read receipt: %w", err)
	}
	defer tx.Rollback()

	member, err := loadMember(ctx, tx, chatID, userID)
	if err != nil {
		return ReadReceipt{}, nil, err
	}
	var maxSeq int64
	if err := tx.QueryRowContext(ctx,
		`SELECT COALESCE(MAX(seq), 0) FROM messages WHERE chat_id = ?`, chatID,
	).Scan(&maxSeq); err != nil {
		return ReadReceipt{}, nil, fmt.Errorf("max chat seq: %w", err)
	}
	if lastReadSeq > maxSeq {
		lastReadSeq = maxSeq
	}

	ts := now()
	if lastReadSeq <= member.LastReadSeq {
		receipt := ReadReceipt{
			ChatID: chatID, UserID: userID,
			LastReadSeq: member.LastReadSeq, ReadAt: ts,
		}
		if err := commit(tx); err != nil {
			return ReadReceipt{}, nil, err
		}
		return receipt, nil, nil
	}

	if _, err := tx.ExecContext(ctx, `
		UPDATE chat_members SET last_read_seq = ?
		WHERE chat_id = ? AND user_id = ?`, lastReadSeq, chatID, userID,
	); err != nil {
		return ReadReceipt{}, nil, fmt.Errorf("update read seq: %w", err)
	}
	event, err := newEvent(ctx, tx, "read.updated", userID, chatID, ts,
		map[string]any{
			"chat_id":       chatID,
			"user_id":       userID,
			"last_read_seq": lastReadSeq,
			"read_at":       ts,
		}, []string{userID})
	if err != nil {
		return ReadReceipt{}, nil, err
	}
	if err := commit(tx); err != nil {
		return ReadReceipt{}, nil, err
	}
	return ReadReceipt{
		ChatID: chatID, UserID: userID,
		LastReadSeq: lastReadSeq, ReadAt: ts,
	}, []Event{event}, nil
}

// MarkMessageRead marks the chat read up to the message's seq.
func (s *Service) MarkMessageRead(ctx context.Context, userID, messageID string) (ReadReceipt, []Event, error) {
	message, err := loadMessage(ctx, s.db, messageID)
	if err != nil {
		return ReadReceipt{}, nil, err
	}
	return s.MarkRead(ctx, userID, message.ChatID, message.Seq)
}

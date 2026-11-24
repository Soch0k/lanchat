package chat

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"time"

	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
)

// HistoryKeepMessagesPerChat is the number of newest messages retained in each
// chat by the yearly text-history job. Everything older is deleted.
const HistoryKeepMessagesPerChat = 10

// HistoryPrunedEvent is written once per affected chat. It is intentionally a
// normal event row so /sync clients can refresh their local cache.
const HistoryPrunedEvent = "history.pruned"

// HistoryPruneChat describes one chat changed by PruneHistory.
type HistoryPruneChat struct {
	ChatID          string `json:"chat_id"`
	DeletedMessages int    `json:"deleted_messages"`
}

// HistoryPruneResult summarises one yearly history cleanup.
type HistoryPruneResult struct {
	Year            int                `json:"year"`
	Skipped         bool               `json:"skipped"`
	Chats           int                `json:"chats"`
	DeletedMessages int                `json:"deleted_messages"`
	Details         []HistoryPruneChat `json:"details,omitempty"`
}

// PruneHistory keeps only the newest HistoryKeepMessagesPerChat messages in
// every chat (direct/group/saved). Old task cards are deleted while task rows
// remain. Message attachment refs are revoked so their blobs become retention
// candidates. The settings.history_pruned_year marker makes the job
// idempotent; callers run it at 00:00 on 1 January server time and catch up at
// startup if the current year has not been pruned yet.
func (s *Service) PruneHistory(
	ctx context.Context,
	now time.Time,
	location *time.Location,
) (HistoryPruneResult, error) {
	if location == nil {
		location = time.Local
	}
	year := now.In(location).Year()
	result := HistoryPruneResult{Year: year}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return HistoryPruneResult{}, fmt.Errorf("begin history prune: %w", err)
	}
	defer tx.Rollback()

	var prunedYear int
	err = tx.QueryRowContext(ctx,
		`SELECT history_pruned_year FROM settings WHERE id = 1`).Scan(&prunedYear)
	if errors.Is(err, sql.ErrNoRows) {
		return HistoryPruneResult{}, fmt.Errorf("history prune: settings row is missing")
	}
	if err != nil {
		return HistoryPruneResult{}, fmt.Errorf("read history prune year: %w", err)
	}
	if prunedYear >= year {
		if err := commit(tx); err != nil {
			return HistoryPruneResult{}, err
		}
		result.Skipped = true
		return result, nil
	}

	rows, err := tx.QueryContext(ctx, `SELECT id FROM chats ORDER BY id`)
	if err != nil {
		return HistoryPruneResult{}, fmt.Errorf("list chats for history prune: %w", err)
	}
	chatIDs := make([]string, 0, 16)
	for rows.Next() {
		var chatID string
		if err := rows.Scan(&chatID); err != nil {
			rows.Close()
			return HistoryPruneResult{}, fmt.Errorf("scan chat for history prune: %w", err)
		}
		chatIDs = append(chatIDs, chatID)
	}
	if err := rows.Close(); err != nil {
		return HistoryPruneResult{}, fmt.Errorf("close chats for history prune: %w", err)
	}
	if err := rows.Err(); err != nil {
		return HistoryPruneResult{}, fmt.Errorf("iterate chats for history prune: %w", err)
	}

	ts := store.FormatTime(now)
	for _, chatID := range chatIDs {
		deleted, err := pruneChatHistory(ctx, tx, chatID, year, ts, now)
		if err != nil {
			return HistoryPruneResult{}, err
		}
		if deleted == 0 {
			continue
		}
		result.Chats++
		result.DeletedMessages += deleted
		result.Details = append(result.Details, HistoryPruneChat{
			ChatID:          chatID,
			DeletedMessages: deleted,
		})
	}

	if _, err := tx.ExecContext(ctx, `
		UPDATE settings SET history_pruned_year = ?, updated_at = ? WHERE id = 1`,
		year, ts); err != nil {
		return HistoryPruneResult{}, fmt.Errorf("record history prune year: %w", err)
	}
	if err := commit(tx); err != nil {
		return HistoryPruneResult{}, err
	}
	return result, nil
}

func pruneChatHistory(
	ctx context.Context,
	tx *sql.Tx,
	chatID string,
	year int,
	ts string,
	now time.Time,
) (int, error) {
	rows, err := tx.QueryContext(ctx, `
		SELECT id FROM messages
		WHERE chat_id = ?
		ORDER BY created_at DESC, id DESC
		LIMIT -1 OFFSET ?`, chatID, HistoryKeepMessagesPerChat)
	if err != nil {
		return 0, fmt.Errorf("list old messages in chat %s: %w", chatID, err)
	}
	messageIDs := make([]string, 0, 32)
	for rows.Next() {
		var messageID string
		if err := rows.Scan(&messageID); err != nil {
			rows.Close()
			return 0, fmt.Errorf("scan old message in chat %s: %w", chatID, err)
		}
		messageIDs = append(messageIDs, messageID)
	}
	if err := rows.Close(); err != nil {
		return 0, fmt.Errorf("close old messages in chat %s: %w", chatID, err)
	}
	if err := rows.Err(); err != nil {
		return 0, fmt.Errorf("iterate old messages in chat %s: %w", chatID, err)
	}
	if len(messageIDs) == 0 {
		return 0, nil
	}

	// Revoke message refs first. Blobs with no remaining refs become orphan
	// candidates; blobs kept by a saved/task ref stay until normal retention.
	for _, messageID := range messageIDs {
		if err := storage.RevokeMessageAttachmentRefs(ctx, tx, messageID, now); err != nil {
			return 0, err
		}
	}
	// Foreign keys set reply_to_id/source_message_id/attachment.message_id to
	// NULL where a remaining row referenced a deleted message. Task rows and
	// task_events are deliberately preserved.
	for start := 0; start < len(messageIDs); start += 200 {
		end := start + 200
		if end > len(messageIDs) {
			end = len(messageIDs)
		}
		chunk := messageIDs[start:end]
		query := `DELETE FROM messages WHERE id IN (` + placeholders(len(chunk)) + `)`
		args := make([]any, len(chunk))
		for i, messageID := range chunk {
			args[i] = messageID
		}
		if _, err := tx.ExecContext(ctx, query, args...); err != nil {
			return 0, fmt.Errorf("delete old messages in chat %s: %w", chatID, err)
		}
	}

	seq, err := insertEvent(ctx, tx, HistoryPrunedEvent, "", chatID, ts)
	if err != nil {
		return 0, err
	}
	if err := setEventData(ctx, tx, seq, map[string]any{
		"chat_id": chatID,
		"count":   len(messageIDs),
		"year":    year,
	}); err != nil {
		return 0, err
	}
	return len(messageIDs), nil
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

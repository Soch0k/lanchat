package chat

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"strings"
)

// Sync returns persisted events after sinceSeq that the user is allowed to
// see. Membership is evaluated at read time: a removed member stops receiving a
// chat's events, while personal events (pins/read receipts) are delivered only
// to their owner.
func (s *Service) Sync(
	ctx context.Context,
	userID string,
	sinceSeq int64,
	limit int,
	clientEpoch string,
) (SyncResult, error) {
	if sinceSeq < 0 {
		return SyncResult{}, validation("since_seq", "since_seq не может быть отрицательным")
	}
	limit = normalizeLimit(limit, DefaultSyncLimit, MaxSyncLimit)

	var (
		current, minAvailable int64
		epoch                 string
	)
	if err := s.db.QueryRowContext(ctx,
		`SELECT COALESCE(MAX(seq), 0), COALESCE(MIN(seq), 0) FROM events`,
	).Scan(&current, &minAvailable); err != nil {
		return SyncResult{}, fmt.Errorf("read event bounds: %w", err)
	}
	if err := s.db.QueryRowContext(ctx,
		`SELECT server_epoch FROM settings WHERE id = 1`).Scan(&epoch); err != nil {
		return SyncResult{}, fmt.Errorf("read sync epoch: %w", err)
	}

	if clientEpoch != "" && clientEpoch != epoch {
		return SyncResult{}, &SnapshotRequiredError{
			CurrentSeq: current, MinAvailableSeq: minAvailable, ServerEpoch: epoch,
		}
	}
	if sinceSeq > current || (minAvailable > 0 && sinceSeq < minAvailable-1) {
		return SyncResult{}, &SnapshotRequiredError{
			CurrentSeq: current, MinAvailableSeq: minAvailable, ServerEpoch: epoch,
		}
	}

	rows, err := s.db.QueryContext(ctx, `
		SELECT seq, type, ts, actor_id, chat_id, data_json
		FROM events WHERE seq > ? ORDER BY seq LIMIT ?`,
		sinceSeq, limit+1,
	)
	if err != nil {
		return SyncResult{}, fmt.Errorf("query events: %w", err)
	}

	type rawEvent struct {
		seq    int64
		typ    string
		ts     string
		chatID string
		data   string
	}
	raw := make([]rawEvent, 0, limit+1)
	for rows.Next() {
		var (
			evt    rawEvent
			actor  sql.NullString
			chatID sql.NullString
		)
		if err := rows.Scan(&evt.seq, &evt.typ, &evt.ts, &actor, &chatID, &evt.data); err != nil {
			rows.Close()
			return SyncResult{}, fmt.Errorf("scan event: %w", err)
		}
		evt.chatID = chatID.String
		raw = append(raw, evt)
	}
	if err := rows.Close(); err != nil {
		return SyncResult{}, fmt.Errorf("close event rows: %w", err)
	}
	if err := rows.Err(); err != nil {
		return SyncResult{}, fmt.Errorf("iterate events: %w", err)
	}

	hasMore := len(raw) > limit
	if hasMore {
		raw = raw[:limit]
	}
	nextSeq := current
	if len(raw) > 0 {
		nextSeq = raw[len(raw)-1].seq
	}

	memberOf, err := s.memberChatSet(ctx, userID)
	if err != nil {
		return SyncResult{}, err
	}
	viewerIsAdmin, err := s.isAdmin(ctx, userID)
	if err != nil {
		return SyncResult{}, err
	}
	events := make([]Event, 0, len(raw))
	for _, evt := range raw {
		data := json.RawMessage(evt.data)
		if !json.Valid(data) {
			data = json.RawMessage(`{}`)
		}
		if !eventVisibleTo(evt.typ, evt.chatID, data, memberOf, userID, viewerIsAdmin) {
			continue
		}
		events = append(events, Event{
			Seq:    evt.seq,
			Type:   evt.typ,
			TS:     evt.ts,
			Data:   data,
			ChatID: evt.chatID,
		})
	}

	return SyncResult{
		Events:      events,
		NextSeq:     nextSeq,
		HasMore:     hasMore,
		ServerEpoch: epoch,
		ServerTime:  now(),
	}, nil
}

func (s *Service) memberChatSet(ctx context.Context, userID string) (map[string]bool, error) {
	rows, err := s.db.QueryContext(ctx,
		`SELECT chat_id FROM chat_members WHERE user_id = ?`, userID)
	if err != nil {
		return nil, fmt.Errorf("list member chats: %w", err)
	}
	defer rows.Close()
	set := make(map[string]bool)
	for rows.Next() {
		var chatID string
		if err := rows.Scan(&chatID); err != nil {
			return nil, fmt.Errorf("scan member chat: %w", err)
		}
		set[chatID] = true
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate member chats: %w", err)
	}
	return set, nil
}

func (s *Service) isAdmin(ctx context.Context, userID string) (bool, error) {
	var role string
	err := s.db.QueryRowContext(ctx,
		`SELECT role FROM users WHERE id = ?`, userID).Scan(&role)
	if errors.Is(err, sql.ErrNoRows) {
		return false, nil
	}
	if err != nil {
		return false, fmt.Errorf("load sync viewer role: %w", err)
	}
	return role == "admin", nil
}

func eventVisibleTo(
	eventType, chatID string,
	data json.RawMessage,
	memberOf map[string]bool,
	userID string,
	viewerIsAdmin bool,
) bool {
	switch eventType {
	case "chat.pinned", "chat.unpinned", "read.updated":
		var payload struct {
			UserID string `json:"user_id"`
		}
		if err := json.Unmarshal(data, &payload); err != nil {
			return false
		}
		return payload.UserID == userID
	default:
		if strings.HasPrefix(eventType, "task.") {
			if viewerIsAdmin {
				return true
			}
			var payload struct {
				Task struct {
					CreatorID  string `json:"creator_id"`
					AssigneeID string `json:"assignee_id"`
				} `json:"task"`
			}
			if err := json.Unmarshal(data, &payload); err == nil {
				if payload.Task.CreatorID == userID || payload.Task.AssigneeID == userID {
					return true
				}
			}
		}
		return chatID != "" && memberOf[chatID]
	}
}

// Snapshot returns the user's chats and a bounded recent history at a fixed
// event boundary. The caller resumes with /sync?since_seq=snapshot_seq.
func (s *Service) Snapshot(ctx context.Context, userID string, messageLimitPerChat int) (SnapshotResult, error) {
	if messageLimitPerChat < 0 {
		messageLimitPerChat = 0
	}
	if messageLimitPerChat > MaxPageSize {
		messageLimitPerChat = MaxPageSize
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return SnapshotResult{}, fmt.Errorf("begin snapshot: %w", err)
	}
	defer tx.Rollback()

	var (
		snapshotSeq int64
		epoch       string
	)
	if err := tx.QueryRowContext(ctx,
		`SELECT COALESCE(MAX(seq), 0) FROM events`).Scan(&snapshotSeq); err != nil {
		return SnapshotResult{}, fmt.Errorf("snapshot seq: %w", err)
	}
	if err := tx.QueryRowContext(ctx,
		`SELECT server_epoch FROM settings WHERE id = 1`).Scan(&epoch); err != nil {
		return SnapshotResult{}, fmt.Errorf("snapshot epoch: %w", err)
	}

	rows, err := tx.QueryContext(ctx, `
		SELECT c.id
		FROM chat_members m
		JOIN chats c ON c.id = m.chat_id
		LEFT JOIN chat_pins p ON p.chat_id = c.id AND p.user_id = m.user_id
		WHERE m.user_id = ? AND c.deleted_at IS NULL
		ORDER BY CASE WHEN p.chat_id IS NULL THEN 1 ELSE 0 END,
		         p.pinned_at DESC,
		         COALESCE((SELECT MAX(msg.created_at) FROM messages msg WHERE msg.chat_id = c.id),
		                  c.updated_at) DESC,
		         c.id`,
		userID,
	)
	if err != nil {
		return SnapshotResult{}, fmt.Errorf("snapshot chats: %w", err)
	}
	chatIDs := make([]string, 0, 16)
	for rows.Next() {
		var chatID string
		if err := rows.Scan(&chatID); err != nil {
			rows.Close()
			return SnapshotResult{}, fmt.Errorf("scan snapshot chat: %w", err)
		}
		chatIDs = append(chatIDs, chatID)
	}
	if err := rows.Close(); err != nil {
		return SnapshotResult{}, fmt.Errorf("close snapshot chats: %w", err)
	}
	if err := rows.Err(); err != nil {
		return SnapshotResult{}, fmt.Errorf("iterate snapshot chats: %w", err)
	}

	result := SnapshotResult{
		SnapshotSeq:         snapshotSeq,
		ServerEpoch:         epoch,
		ServerTime:          now(),
		Users:               make([]UserSummary, 0, 8),
		Chats:               make([]Chat, 0, len(chatIDs)),
		Tasks:               make([]Task, 0),
		Messages:            make([]Message, 0, len(chatIDs)*messageLimitPerChat),
		MessageLimitPerChat: messageLimitPerChat,
	}
	role, err := s.userRole(ctx, tx, userID)
	if err != nil {
		return SnapshotResult{}, err
	}
	today := companyToday(ctx, tx)
	tasks, err := listSnapshotTasks(ctx, tx, userID, role, today)
	if err != nil {
		return SnapshotResult{}, err
	}
	result.Tasks = tasks
	seenUsers := make(map[string]bool)
	for _, chatID := range chatIDs {
		chat, err := loadChat(ctx, tx, chatID, userID)
		if err != nil {
			return SnapshotResult{}, err
		}
		result.Chats = append(result.Chats, chat)
		for _, member := range chat.Members {
			if member.User != nil && !seenUsers[member.User.ID] {
				seenUsers[member.User.ID] = true
				result.Users = append(result.Users, *member.User)
			}
		}
		page, err := listMessages(ctx, tx, chatID, "", messageLimitPerChat)
		if err != nil {
			return SnapshotResult{}, err
		}
		result.Messages = append(result.Messages, page.Items...)
	}
	if err := commit(tx); err != nil {
		return SnapshotResult{}, err
	}
	return result, nil
}

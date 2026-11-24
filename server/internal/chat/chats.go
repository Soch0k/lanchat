package chat

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"strconv"
	"strings"
)

// loadChat builds the requesting user's view of a chat. It returns ErrNotFound
// for an unknown/deleted chat and ErrForbidden when the user is not a member.
func loadChat(ctx context.Context, q dbtx, chatID, viewerID string) (Chat, error) {
	var (
		chat    Chat
		title   string
		ownerID sql.NullString
	)
	err := q.QueryRowContext(ctx, `
		SELECT id, type, title, owner_id, created_at, updated_at
		FROM chats WHERE id = ? AND deleted_at IS NULL`, chatID,
	).Scan(&chat.ID, &chat.Type, &title, &ownerID, &chat.CreatedAt, &chat.UpdatedAt)
	if errors.Is(err, sql.ErrNoRows) {
		return Chat{}, ErrNotFound
	}
	if err != nil {
		return Chat{}, fmt.Errorf("load chat: %w", err)
	}
	chat.Title = stringPtr(title)
	chat.OwnerID = nullStringPtr(ownerID)

	if _, err := loadMember(ctx, q, chatID, viewerID); err != nil {
		return Chat{}, err
	}

	var pinnedAt sql.NullString
	err = q.QueryRowContext(ctx,
		`SELECT pinned_at FROM chat_pins WHERE chat_id = ? AND user_id = ?`,
		chatID, viewerID).Scan(&pinnedAt)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return Chat{}, fmt.Errorf("load chat pin: %w", err)
	}
	chat.Pinned = pinnedAt.Valid
	chat.PinnedAt = nullStringPtr(pinnedAt)

	if err := q.QueryRowContext(ctx, `
		SELECT last_read_seq FROM chat_members WHERE chat_id = ? AND user_id = ?`,
		chatID, viewerID,
	).Scan(&chat.LastReadSeq); err != nil {
		return Chat{}, fmt.Errorf("load read state: %w", err)
	}

	if err := q.QueryRowContext(ctx, `
		SELECT COUNT(*) FROM messages
		WHERE chat_id = ? AND seq > ? AND deleted_at IS NULL
		  AND COALESCE(sender_id, '') <> ?`,
		chatID, chat.LastReadSeq, viewerID,
	).Scan(&chat.UnreadCount); err != nil {
		return Chat{}, fmt.Errorf("count unread: %w", err)
	}

	if err := loadChatMembers(ctx, q, &chat); err != nil {
		return Chat{}, err
	}

	last, err := latestMessage(ctx, q, chatID)
	if err != nil {
		return Chat{}, err
	}
	chat.LastMessage = last
	if last != nil {
		createdAt := last.CreatedAt
		chat.LastMessageAt = &createdAt
	}

	return chat, nil
}

func loadChatMembers(ctx context.Context, q dbtx, chat *Chat) error {
	rows, err := q.QueryContext(ctx, `
		SELECT m.user_id, m.role, m.last_read_seq, m.joined_at,
		       u.id, u.username, u.full_name, u.role, u.position, u.status, u.last_seen_at
		FROM chat_members m
		JOIN users u ON u.id = m.user_id
		WHERE m.chat_id = ?
		ORDER BY CASE m.role WHEN 'owner' THEN 0 ELSE 1 END,
		         u.full_name COLLATE NOCASE, m.user_id`,
		chat.ID,
	)
	if err != nil {
		return fmt.Errorf("list chat members: %w", err)
	}
	defer rows.Close()

	chat.Members = make([]Member, 0, 4)
	for rows.Next() {
		var (
			member     Member
			user       UserSummary
			position   string
			lastSeenAt sql.NullString
		)
		if err := rows.Scan(
			&member.UserID, &member.Role, &member.LastReadSeq, &member.JoinedAt,
			&user.ID, &user.Username, &user.FullName, &user.Role, &position,
			&user.Status, &lastSeenAt,
		); err != nil {
			return fmt.Errorf("scan chat member: %w", err)
		}
		user.Position = stringPtr(position)
		user.LastSeenAt = nullStringPtr(lastSeenAt)
		member.User = &user
		chat.Members = append(chat.Members, member)
	}
	if err := rows.Err(); err != nil {
		return fmt.Errorf("iterate chat members: %w", err)
	}
	return nil
}

// ---------------------------------------------------------------------------
// Chat creation

// CreateChat creates a direct or group chat. It returns created=false when the
// canonical direct chat already exists (idempotent repeat).
func (s *Service) CreateChat(
	ctx context.Context,
	actorID, chatType, title string,
	memberIDs []string,
) (Chat, []Event, bool, error) {
	chatType = strings.ToLower(strings.TrimSpace(chatType))
	if chatType != "direct" && chatType != "group" {
		return Chat{}, nil, false, validation("type", "допустимо direct или group")
	}

	ids := uniqueStrings(memberIDs)
	directPeer := ""
	if chatType == "direct" {
		if len(ids) != 1 {
			return Chat{}, nil, false, validation("member_ids", "для direct нужен ровно один собеседник")
		}
		if ids[0] == actorID {
			return Chat{}, nil, false, validation("member_ids", "нельзя создать direct-чат с самим собой")
		}
		directPeer = ids[0]
		ids = uniqueStrings(append(ids, actorID))
	} else {
		if len(ids) > 100 {
			return Chat{}, nil, false, validation("member_ids", "не более 100 участников")
		}
		ids = uniqueStrings(append(ids, actorID))
		if len(ids) < 2 {
			return Chat{}, nil, false, validation("member_ids", "для группы нужен хотя бы один участник кроме создателя")
		}
		if len(ids) > 100 {
			return Chat{}, nil, false, validation("member_ids", "не более 100 участников")
		}
		normalized, err := normalizeTitle(title)
		if err != nil {
			return Chat{}, nil, false, err
		}
		title = normalized
	}

	summaries := make(map[string]UserSummary, len(ids))
	for _, userID := range ids {
		if !validUUID(userID) {
			return Chat{}, nil, false, validation("member_ids", "некорректный идентификатор участника")
		}
		user, err := loadUserSummary(ctx, s.db, userID)
		if errors.Is(err, ErrNotFound) {
			return Chat{}, nil, false, validation("member_ids", "участник не найден")
		}
		if err != nil {
			return Chat{}, nil, false, err
		}
		if user.Status != "active" {
			return Chat{}, nil, false, validation("member_ids", "участник отключён")
		}
		summaries[userID] = user
	}

	var directKey any
	if chatType == "direct" {
		directKey = canonicalDirectKey(actorID, directPeer)
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Chat{}, nil, false, fmt.Errorf("begin create chat: %w", err)
	}
	defer tx.Rollback()

	if chatType == "direct" {
		var existingID string
		err := tx.QueryRowContext(ctx,
			`SELECT id FROM chats WHERE direct_key = ? AND deleted_at IS NULL`,
			directKey).Scan(&existingID)
		if err == nil {
			chat, loadErr := loadChat(ctx, tx, existingID, actorID)
			if loadErr != nil {
				return Chat{}, nil, false, loadErr
			}
			if err := commit(tx); err != nil {
				return Chat{}, nil, false, err
			}
			return chat, nil, false, nil
		}
		if !errors.Is(err, sql.ErrNoRows) {
			return Chat{}, nil, false, fmt.Errorf("find direct chat: %w", err)
		}
	}

	ts := now()
	chatID := generateID()
	owner := any(actorID)
	titleValue := ""
	if chatType == "group" {
		titleValue = title
	}
	_, err = tx.ExecContext(ctx, `
		INSERT INTO chats (id, type, title, owner_id, created_at, updated_at, direct_key)
		VALUES (?, ?, ?, ?, ?, ?, ?)`,
		chatID, chatType, titleValue, owner, ts, ts, directKey,
	)
	if err != nil {
		if isUniqueViolation(err) && chatType == "direct" {
			// Lost a race with another server request; return the winner.
			_ = tx.Rollback()
			chat, loadErr := loadChat(ctx, s.db, directChatIDByKey(ctx, s.db, directKey), actorID)
			if loadErr != nil {
				return Chat{}, nil, false, loadErr
			}
			return chat, nil, false, nil
		}
		return Chat{}, nil, false, fmt.Errorf("insert chat: %w", err)
	}

	for _, userID := range ids {
		role := "member"
		if userID == actorID {
			role = "owner"
		}
		if _, err := tx.ExecContext(ctx, `
			INSERT INTO chat_members (chat_id, user_id, role, last_read_seq, muted, joined_at)
			VALUES (?, ?, ?, 0, 0, ?)`, chatID, userID, role, ts,
		); err != nil {
			return Chat{}, nil, false, fmt.Errorf("insert chat member: %w", err)
		}
	}

	chat, err := loadChat(ctx, tx, chatID, actorID)
	if err != nil {
		return Chat{}, nil, false, err
	}
	recipients, err := chatRecipients(ctx, tx, chatID)
	if err != nil {
		return Chat{}, nil, false, err
	}
	events := make([]Event, 0, len(ids))
	createdEvent, err := newEvent(ctx, tx, "chat.created", actorID, chatID, ts,
		map[string]any{"chat": chat}, recipients)
	if err != nil {
		return Chat{}, nil, false, err
	}
	events = append(events, createdEvent)

	if chatType == "group" {
		for _, userID := range ids {
			if userID == actorID {
				continue
			}
			user := summaries[userID]
			evt, err := newEvent(ctx, tx, "chat.member_added", actorID, chatID, ts,
				map[string]any{
					"chat_id":  chatID,
					"user_id":  userID,
					"actor_id": actorID,
					"at":       ts,
					"user":     user,
				}, recipients)
			if err != nil {
				return Chat{}, nil, false, err
			}
			events = append(events, evt)
		}
	}
	if err := commit(tx); err != nil {
		return Chat{}, nil, false, err
	}
	return chat, events, true, nil
}

func canonicalDirectKey(first, second string) string {
	if first > second {
		first, second = second, first
	}
	return first + "|" + second
}

func directChatIDByKey(ctx context.Context, q dbtx, key any) string {
	var chatID string
	_ = q.QueryRowContext(ctx,
		`SELECT id FROM chats WHERE direct_key = ? AND deleted_at IS NULL`, key).Scan(&chatID)
	return chatID
}

// EnsureSavedChat returns the user's personal saved chat, creating it on first
// use. The chat is a normal chat with a single owner member; files in it are not
// protected from retention cleanup (see docs/03).
func (s *Service) EnsureSavedChat(ctx context.Context, userID string) (Chat, []Event, error) {
	var existingID string
	err := s.db.QueryRowContext(ctx, `
		SELECT id FROM chats
		WHERE type = 'saved' AND owner_id = ? AND deleted_at IS NULL`, userID,
	).Scan(&existingID)
	if err == nil {
		chat, err := loadChat(ctx, s.db, existingID, userID)
		return chat, nil, err
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return Chat{}, nil, fmt.Errorf("find saved chat: %w", err)
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Chat{}, nil, fmt.Errorf("begin saved chat: %w", err)
	}
	defer tx.Rollback()

	// Re-check inside the write transaction to narrow the create race.
	err = tx.QueryRowContext(ctx, `
		SELECT id FROM chats
		WHERE type = 'saved' AND owner_id = ? AND deleted_at IS NULL`, userID,
	).Scan(&existingID)
	if err == nil {
		chat, loadErr := loadChat(ctx, tx, existingID, userID)
		if loadErr != nil {
			return Chat{}, nil, loadErr
		}
		if err := commit(tx); err != nil {
			return Chat{}, nil, err
		}
		return chat, nil, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return Chat{}, nil, fmt.Errorf("re-check saved chat: %w", err)
	}

	ts := now()
	chatID := generateID()
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO chats (id, type, title, owner_id, created_at, updated_at)
		VALUES (?, 'saved', 'Избранное', ?, ?, ?)`, chatID, userID, ts, ts,
	); err != nil {
		if isUniqueViolation(err) {
			_ = tx.Rollback()
			var winnerID string
			if scanErr := s.db.QueryRowContext(ctx, `
				SELECT id FROM chats
				WHERE type = 'saved' AND owner_id = ? AND deleted_at IS NULL`, userID,
			).Scan(&winnerID); scanErr != nil {
				return Chat{}, nil, fmt.Errorf("find raced saved chat: %w", scanErr)
			}
			chat, loadErr := loadChat(ctx, s.db, winnerID, userID)
			return chat, nil, loadErr
		}
		return Chat{}, nil, fmt.Errorf("insert saved chat: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO chat_members (chat_id, user_id, role, last_read_seq, muted, joined_at)
		VALUES (?, ?, 'owner', 0, 0, ?)`, chatID, userID, ts,
	); err != nil {
		return Chat{}, nil, fmt.Errorf("insert saved chat member: %w", err)
	}

	chat, err := loadChat(ctx, tx, chatID, userID)
	if err != nil {
		return Chat{}, nil, err
	}
	event, err := newEvent(ctx, tx, "chat.created", userID, chatID, ts,
		map[string]any{"chat": chat}, []string{userID})
	if err != nil {
		return Chat{}, nil, err
	}
	if err := commit(tx); err != nil {
		return Chat{}, nil, err
	}
	return chat, []Event{event}, nil
}

// ListChats returns the user's chats: pinned first (latest pin on top), then by
// last message time. It also auto-creates the personal saved chat.
func (s *Service) ListChats(ctx context.Context, userID string, limit, offset int) (ChatPage, []Event, error) {
	limit = normalizeLimit(limit, DefaultPageSize, MaxPageSize)
	if offset < 0 {
		offset = 0
	}
	_, events, err := s.EnsureSavedChat(ctx, userID)
	if err != nil {
		return ChatPage{}, nil, err
	}

	rows, err := s.db.QueryContext(ctx, `
		SELECT c.id
		FROM chat_members m
		JOIN chats c ON c.id = m.chat_id
		LEFT JOIN chat_pins p ON p.chat_id = c.id AND p.user_id = m.user_id
		WHERE m.user_id = ? AND c.deleted_at IS NULL
		ORDER BY CASE WHEN p.chat_id IS NULL THEN 1 ELSE 0 END,
		         p.pinned_at DESC,
		         COALESCE((SELECT MAX(msg.created_at) FROM messages msg WHERE msg.chat_id = c.id),
		                  c.updated_at) DESC,
		         c.id
		LIMIT ? OFFSET ?`,
		userID, limit+1, offset,
	)
	if err != nil {
		return ChatPage{}, nil, fmt.Errorf("list chats: %w", err)
	}
	ids := make([]string, 0, limit+1)
	for rows.Next() {
		var chatID string
		if err := rows.Scan(&chatID); err != nil {
			rows.Close()
			return ChatPage{}, nil, fmt.Errorf("scan chat id: %w", err)
		}
		ids = append(ids, chatID)
	}
	if err := rows.Close(); err != nil {
		return ChatPage{}, nil, fmt.Errorf("close chat ids: %w", err)
	}
	if err := rows.Err(); err != nil {
		return ChatPage{}, nil, fmt.Errorf("iterate chat ids: %w", err)
	}

	page := ChatPage{Items: make([]Chat, 0, limit)}
	if len(ids) > limit {
		ids = ids[:limit]
		page.HasMore = true
	}
	for _, chatID := range ids {
		chat, err := loadChat(ctx, s.db, chatID, userID)
		if err != nil {
			return ChatPage{}, nil, err
		}
		page.Items = append(page.Items, chat)
	}
	if page.HasMore {
		next := strconv.Itoa(offset + len(page.Items))
		page.NextCursor = &next
	}
	return page, events, nil
}

// GetChat returns one chat if the user is a member.
func (s *Service) GetChat(ctx context.Context, userID, chatID string) (Chat, error) {
	return loadChat(ctx, s.db, chatID, userID)
}

// ---------------------------------------------------------------------------
// Personal pins

// PinChat pins a chat for the user. Repeating is idempotent; at most 20 chats
// can be pinned per user. Position is a newest-first rank (1 is the top).
func (s *Service) PinChat(ctx context.Context, userID, chatID string) (ChatPin, []Event, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return ChatPin{}, nil, fmt.Errorf("begin pin: %w", err)
	}
	defer tx.Rollback()

	if _, err := loadMember(ctx, tx, chatID, userID); err != nil {
		return ChatPin{}, nil, err
	}

	var pinnedAt string
	err = tx.QueryRowContext(ctx,
		`SELECT pinned_at FROM chat_pins WHERE user_id = ? AND chat_id = ?`,
		userID, chatID).Scan(&pinnedAt)
	if err == nil {
		pin := ChatPin{ChatID: chatID, UserID: userID, PinnedAt: pinnedAt, Position: 1}
		if err := commit(tx); err != nil {
			return ChatPin{}, nil, err
		}
		return pin, nil, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return ChatPin{}, nil, fmt.Errorf("find pin: %w", err)
	}

	ts := now()
	result, err := tx.ExecContext(ctx, `
		INSERT INTO chat_pins (user_id, chat_id, pinned_at)
		SELECT ?, ?, ?
		WHERE (SELECT COUNT(*) FROM chat_pins WHERE user_id = ?) < ?`,
		userID, chatID, ts, userID, MaxPinnedChats,
	)
	if err != nil {
		return ChatPin{}, nil, fmt.Errorf("insert pin: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return ChatPin{}, nil, fmt.Errorf("pin rows affected: %w", err)
	}
	if affected == 0 {
		return ChatPin{}, nil, ErrPinLimit
	}
	event, err := newEvent(ctx, tx, "chat.pinned", userID, chatID, ts,
		map[string]any{
			"chat_id":   chatID,
			"user_id":   userID,
			"pinned_at": ts,
			"position":  1,
		}, []string{userID})
	if err != nil {
		return ChatPin{}, nil, err
	}
	if err := commit(tx); err != nil {
		return ChatPin{}, nil, err
	}
	return ChatPin{ChatID: chatID, UserID: userID, PinnedAt: ts, Position: 1}, []Event{event}, nil
}

// UnpinChat removes a personal pin. It is idempotent: an absent pin is not an
// error and produces no event.
func (s *Service) UnpinChat(ctx context.Context, userID, chatID string) ([]Event, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, fmt.Errorf("begin unpin: %w", err)
	}
	defer tx.Rollback()

	if _, err := loadMember(ctx, tx, chatID, userID); err != nil {
		return nil, err
	}
	result, err := tx.ExecContext(ctx,
		`DELETE FROM chat_pins WHERE user_id = ? AND chat_id = ?`, userID, chatID)
	if err != nil {
		return nil, fmt.Errorf("delete pin: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return nil, fmt.Errorf("unpin rows affected: %w", err)
	}
	if affected == 0 {
		if err := commit(tx); err != nil {
			return nil, err
		}
		return nil, nil
	}
	ts := now()
	event, err := newEvent(ctx, tx, "chat.unpinned", userID, chatID, ts,
		map[string]any{"chat_id": chatID, "user_id": userID}, []string{userID})
	if err != nil {
		return nil, err
	}
	if err := commit(tx); err != nil {
		return nil, err
	}
	return []Event{event}, nil
}

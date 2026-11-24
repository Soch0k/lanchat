// Package chat implements the v2 text chat model: direct/group/saved chats,
// messages, read receipts, personal pins, tasks with chat cards, and the
// persistent event stream used by /sync and the WebSocket endpoint.
//
// Every mutating operation writes its event rows in the same SQLite
// transaction as the chat/message change. Callers broadcast the returned
// events only after the transaction has been committed.
package chat

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"sort"
	"strings"
	"unicode/utf8"

	"lanchat/server/internal/id"
	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
)

// Maximum sizes from protocol/openapi.yaml.
const (
	MaxChatTitleRunes = 200
	MaxMessageRunes   = 10000
	MaxPinnedChats    = 20
	DefaultPageSize   = 50
	MaxPageSize       = 100
	DefaultSyncLimit  = 500
	MaxSyncLimit      = 500
)

var (
	// ErrNotFound means the chat/message does not exist (or is deleted).
	ErrNotFound = errors.New("chat: not found")
	// ErrForbidden means the chat/message exists but the caller is not a
	// member/author allowed to perform the operation (IDOR protection).
	ErrForbidden = errors.New("chat: forbidden")
	// ErrConflict is a generic state conflict (for example editing a
	// tombstone).
	ErrConflict = errors.New("chat: conflict")
	// ErrIdempotencyMismatch is returned when client_msg_id is reused with
	// different content.
	ErrIdempotencyMismatch = errors.New("chat: idempotency mismatch")
	// ErrPinLimit is returned when the personal 20-pin limit is reached.
	ErrPinLimit = errors.New("chat: pin limit reached")
	// ErrSnapshotRequired asks the client to fetch /snapshot before /sync.
	ErrSnapshotRequired = errors.New("chat: snapshot required")
)

// ValidationError carries per-field validation messages in the same shape as
// the REST error envelope.
type ValidationError struct {
	Fields map[string]string
}

func (e *ValidationError) Error() string {
	return "chat: validation"
}

// SnapshotRequiredError contains the details required by the SNAPSHOT_REQUIRED
// error response.
type SnapshotRequiredError struct {
	CurrentSeq      int64
	MinAvailableSeq int64
	ServerEpoch     string
}

func (e *SnapshotRequiredError) Error() string {
	return "chat: snapshot required"
}

func (e *SnapshotRequiredError) Unwrap() error {
	return ErrSnapshotRequired
}

// Service owns chat persistence and event writes.
type Service struct {
	db *sql.DB
}

// NewService constructs a chat service on top of an opened SQLite database.
func NewService(database *sql.DB) *Service {
	return &Service{db: database}
}

// dbtx is implemented by both *sql.DB and *sql.Tx.
type dbtx interface {
	ExecContext(ctx context.Context, query string, args ...any) (sql.Result, error)
	QueryContext(ctx context.Context, query string, args ...any) (*sql.Rows, error)
	QueryRowContext(ctx context.Context, query string, args ...any) *sql.Row
}

type scanner interface {
	Scan(dest ...any) error
}

// UserSummary is the public brief user shape embedded in chats and events.
type UserSummary struct {
	ID         string  `json:"id"`
	Username   string  `json:"username"`
	FullName   string  `json:"full_name"`
	Position   *string `json:"position"`
	Role       string  `json:"role"`
	Status     string  `json:"status"`
	LastSeenAt *string `json:"last_seen_at"`
}

// Member is a chat participant as seen by API clients.
type Member struct {
	UserID      string       `json:"user_id"`
	Role        string       `json:"role"`
	JoinedAt    string       `json:"joined_at"`
	LastReadSeq int64        `json:"last_read_seq"`
	MutedUntil  *string      `json:"muted_until"`
	User        *UserSummary `json:"user,omitempty"`
}

// Chat is a chat plus the requesting user's view state (unread/pin).
type Chat struct {
	ID            string   `json:"id"`
	Type          string   `json:"type"`
	Title         *string  `json:"title"`
	OwnerID       *string  `json:"owner_id"`
	Members       []Member `json:"members"`
	LastMessage   *Message `json:"last_message"`
	LastMessageAt *string  `json:"last_message_at"`
	UnreadCount   int64    `json:"unread_count"`
	LastReadSeq   int64    `json:"last_read_seq"`
	Pinned        bool     `json:"pinned"`
	PinnedAt      *string  `json:"pinned_at"`
	CreatedAt     string   `json:"created_at"`
	UpdatedAt     string   `json:"updated_at"`
}

// ChatPage is a cursor page of chats.
type ChatPage struct {
	Items      []Chat  `json:"items"`
	HasMore    bool    `json:"has_more"`
	NextCursor *string `json:"next_cursor"`
}

// Attachment is the public file metadata embedded in messages. The storage
// package owns the JSON shape; blob IDs never leave the server.
type Attachment = storage.Attachment

// Message is the wire representation of a message. Tombstones have an empty
// text (null) and deleted_at set.
type Message struct {
	ID                     string       `json:"id"`
	ChatID                 string       `json:"chat_id"`
	Seq                    int64        `json:"seq"`
	SenderID               *string      `json:"sender_id"`
	Type                   string       `json:"type"`
	Text                   *string      `json:"text"`
	ReplyToID              *string      `json:"reply_to_id"`
	Attachments            []Attachment `json:"attachments"`
	TaskID                 *string      `json:"task_id"`
	ClientMsgID            *string      `json:"client_msg_id,omitempty"`
	CreatedAt              string       `json:"created_at"`
	EditedAt               *string      `json:"edited_at"`
	DeletedAt              *string      `json:"deleted_at"`
	DeletedBy              *string      `json:"deleted_by"`
	ForwardedFromMessageID *string      `json:"forwarded_from_message_id"`
}

// MessagePage is a cursor page of messages, newest first.
type MessagePage struct {
	Items      []Message `json:"items"`
	HasMore    bool      `json:"has_more"`
	NextCursor *string   `json:"next_cursor"`
}

// ChatPin is the response of POST /chats/{id}/pin.
type ChatPin struct {
	ChatID   string `json:"chat_id"`
	UserID   string `json:"user_id"`
	PinnedAt string `json:"pinned_at"`
	Position int    `json:"position"`
}

// ReadReceipt is returned by read endpoints.
type ReadReceipt struct {
	ChatID      string `json:"chat_id"`
	UserID      string `json:"user_id"`
	LastReadSeq int64  `json:"last_read_seq"`
	ReadAt      string `json:"read_at"`
}

// Event is a persisted event row. Data is the exact data_json payload.
// ChatID and Recipients are internal routing fields and are not serialised
// (the /sync EventEnvelope contract is {seq,type,ts,data}).
type Event struct {
	Seq        int64           `json:"seq"`
	Type       string          `json:"type"`
	TS         string          `json:"ts"`
	Data       json.RawMessage `json:"data"`
	ChatID     string          `json:"-"`
	Recipients []string        `json:"-"`
}

// SyncResult is the /sync response.
type SyncResult struct {
	Events      []Event `json:"events"`
	NextSeq     int64   `json:"next_seq"`
	HasMore     bool    `json:"has_more"`
	ServerEpoch string  `json:"server_epoch"`
	SnapshotSeq *int64  `json:"snapshot_seq"`
	ServerTime  string  `json:"server_time"`
}

// SnapshotResult is the /snapshot response.
type SnapshotResult struct {
	SnapshotSeq         int64         `json:"snapshot_seq"`
	ServerEpoch         string        `json:"server_epoch"`
	ServerTime          string        `json:"server_time"`
	Users               []UserSummary `json:"users"`
	Chats               []Chat        `json:"chats"`
	Tasks               []Task        `json:"tasks"`
	Messages            []Message     `json:"messages"`
	MessageLimitPerChat int           `json:"message_limit_per_chat"`
}

// CurrentSeq returns the latest persistent event seq.
func (s *Service) CurrentSeq(ctx context.Context) (int64, error) {
	var seq int64
	if err := s.db.QueryRowContext(ctx,
		`SELECT COALESCE(MAX(seq), 0) FROM events`).Scan(&seq); err != nil {
		return 0, fmt.Errorf("read current seq: %w", err)
	}
	return seq, nil
}

// ServerEpoch returns the settings server epoch.
func (s *Service) ServerEpoch(ctx context.Context) (string, error) {
	var epoch string
	if err := s.db.QueryRowContext(ctx,
		`SELECT server_epoch FROM settings WHERE id = 1`).Scan(&epoch); err != nil {
		return "", fmt.Errorf("read server epoch: %w", err)
	}
	return epoch, nil
}

// ---------------------------------------------------------------------------
// Validation / conversion helpers

func validUUID(value string) bool {
	if len(value) != 36 {
		return false
	}
	for i := 0; i < len(value); i++ {
		ch := value[i]
		switch i {
		case 8, 13, 18, 23:
			if ch != '-' {
				return false
			}
		default:
			if (ch < '0' || ch > '9') && (ch < 'a' || ch > 'f') && (ch < 'A' || ch > 'F') {
				return false
			}
		}
	}
	return true
}

func validation(field, message string) error {
	return &ValidationError{Fields: map[string]string{field: message}}
}

func stringPtr(value string) *string {
	if value == "" {
		return nil
	}
	copied := value
	return &copied
}

func nullStringPtr(value sql.NullString) *string {
	if !value.Valid {
		return nil
	}
	copied := value.String
	return &copied
}

func nullInt64(value sql.NullInt64) int64 {
	if value.Valid {
		return value.Int64
	}
	return 0
}

func isUniqueViolation(err error) bool {
	return err != nil && strings.Contains(strings.ToLower(err.Error()), "unique constraint failed")
}

func normalizeTitle(value string) (string, error) {
	value = strings.TrimSpace(value)
	if value == "" {
		return "", validation("title", "название группы обязательно")
	}
	if utf8.RuneCountInString(value) > MaxChatTitleRunes {
		return "", validation("title", "название не должно превышать 200 символов")
	}
	return value, nil
}

func normalizeText(value string) (string, error) {
	value = strings.TrimSpace(value)
	if value == "" {
		return "", validation("text", "текст сообщения обязателен")
	}
	if utf8.RuneCountInString(value) > MaxMessageRunes {
		return "", validation("text", "текст не должен превышать 10000 символов")
	}
	return value, nil
}

// ---------------------------------------------------------------------------
// Users / membership

const userSummaryColumns = `u.id, u.username, u.full_name, u.role, u.position,
	u.status, u.last_seen_at`

func scanUserSummary(row scanner) (UserSummary, error) {
	var (
		user       UserSummary
		position   string
		lastSeenAt sql.NullString
	)
	if err := row.Scan(&user.ID, &user.Username, &user.FullName, &user.Role,
		&position, &user.Status, &lastSeenAt); err != nil {
		return UserSummary{}, err
	}
	user.Position = stringPtr(position)
	user.LastSeenAt = nullStringPtr(lastSeenAt)
	return user, nil
}

func loadUserSummary(ctx context.Context, q dbtx, userID string) (UserSummary, error) {
	user, err := scanUserSummary(q.QueryRowContext(ctx,
		`SELECT `+userSummaryColumns+` FROM users u WHERE u.id = ?`, userID))
	if errors.Is(err, sql.ErrNoRows) {
		return UserSummary{}, ErrNotFound
	}
	if err != nil {
		return UserSummary{}, fmt.Errorf("load user summary: %w", err)
	}
	return user, nil
}

func loadMember(ctx context.Context, q dbtx, chatID, userID string) (Member, error) {
	var member Member
	var muted int
	err := q.QueryRowContext(ctx, `
		SELECT chat_id, user_id, role, last_read_seq, muted, joined_at
		FROM chat_members WHERE chat_id = ? AND user_id = ?`,
		chatID, userID,
	).Scan(&chatID, &member.UserID, &member.Role, &member.LastReadSeq, &muted, &member.JoinedAt)
	if errors.Is(err, sql.ErrNoRows) {
		var exists int
		err := q.QueryRowContext(ctx,
			`SELECT 1 FROM chats WHERE id = ? AND deleted_at IS NULL`, chatID).Scan(&exists)
		if errors.Is(err, sql.ErrNoRows) {
			return Member{}, ErrNotFound
		}
		if err != nil {
			return Member{}, fmt.Errorf("check chat: %w", err)
		}
		return Member{}, ErrForbidden
	}
	if err != nil {
		return Member{}, fmt.Errorf("load membership: %w", err)
	}
	return member, nil
}

func chatRecipients(ctx context.Context, q dbtx, chatID string) ([]string, error) {
	rows, err := q.QueryContext(ctx,
		`SELECT user_id FROM chat_members WHERE chat_id = ? ORDER BY user_id`, chatID)
	if err != nil {
		return nil, fmt.Errorf("list recipients: %w", err)
	}
	defer rows.Close()
	recipients := make([]string, 0, 4)
	for rows.Next() {
		var userID string
		if err := rows.Scan(&userID); err != nil {
			return nil, fmt.Errorf("scan recipient: %w", err)
		}
		recipients = append(recipients, userID)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate recipients: %w", err)
	}
	return recipients, nil
}

func uniqueStrings(values []string) []string {
	seen := make(map[string]bool, len(values))
	out := make([]string, 0, len(values))
	for _, value := range values {
		if value == "" || seen[value] {
			continue
		}
		seen[value] = true
		out = append(out, value)
	}
	sort.Strings(out)
	return out
}

// ---------------------------------------------------------------------------
// Event helpers

func insertEvent(ctx context.Context, tx *sql.Tx, eventType, actorID, chatID, ts string) (int64, error) {
	var actor any
	if actorID != "" {
		actor = actorID
	}
	var chat any
	if chatID != "" {
		chat = chatID
	}
	result, err := tx.ExecContext(ctx, `
		INSERT INTO events (type, ts, actor_id, chat_id, data_json)
		VALUES (?, ?, ?, ?, '{}')`,
		eventType, ts, actor, chat,
	)
	if err != nil {
		return 0, fmt.Errorf("insert event %s: %w", eventType, err)
	}
	seq, err := result.LastInsertId()
	if err != nil {
		return 0, fmt.Errorf("event seq: %w", err)
	}
	return seq, nil
}

func setEventData(ctx context.Context, tx *sql.Tx, seq int64, data any) error {
	raw, err := json.Marshal(data)
	if err != nil {
		return fmt.Errorf("marshal event data: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE events SET data_json = ? WHERE seq = ?`, string(raw), seq); err != nil {
		return fmt.Errorf("update event data: %w", err)
	}
	return nil
}

func makeEvent(seq int64, eventType, ts, chatID string, data any, recipients []string) (Event, error) {
	raw, err := json.Marshal(data)
	if err != nil {
		return Event{}, fmt.Errorf("marshal %s: %w", eventType, err)
	}
	return Event{
		Seq:        seq,
		Type:       eventType,
		TS:         ts,
		Data:       raw,
		ChatID:     chatID,
		Recipients: recipients,
	}, nil
}

func newEvent(ctx context.Context, tx *sql.Tx, eventType, actorID, chatID, ts string, data any, recipients []string) (Event, error) {
	seq, err := insertEvent(ctx, tx, eventType, actorID, chatID, ts)
	if err != nil {
		return Event{}, err
	}
	if err := setEventData(ctx, tx, seq, data); err != nil {
		return Event{}, err
	}
	return makeEvent(seq, eventType, ts, chatID, data, recipients)
}

// ---------------------------------------------------------------------------
// Message conversion

const messageColumns = `id, chat_id, COALESCE(seq, 0), sender_id, kind, task_id, text,
	reply_to_id, client_msg_id, created_at, edited_at, deleted_at, deleted_by`

func scanMessage(row scanner) (Message, error) {
	var (
		msg       Message
		sender    sql.NullString
		taskID    sql.NullString
		text      sql.NullString
		replyTo   sql.NullString
		clientID  sql.NullString
		editedAt  sql.NullString
		deletedAt sql.NullString
		deletedBy sql.NullString
	)
	if err := row.Scan(&msg.ID, &msg.ChatID, &msg.Seq, &sender, &msg.Type,
		&taskID, &text, &replyTo, &clientID, &msg.CreatedAt, &editedAt, &deletedAt,
		&deletedBy); err != nil {
		return Message{}, err
	}
	msg.TaskID = nullStringPtr(taskID)
	msg.SenderID = nullStringPtr(sender)
	msg.ReplyToID = nullStringPtr(replyTo)
	msg.ClientMsgID = nullStringPtr(clientID)
	msg.EditedAt = nullStringPtr(editedAt)
	msg.DeletedAt = nullStringPtr(deletedAt)
	msg.DeletedBy = nullStringPtr(deletedBy)
	if deletedAt.Valid || msg.Type == "task" {
		msg.Text = nil
	} else {
		msg.Text = nullStringPtr(text)
	}
	msg.Attachments = make([]Attachment, 0)
	return msg, nil
}

func loadMessage(ctx context.Context, q dbtx, messageID string) (Message, error) {
	msg, err := scanMessage(q.QueryRowContext(ctx,
		`SELECT `+messageColumns+` FROM messages WHERE id = ?`, messageID))
	if errors.Is(err, sql.ErrNoRows) {
		return Message{}, ErrNotFound
	}
	if err != nil {
		return Message{}, fmt.Errorf("load message: %w", err)
	}
	if err := attachToMessages(ctx, q, []*Message{&msg}); err != nil {
		return Message{}, err
	}
	return msg, nil
}

func attachToMessages(ctx context.Context, q dbtx, messages []*Message) error {
	if len(messages) == 0 {
		return nil
	}
	ids := make([]string, 0, len(messages))
	for _, msg := range messages {
		if msg != nil {
			ids = append(ids, msg.ID)
		}
	}
	attachments, err := storage.LoadAttachments(ctx, q, ids)
	if err != nil {
		return fmt.Errorf("load message attachments: %w", err)
	}
	for _, msg := range messages {
		if msg == nil {
			continue
		}
		items := attachments[msg.ID]
		if items == nil {
			items = []Attachment{}
		}
		msg.Attachments = items
	}
	return nil
}

func latestMessage(ctx context.Context, q dbtx, chatID string) (*Message, error) {
	msg, err := scanMessage(q.QueryRowContext(ctx, `
		SELECT `+messageColumns+` FROM messages
		WHERE chat_id = ?
		ORDER BY COALESCE(seq, 0) DESC, created_at DESC, id DESC
		LIMIT 1`, chatID))
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	if err != nil {
		return nil, fmt.Errorf("load last message: %w", err)
	}
	if err := attachToMessages(ctx, q, []*Message{&msg}); err != nil {
		return nil, err
	}
	return &msg, nil
}

func listMessages(ctx context.Context, q dbtx, chatID, beforeID string, limit int) (MessagePage, error) {
	if limit <= 0 {
		return MessagePage{Items: make([]Message, 0), NextCursor: nil}, nil
	}
	page := MessagePage{Items: make([]Message, 0, limit), NextCursor: nil}
	query := `SELECT ` + messageColumns + ` FROM messages WHERE chat_id = ?`
	args := []any{chatID}
	if beforeID != "" {
		var createdAt string
		err := q.QueryRowContext(ctx,
			`SELECT created_at FROM messages WHERE id = ? AND chat_id = ?`,
			beforeID, chatID).Scan(&createdAt)
		if errors.Is(err, sql.ErrNoRows) {
			return MessagePage{}, validation("before", "сообщение before не найдено в этом чате")
		}
		if err != nil {
			return MessagePage{}, fmt.Errorf("load before message: %w", err)
		}
		query += ` AND (created_at < ? OR (created_at = ? AND id < ?))`
		args = append(args, createdAt, createdAt, beforeID)
	}
	query += ` ORDER BY created_at DESC, id DESC LIMIT ?`
	args = append(args, limit+1)

	rows, err := q.QueryContext(ctx, query, args...)
	if err != nil {
		return MessagePage{}, fmt.Errorf("list messages: %w", err)
	}
	defer rows.Close()
	for rows.Next() {
		msg, err := scanMessage(rows)
		if err != nil {
			return MessagePage{}, fmt.Errorf("scan message: %w", err)
		}
		page.Items = append(page.Items, msg)
	}
	if err := rows.Err(); err != nil {
		return MessagePage{}, fmt.Errorf("iterate messages: %w", err)
	}
	pointers := make([]*Message, len(page.Items))
	for i := range page.Items {
		pointers[i] = &page.Items[i]
	}
	if err := attachToMessages(ctx, q, pointers); err != nil {
		return MessagePage{}, err
	}
	if len(page.Items) > limit {
		page.Items = page.Items[:limit]
		page.HasMore = true
	}
	if len(page.Items) > 0 {
		cursor := page.Items[len(page.Items)-1].ID
		page.NextCursor = &cursor
	}
	return page, nil
}

func normalizeLimit(limit, fallback, max int) int {
	if limit <= 0 {
		return fallback
	}
	if limit > max {
		return max
	}
	return limit
}

// ---------------------------------------------------------------------------
// Small shared transaction helpers

func commit(tx *sql.Tx) error {
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit chat transaction: %w", err)
	}
	return nil
}

// now is isolated so tests could eventually freeze it if needed.
func now() string { return store.Now() }

// generateID is isolated for readability of call sites.
func generateID() string { return id.New() }

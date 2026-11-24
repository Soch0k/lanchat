// Package store contains SQLite persistence for users, sessions, settings and
// audit records. Chats/files/tasks tables exist in schema v1 but their
// repositories are added in later workstreams.
package store

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"strings"
	"sync"
	"time"

	"lanchat/server/internal/id"
)

// TimeLayout is a fixed-width UTC timestamp format. Fixed width keeps SQLite
// text comparisons (for example expires_at > ?) lexicographically correct.
const TimeLayout = "2006-01-02T15:04:05.000000Z"

var (
	ErrNotFound     = errors.New("not found")
	ErrConflict     = errors.New("conflict")
	ErrLastAdmin    = errors.New("cannot remove the last active administrator")
	ErrAdminExists  = errors.New("an administrator already exists")
	ErrInvalidInput = errors.New("invalid input")
)

// Now returns the current UTC time in the storage layout.
func Now() string {
	return time.Now().UTC().Format(TimeLayout)
}

// FormatTime formats a timestamp for storage.
func FormatTime(t time.Time) string {
	return t.UTC().Format(TimeLayout)
}

// ParseTime accepts both the fixed storage layout and RFC3339 variants
// (migrations use SQLite's millisecond format in a couple of defaults).
func ParseTime(raw string) (time.Time, error) {
	for _, layout := range []string{TimeLayout, time.RFC3339Nano, time.RFC3339} {
		if t, err := time.Parse(layout, raw); err == nil {
			return t, nil
		}
	}
	return time.Time{}, fmt.Errorf("parse timestamp %q", raw)
}

// Store is the persistence layer.
type Store struct {
	db *sql.DB

	// SQLite is a single-writer database and the server runs as a single
	// process. This mutex serialises first-admin creation and admin updates so
	// that two concurrent requests cannot remove the last active admin.
	adminMu sync.Mutex
}

func New(database *sql.DB) *Store {
	return &Store{db: database}
}

// DB exposes the underlying handle for health checks and transactions owned by
// callers.
func (s *Store) DB() *sql.DB {
	return s.db
}

// Ping checks database availability.
func (s *Store) Ping(ctx context.Context) error {
	return s.db.PingContext(ctx)
}

// User is the full server-side user record. PasswordHash is never serialised
// by the API layer.
type User struct {
	ID                 string
	Username           string
	PasswordHash       string
	FullName           string
	Position           string
	Workplace          string
	Department         string
	Role               string
	Status             string
	ManagerID          *string
	RDPHost            string
	RDPPort            int
	RDPEnabled         bool
	Hostname           string
	LastIP             string
	Phone              string
	Email              string
	Notes              string
	MustChangePassword bool
	LastSeenAt         *string
	LastLoginAt        *string
	PasswordChangedAt  *string
	CreatedAt          string
	UpdatedAt          string
}

const userColumns = `id, username, password_hash, full_name, position, workplace,
	department, role, status, manager_id, rdp_host, rdp_port, rdp_enabled,
	hostname, last_ip, phone, email, notes, must_change_password, last_seen_at,
	last_login_at, password_changed_at, created_at, updated_at`

type scanner interface {
	Scan(dest ...any) error
}

func scanUser(row scanner) (User, error) {
	var (
		u           User
		managerID   sql.NullString
		rdpEnabled  int
		mustChange  int
		lastSeen    sql.NullString
		lastLogin   sql.NullString
		pwChangedAt sql.NullString
	)
	err := row.Scan(
		&u.ID, &u.Username, &u.PasswordHash, &u.FullName, &u.Position,
		&u.Workplace, &u.Department, &u.Role, &u.Status, &managerID,
		&u.RDPHost, &u.RDPPort, &rdpEnabled, &u.Hostname, &u.LastIP,
		&u.Phone, &u.Email, &u.Notes, &mustChange, &lastSeen, &lastLogin,
		&pwChangedAt, &u.CreatedAt, &u.UpdatedAt,
	)
	if err != nil {
		return User{}, err
	}
	if managerID.Valid {
		value := managerID.String
		u.ManagerID = &value
	}
	u.RDPEnabled = rdpEnabled != 0
	u.MustChangePassword = mustChange != 0
	if lastSeen.Valid {
		value := lastSeen.String
		u.LastSeenAt = &value
	}
	if lastLogin.Valid {
		value := lastLogin.String
		u.LastLoginAt = &value
	}
	if pwChangedAt.Valid {
		value := pwChangedAt.String
		u.PasswordChangedAt = &value
	}
	return u, nil
}

func nullableString(value *string) any {
	if value == nil {
		return nil
	}
	return *value
}

func boolInt(value bool) int {
	if value {
		return 1
	}
	return 0
}

// AuditEntry describes a security-relevant action. Details must never contain
// passwords, password hashes, bearer tokens or refresh tokens.
type AuditEntry struct {
	ID         string
	ActorID    string
	Action     string
	TargetType string
	TargetID   string
	IP         string
	RequestID  string
	Details    map[string]any
	CreatedAt  string
}

// AuditRecord is a row returned by the audit query.
type AuditRecord struct {
	ID            string          `json:"id"`
	ActorID       *string         `json:"actor_id"`
	ActorUsername *string         `json:"actor_username,omitempty"`
	Action        string          `json:"action"`
	TargetType    string          `json:"target_type"`
	TargetID      string          `json:"target_id"`
	IP            string          `json:"ip"`
	RequestID     string          `json:"request_id"`
	Details       json.RawMessage `json:"details"`
	CreatedAt     string          `json:"created_at"`
}

type execer interface {
	ExecContext(ctx context.Context, query string, args ...any) (sql.Result, error)
}

func insertAudit(ctx context.Context, q execer, entry AuditEntry) error {
	if entry.ID == "" {
		entry.ID = id.New()
	}
	if entry.CreatedAt == "" {
		entry.CreatedAt = Now()
	}
	details := entry.Details
	if details == nil {
		details = map[string]any{}
	}
	raw, err := json.Marshal(details)
	if err != nil {
		return fmt.Errorf("marshal audit details: %w", err)
	}
	var actor any
	if entry.ActorID != "" {
		actor = entry.ActorID
	}
	_, err = q.ExecContext(ctx, `
		INSERT INTO audit_log
			(id, actor_id, action, target_type, target_id, ip, request_id, details_json, created_at)
		VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`,
		entry.ID, actor, entry.Action, entry.TargetType, entry.TargetID,
		entry.IP, entry.RequestID, string(raw), entry.CreatedAt,
	)
	if err != nil {
		return fmt.Errorf("insert audit log: %w", err)
	}
	return nil
}

// Audit writes a standalone audit entry (for example a failed login).
func (s *Store) Audit(ctx context.Context, entry AuditEntry) error {
	return insertAudit(ctx, s.db, entry)
}

// DeleteAuditBefore removes audit rows created strictly before the supplied
// fixed-width timestamp. It is used by the configurable retention job and
// intentionally removes every action category, including security events.
func (s *Store) DeleteAuditBefore(ctx context.Context, before string) (int64, error) {
	result, err := s.db.ExecContext(ctx,
		`DELETE FROM audit_log WHERE created_at < ?`, before)
	if err != nil {
		return 0, fmt.Errorf("delete audit before %q: %w", before, err)
	}
	deleted, err := result.RowsAffected()
	if err != nil {
		return 0, fmt.Errorf("delete audit rows affected: %w", err)
	}
	return deleted, nil
}

// AuditFilter controls audit log listing.
type AuditFilter struct {
	Limit   int
	Offset  int
	Action  string
	ActorID string
}

// ListAudit returns audit entries, newest first.
func (s *Store) ListAudit(ctx context.Context, filter AuditFilter) ([]AuditRecord, error) {
	if filter.Limit <= 0 {
		filter.Limit = 100
	}
	if filter.Limit > 500 {
		filter.Limit = 500
	}
	if filter.Offset < 0 {
		filter.Offset = 0
	}

	var (
		where []string
		args  []any
	)
	if filter.Action != "" {
		where = append(where, "a.action = ?")
		args = append(args, filter.Action)
	}
	if filter.ActorID != "" {
		where = append(where, "a.actor_id = ?")
		args = append(args, filter.ActorID)
	}
	query := `
		SELECT a.id, a.actor_id, u.username, a.action, a.target_type, a.target_id,
		       a.ip, a.request_id, a.details_json, a.created_at
		FROM audit_log a
		LEFT JOIN users u ON u.id = a.actor_id`
	if len(where) > 0 {
		query += " WHERE " + strings.Join(where, " AND ")
	}
	query += " ORDER BY a.created_at DESC, a.id DESC LIMIT ? OFFSET ?"
	args = append(args, filter.Limit, filter.Offset)

	rows, err := s.db.QueryContext(ctx, query, args...)
	if err != nil {
		return nil, fmt.Errorf("list audit: %w", err)
	}
	defer rows.Close()

	records := make([]AuditRecord, 0, filter.Limit)
	for rows.Next() {
		var (
			rec       AuditRecord
			actorID   sql.NullString
			actorName sql.NullString
			details   string
		)
		if err := rows.Scan(
			&rec.ID, &actorID, &actorName, &rec.Action, &rec.TargetType,
			&rec.TargetID, &rec.IP, &rec.RequestID, &details, &rec.CreatedAt,
		); err != nil {
			return nil, fmt.Errorf("scan audit: %w", err)
		}
		if actorID.Valid {
			value := actorID.String
			rec.ActorID = &value
		}
		if actorName.Valid {
			value := actorName.String
			rec.ActorUsername = &value
		}
		if json.Valid([]byte(details)) {
			rec.Details = json.RawMessage(details)
		} else {
			rec.Details = json.RawMessage(`{}`)
		}
		records = append(records, rec)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate audit: %w", err)
	}
	return records, nil
}

package store

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"strings"
)

// HasAdmins reports whether at least one admin account exists. A disabled
// admin still counts: bootstrap must never reopen automatically.
func (s *Store) HasAdmins(ctx context.Context) (bool, error) {
	var count int
	err := s.db.QueryRowContext(ctx, `SELECT COUNT(*) FROM users WHERE role = 'admin'`).Scan(&count)
	if err != nil {
		return false, fmt.Errorf("count admins: %w", err)
	}
	return count > 0, nil
}

func (s *Store) countActiveAdmins(ctx context.Context, tx *sql.Tx) (int, error) {
	var count int
	if err := tx.QueryRowContext(ctx,
		`SELECT COUNT(*) FROM users
		 WHERE role = 'admin' AND status = 'active' AND deleted_at IS NULL`,
	).Scan(&count); err != nil {
		return 0, fmt.Errorf("count active admins: %w", err)
	}
	return count, nil
}

// GetUserByID returns a user or ErrNotFound.
func (s *Store) GetUserByID(ctx context.Context, userID string) (User, error) {
	user, err := scanUser(s.db.QueryRowContext(ctx,
		`SELECT `+userColumns+` FROM users WHERE id = ?`, userID))
	if errors.Is(err, sql.ErrNoRows) {
		return User{}, ErrNotFound
	}
	if err != nil {
		return User{}, fmt.Errorf("get user by id: %w", err)
	}
	return user, nil
}

// GetUserByUsername performs a case-insensitive lookup.
func (s *Store) GetUserByUsername(ctx context.Context, username string) (User, error) {
	user, err := scanUser(s.db.QueryRowContext(ctx,
		`SELECT `+userColumns+` FROM users
		 WHERE username = ? COLLATE NOCASE AND deleted_at IS NULL`, username))
	if errors.Is(err, sql.ErrNoRows) {
		return User{}, ErrNotFound
	}
	if err != nil {
		return User{}, fmt.Errorf("get user by username: %w", err)
	}
	return user, nil
}

func insertUser(ctx context.Context, q execer, user User) error {
	_, err := q.ExecContext(ctx, `
		INSERT INTO users (
			id, username, password_hash, full_name, position, workplace,
			department, role, status, manager_id, rdp_host, rdp_port,
			rdp_enabled, hostname, last_ip, phone, email, notes,
			must_change_password, last_seen_at, last_login_at,
			password_changed_at, created_at, updated_at
		) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
		user.ID, user.Username, user.PasswordHash, user.FullName, user.Position,
		user.Workplace, user.Department, user.Role, user.Status,
		nullableString(user.ManagerID), user.RDPHost, user.RDPPort,
		boolInt(user.RDPEnabled), user.Hostname, user.LastIP, user.Phone,
		user.Email, user.Notes, boolInt(user.MustChangePassword),
		nullableString(user.LastSeenAt), nullableString(user.LastLoginAt),
		nullableString(user.PasswordChangedAt), user.CreatedAt, user.UpdatedAt,
	)
	if err != nil {
		if isUniqueViolation(err) {
			return ErrConflict
		}
		return fmt.Errorf("insert user: %w", err)
	}
	return nil
}

func isUniqueViolation(err error) bool {
	return err != nil && strings.Contains(strings.ToLower(err.Error()), "unique constraint failed")
}

// CreateFirstAdmin inserts the bootstrap administrator only when no admin
// exists. The check and insert run in one transaction, serialised by adminMu.
func (s *Store) CreateFirstAdmin(ctx context.Context, user User, audit AuditEntry) error {
	s.adminMu.Lock()
	defer s.adminMu.Unlock()

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin create first admin: %w", err)
	}
	defer tx.Rollback()

	var count int
	if err := tx.QueryRowContext(ctx, `SELECT COUNT(*) FROM users WHERE role = 'admin'`).Scan(&count); err != nil {
		return fmt.Errorf("check admins: %w", err)
	}
	if count > 0 {
		return ErrAdminExists
	}
	if err := insertUser(ctx, tx, user); err != nil {
		return err
	}
	audit.ActorID = user.ID
	audit.TargetType = "user"
	audit.TargetID = user.ID
	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit create first admin: %w", err)
	}
	return nil
}

// CreateUser inserts a user and its audit record atomically.
func (s *Store) CreateUser(ctx context.Context, user User, audit AuditEntry) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin create user: %w", err)
	}
	defer tx.Rollback()

	if err := insertUser(ctx, tx, user); err != nil {
		return err
	}
	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit create user: %w", err)
	}
	return nil
}

// SaveUserAdmin persists the mutable admin-managed fields of a user. It
// refuses to demote or disable the last active administrator, revokes sessions
// when asked (disable) and records an audit entry in the same transaction.
func (s *Store) SaveUserAdmin(ctx context.Context, user User, revokeSessions bool, audit AuditEntry) error {
	s.adminMu.Lock()
	defer s.adminMu.Unlock()

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin save user: %w", err)
	}
	defer tx.Rollback()

	var currentRole, currentStatus string
	err = tx.QueryRowContext(ctx,
		`SELECT role, status FROM users WHERE id = ?`, user.ID,
	).Scan(&currentRole, &currentStatus)
	if errors.Is(err, sql.ErrNoRows) {
		return ErrNotFound
	}
	if err != nil {
		return fmt.Errorf("load current user: %w", err)
	}

	currentIsActiveAdmin := currentRole == "admin" && currentStatus == "active"
	newIsActiveAdmin := user.Role == "admin" && user.Status == "active"
	if currentIsActiveAdmin && !newIsActiveAdmin {
		count, err := s.countActiveAdmins(ctx, tx)
		if err != nil {
			return err
		}
		if count <= 1 {
			return ErrLastAdmin
		}
	}

	_, err = tx.ExecContext(ctx, `
		UPDATE users SET
			full_name = ?, position = ?, workplace = ?, department = ?,
			role = ?, status = ?, manager_id = ?, rdp_host = ?, rdp_port = ?,
			rdp_enabled = ?, hostname = ?, phone = ?, email = ?, notes = ?,
			updated_at = ?
		WHERE id = ?`,
		user.FullName, user.Position, user.Workplace, user.Department,
		user.Role, user.Status, nullableString(user.ManagerID), user.RDPHost,
		user.RDPPort, boolInt(user.RDPEnabled), user.Hostname, user.Phone,
		user.Email, user.Notes, user.UpdatedAt, user.ID,
	)
	if err != nil {
		return fmt.Errorf("update user: %w", err)
	}

	if revokeSessions {
		if _, err := tx.ExecContext(ctx, `
			UPDATE sessions
			SET revoked_at = ?, revoked_reason = 'user_disabled'
			WHERE user_id = ? AND revoked_at IS NULL`,
			Now(), user.ID,
		); err != nil {
			return fmt.Errorf("revoke user sessions: %w", err)
		}
	}

	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit save user: %w", err)
	}
	return nil
}

// UpdateRDPProfile updates the user-owned RDP opt-in fields and hostname. It is
// used by PATCH /me; role/status and administrative fields stay untouched.
func (s *Store) UpdateRDPProfile(
	ctx context.Context,
	userID string,
	rdpHost, hostname string,
	rdpPort int,
	rdpEnabled bool,
	audit AuditEntry,
) (User, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return User{}, fmt.Errorf("begin update rdp profile: %w", err)
	}
	defer tx.Rollback()

	now := Now()
	result, err := tx.ExecContext(ctx, `
		UPDATE users SET rdp_host = ?, rdp_port = ?, rdp_enabled = ?,
			hostname = ?, updated_at = ?
		WHERE id = ?`,
		rdpHost, rdpPort, boolInt(rdpEnabled), hostname, now, userID,
	)
	if err != nil {
		return User{}, fmt.Errorf("update rdp profile: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return User{}, fmt.Errorf("rdp profile rows: %w", err)
	}
	if affected == 0 {
		return User{}, ErrNotFound
	}
	if err := insertAudit(ctx, tx, audit); err != nil {
		return User{}, err
	}
	if err := tx.Commit(); err != nil {
		return User{}, fmt.Errorf("commit rdp profile: %w", err)
	}
	return s.GetUserByID(ctx, userID)
}

// UpdatePassword stores a new password hash, clears must_change_password and
// revokes all sessions except keepSessionID.
func (s *Store) UpdatePassword(ctx context.Context, userID, passwordHash, keepSessionID string, audit AuditEntry) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin update password: %w", err)
	}
	defer tx.Rollback()

	now := Now()
	result, err := tx.ExecContext(ctx, `
		UPDATE users
		SET password_hash = ?, must_change_password = 0,
		    password_changed_at = ?, updated_at = ?
		WHERE id = ?`,
		passwordHash, now, now, userID,
	)
	if err != nil {
		return fmt.Errorf("update password: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return fmt.Errorf("password rows affected: %w", err)
	}
	if affected == 0 {
		return ErrNotFound
	}

	if _, err := tx.ExecContext(ctx, `
		UPDATE sessions
		SET revoked_at = ?, revoked_reason = 'password_changed'
		WHERE user_id = ? AND revoked_at IS NULL AND id <> ?`,
		now, userID, keepSessionID,
	); err != nil {
		return fmt.Errorf("revoke sessions after password change: %w", err)
	}

	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit update password: %w", err)
	}
	return nil
}

// ResetUserPassword stores an administrator-issued temporary password. It sets
// must_change_password, records password_changed_at, revokes every session of
// the user (including the current one) and writes the audit entry in the same
// transaction. The plaintext password is never stored.
func (s *Store) ResetUserPassword(ctx context.Context, userID, passwordHash string, audit AuditEntry) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin reset password: %w", err)
	}
	defer tx.Rollback()

	now := Now()
	result, err := tx.ExecContext(ctx, `
		UPDATE users
		SET password_hash = ?, must_change_password = 1,
		    password_changed_at = ?, updated_at = ?
		WHERE id = ?`,
		passwordHash, now, now, userID,
	)
	if err != nil {
		return fmt.Errorf("reset password: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return fmt.Errorf("reset password rows affected: %w", err)
	}
	if affected == 0 {
		return ErrNotFound
	}

	if _, err := tx.ExecContext(ctx, `
		UPDATE sessions
		SET revoked_at = ?, revoked_reason = 'password_reset'
		WHERE user_id = ? AND revoked_at IS NULL`,
		now, userID,
	); err != nil {
		return fmt.Errorf("revoke sessions after password reset: %w", err)
	}

	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit reset password: %w", err)
	}
	return nil
}

// DeleteUser soft-deletes an account so message/task history stays intact.
// The username is released for reuse, login is blocked and all sessions,
// devices and pairing tokens are removed. The last active administrator cannot
// be deleted.
func (s *Store) DeleteUser(ctx context.Context, userID string, audit AuditEntry) error {
	s.adminMu.Lock()
	defer s.adminMu.Unlock()

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin delete user: %w", err)
	}
	defer tx.Rollback()

	var role, status string
	var deletedAt sql.NullString
	err = tx.QueryRowContext(ctx,
		`SELECT role, status, deleted_at FROM users WHERE id = ?`, userID,
	).Scan(&role, &status, &deletedAt)
	if errors.Is(err, sql.ErrNoRows) || deletedAt.Valid {
		return ErrNotFound
	}
	if err != nil {
		return fmt.Errorf("load user for delete: %w", err)
	}
	if role == "admin" && status == "active" {
		count, err := s.countActiveAdmins(ctx, tx)
		if err != nil {
			return err
		}
		if count <= 1 {
			return ErrLastAdmin
		}
	}

	now := Now()
	_, err = tx.ExecContext(ctx, `
		UPDATE users SET
			username = ?, password_hash = '!', full_name = 'Удалённый пользователь',
			position = '', workplace = '', department = '', status = 'disabled',
			manager_id = NULL, rdp_host = '', rdp_port = 3389, rdp_enabled = 0,
			hostname = '', last_ip = '', phone = '', email = '', notes = '',
			must_change_password = 0, deleted_at = ?, updated_at = ?
		WHERE id = ?`,
		"deleted-"+userID, now, now, userID,
	)
	if err != nil {
		return fmt.Errorf("soft delete user: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`DELETE FROM sessions WHERE user_id = ?`, userID,
	); err != nil {
		return fmt.Errorf("delete user sessions: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`DELETE FROM pairing_tokens WHERE user_id = ?`, userID,
	); err != nil {
		return fmt.Errorf("delete user pairing tokens: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`DELETE FROM devices WHERE user_id = ?`, userID,
	); err != nil {
		return fmt.Errorf("delete user devices: %w", err)
	}
	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit delete user: %w", err)
	}
	return nil
}

// ListDirectoryUsers returns a brief directory of active employees.
func (s *Store) ListDirectoryUsers(ctx context.Context, query string, limit int) ([]User, error) {
	if limit <= 0 || limit > 500 {
		limit = 500
	}
	query = strings.TrimSpace(query)
	sqlQuery := `SELECT ` + userColumns + ` FROM users
		WHERE status = 'active' AND deleted_at IS NULL`
	var args []any
	if query != "" {
		like := "%" + query + "%"
		sqlQuery += ` AND (username LIKE ? COLLATE NOCASE OR full_name LIKE ? COLLATE NOCASE)`
		args = append(args, like, like)
	}
	sqlQuery += ` ORDER BY full_name COLLATE NOCASE, username COLLATE NOCASE LIMIT ?`
	args = append(args, limit)
	return s.queryUsers(ctx, sqlQuery, args...)
}

// AdminUserFilter controls admin user listing.
type AdminUserFilter struct {
	Query  string
	Status string
	Limit  int
	Offset int
}

// ListUsersAdmin returns full admin-visible user records and a total count.
func (s *Store) ListUsersAdmin(ctx context.Context, filter AdminUserFilter) ([]User, int, error) {
	if filter.Limit <= 0 {
		filter.Limit = 200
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
	if query := strings.TrimSpace(filter.Query); query != "" {
		like := "%" + query + "%"
		where = append(where, `(username LIKE ? COLLATE NOCASE OR full_name LIKE ? COLLATE NOCASE)`)
		args = append(args, like, like)
	}
	if filter.Status != "" {
		where = append(where, `status = ?`)
		args = append(args, filter.Status)
	}
	where = append(where, `deleted_at IS NULL`)
	condition := " WHERE " + strings.Join(where, " AND ")

	var total int
	if err := s.db.QueryRowContext(ctx, `SELECT COUNT(*) FROM users`+condition, args...).Scan(&total); err != nil {
		return nil, 0, fmt.Errorf("count users: %w", err)
	}

	users, err := s.queryUsers(ctx,
		`SELECT `+userColumns+` FROM users`+condition+
			` ORDER BY created_at DESC, id LIMIT ? OFFSET ?`,
		append(args, filter.Limit, filter.Offset)...,
	)
	if err != nil {
		return nil, 0, err
	}
	return users, total, nil
}

func (s *Store) queryUsers(ctx context.Context, query string, args ...any) ([]User, error) {
	rows, err := s.db.QueryContext(ctx, query, args...)
	if err != nil {
		return nil, fmt.Errorf("query users: %w", err)
	}
	defer rows.Close()

	users := make([]User, 0)
	for rows.Next() {
		user, err := scanUser(rows)
		if err != nil {
			return nil, fmt.Errorf("scan user: %w", err)
		}
		users = append(users, user)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate users: %w", err)
	}
	return users, nil
}

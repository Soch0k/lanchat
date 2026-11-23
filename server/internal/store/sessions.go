package store

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
)

// Device describes a client installation linked to a session.
type Device struct {
	ID         string
	UserID     string
	Name       string
	Platform   string
	AppVersion string
	LastIP     string
	CreatedAt  string
	LastSeenAt string
}

// Session is an opaque-token server session. Only SHA-256 token hashes are
// stored.
type Session struct {
	ID               string
	UserID           string
	DeviceID         *string
	AccessTokenHash  string
	RefreshTokenHash string
	AccessExpiresAt  string
	RefreshExpiresAt string
	CreatedAt        string
	LastUsedAt       *string
	IP               string
	UserAgent        string
	RevokedAt        *string
	RevokedReason    string
}

const sessionColumns = `id, user_id, device_id, access_token_hash,
	refresh_token_hash, access_expires_at, refresh_expires_at, created_at,
	last_used_at, ip, user_agent, revoked_at, revoked_reason`

func scanSession(row scanner) (Session, error) {
	var (
		sess       Session
		deviceID   sql.NullString
		lastUsedAt sql.NullString
		revokedAt  sql.NullString
	)
	err := row.Scan(
		&sess.ID, &sess.UserID, &deviceID, &sess.AccessTokenHash,
		&sess.RefreshTokenHash, &sess.AccessExpiresAt, &sess.RefreshExpiresAt,
		&sess.CreatedAt, &lastUsedAt, &sess.IP, &sess.UserAgent, &revokedAt,
		&sess.RevokedReason,
	)
	if err != nil {
		return Session{}, err
	}
	if deviceID.Valid {
		value := deviceID.String
		sess.DeviceID = &value
	}
	if lastUsedAt.Valid {
		value := lastUsedAt.String
		sess.LastUsedAt = &value
	}
	if revokedAt.Valid {
		value := revokedAt.String
		sess.RevokedAt = &value
	}
	return sess, nil
}

// CreateLogin creates a device and session, updates login metadata and writes
// an audit entry in one transaction.
func (s *Store) CreateLogin(ctx context.Context, device Device, sess Session, audit AuditEntry) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin login: %w", err)
	}
	defer tx.Rollback()

	if _, err := tx.ExecContext(ctx, `
		INSERT INTO devices
			(id, user_id, name, platform, app_version, last_ip, created_at, last_seen_at)
		VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
		device.ID, device.UserID, device.Name, device.Platform, device.AppVersion,
		device.LastIP, device.CreatedAt, device.LastSeenAt,
	); err != nil {
		return fmt.Errorf("insert device: %w", err)
	}

	if _, err := tx.ExecContext(ctx, `
		INSERT INTO sessions (
			id, user_id, device_id, access_token_hash, refresh_token_hash,
			access_expires_at, refresh_expires_at, created_at, last_used_at,
			ip, user_agent
		) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
		sess.ID, sess.UserID, device.ID, sess.AccessTokenHash,
		sess.RefreshTokenHash, sess.AccessExpiresAt, sess.RefreshExpiresAt,
		sess.CreatedAt, sess.CreatedAt, sess.IP, sess.UserAgent,
	); err != nil {
		return fmt.Errorf("insert session: %w", err)
	}

	if _, err := tx.ExecContext(ctx, `
		UPDATE users
		SET last_login_at = ?, last_seen_at = ?, last_ip = ?, updated_at = ?
		WHERE id = ?`,
		sess.CreatedAt, sess.CreatedAt, sess.IP, sess.CreatedAt, sess.UserID,
	); err != nil {
		return fmt.Errorf("update login metadata: %w", err)
	}

	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit login: %w", err)
	}
	return nil
}

// GetSessionByAccessHash finds a session by the hash of its access token.
func (s *Store) GetSessionByAccessHash(ctx context.Context, hash string) (Session, error) {
	sess, err := scanSession(s.db.QueryRowContext(ctx,
		`SELECT `+sessionColumns+` FROM sessions WHERE access_token_hash = ?`, hash))
	if errors.Is(err, sql.ErrNoRows) {
		return Session{}, ErrNotFound
	}
	if err != nil {
		return Session{}, fmt.Errorf("get session by access: %w", err)
	}
	return sess, nil
}

// GetSessionByRefreshHash finds a session by the hash of its refresh token.
func (s *Store) GetSessionByRefreshHash(ctx context.Context, hash string) (Session, error) {
	sess, err := scanSession(s.db.QueryRowContext(ctx,
		`SELECT `+sessionColumns+` FROM sessions WHERE refresh_token_hash = ?`, hash))
	if errors.Is(err, sql.ErrNoRows) {
		return Session{}, ErrNotFound
	}
	if err != nil {
		return Session{}, fmt.Errorf("get session by refresh: %w", err)
	}
	return sess, nil
}

// RotateSession atomically replaces both token hashes and expiries. It returns
// false when the supplied refresh hash no longer matches (replay/race).
func (s *Store) RotateSession(
	ctx context.Context,
	sessionID, oldRefreshHash, newAccessHash, newRefreshHash,
	accessExpiresAt, refreshExpiresAt, now string,
) (bool, error) {
	result, err := s.db.ExecContext(ctx, `
		UPDATE sessions SET
			access_token_hash = ?, refresh_token_hash = ?,
			access_expires_at = ?, refresh_expires_at = ?, last_used_at = ?
		WHERE id = ? AND refresh_token_hash = ? AND revoked_at IS NULL`,
		newAccessHash, newRefreshHash, accessExpiresAt, refreshExpiresAt,
		now, sessionID, oldRefreshHash,
	)
	if err != nil {
		return false, fmt.Errorf("rotate session: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return false, fmt.Errorf("rotate rows affected: %w", err)
	}
	return affected == 1, nil
}

// RevokeSession revokes one session. It is idempotent.
func (s *Store) RevokeSession(ctx context.Context, sessionID, reason string) error {
	_, err := s.db.ExecContext(ctx, `
		UPDATE sessions
		SET revoked_at = ?, revoked_reason = ?
		WHERE id = ? AND revoked_at IS NULL`,
		Now(), reason, sessionID,
	)
	if err != nil {
		return fmt.Errorf("revoke session: %w", err)
	}
	return nil
}

// RevokeUserSessions revokes all active sessions of a user except the optional
// keepSessionID.
func (s *Store) RevokeUserSessions(ctx context.Context, userID, reason, keepSessionID string) error {
	_, err := s.db.ExecContext(ctx, `
		UPDATE sessions
		SET revoked_at = ?, revoked_reason = ?
		WHERE user_id = ? AND revoked_at IS NULL AND id <> ?`,
		Now(), reason, userID, keepSessionID,
	)
	if err != nil {
		return fmt.Errorf("revoke user sessions: %w", err)
	}
	return nil
}

package store

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
)

// PairingToken is a one-time Android pairing secret. Only the SHA-256 hash of
// the token is stored.
type PairingToken struct {
	ID         string
	UserID     string
	TokenHash  string
	DeviceName string
	ExpiresAt  string
	UsedAt     *string
	CreatedAt  string
}

const pairingColumns = `id, user_id, token_hash, device_name, expires_at,
	used_at, created_at`

func scanPairingToken(row scanner) (PairingToken, error) {
	var (
		token  PairingToken
		usedAt sql.NullString
	)
	err := row.Scan(
		&token.ID, &token.UserID, &token.TokenHash, &token.DeviceName,
		&token.ExpiresAt, &usedAt, &token.CreatedAt,
	)
	if err != nil {
		return PairingToken{}, err
	}
	if usedAt.Valid {
		value := usedAt.String
		token.UsedAt = &value
	}
	return token, nil
}

// CreatePairingToken persists a pairing token and its audit entry atomically.
func (s *Store) CreatePairingToken(ctx context.Context, token PairingToken, audit AuditEntry) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin create pairing token: %w", err)
	}
	defer tx.Rollback()

	if _, err := tx.ExecContext(ctx, `
		INSERT INTO pairing_tokens
			(id, user_id, token_hash, device_name, expires_at, created_at)
		VALUES (?, ?, ?, ?, ?, ?)`,
		token.ID, token.UserID, token.TokenHash, token.DeviceName,
		token.ExpiresAt, token.CreatedAt,
	); err != nil {
		return fmt.Errorf("insert pairing token: %w", err)
	}
	if err := insertAudit(ctx, tx, audit); err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit create pairing token: %w", err)
	}
	return nil
}

// GetPairingTokenByHash finds a pairing token by the hash of its secret.
func (s *Store) GetPairingTokenByHash(ctx context.Context, tokenHash string) (PairingToken, error) {
	token, err := scanPairingToken(s.db.QueryRowContext(ctx,
		`SELECT `+pairingColumns+` FROM pairing_tokens WHERE token_hash = ?`, tokenHash))
	if errors.Is(err, sql.ErrNoRows) {
		return PairingToken{}, ErrNotFound
	}
	if err != nil {
		return PairingToken{}, fmt.Errorf("get pairing token: %w", err)
	}
	return token, nil
}

// RedeemPairingToken atomically marks the pairing token as used and creates the
// device/session in the same transaction. It returns false when the token was
// concurrently redeemed or expired.
func (s *Store) RedeemPairingToken(
	ctx context.Context,
	tokenID, tokenHash string,
	device Device,
	sess Session,
	audit AuditEntry,
) (bool, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return false, fmt.Errorf("begin redeem pairing token: %w", err)
	}
	defer tx.Rollback()

	now := Now()
	result, err := tx.ExecContext(ctx, `
		UPDATE pairing_tokens
		SET used_at = ?
		WHERE id = ? AND token_hash = ? AND used_at IS NULL AND expires_at > ?`,
		now, tokenID, tokenHash, now,
	)
	if err != nil {
		return false, fmt.Errorf("claim pairing token: %w", err)
	}
	affected, err := result.RowsAffected()
	if err != nil {
		return false, fmt.Errorf("claim pairing token rows: %w", err)
	}
	if affected != 1 {
		return false, nil
	}

	if err := insertDeviceSession(ctx, tx, device, sess, audit); err != nil {
		return false, err
	}
	if err := tx.Commit(); err != nil {
		return false, fmt.Errorf("commit redeem pairing token: %w", err)
	}
	return true, nil
}

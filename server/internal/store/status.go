package store

import (
	"context"
	"fmt"
)

// StatusCounts is the aggregate data shown on the admin status dashboard.
type StatusCounts struct {
	Users          int64 `json:"users"`
	ActiveUsers    int64 `json:"active_users"`
	DisabledUsers  int64 `json:"disabled_users"`
	Chats          int64 `json:"chats"`
	Messages       int64 `json:"messages"`
	ActiveSessions int64 `json:"active_sessions"`
}

// StatusCounts returns cheap aggregate counters for /admin/status. Soft-deleted
// chats and messages are excluded; revoked sessions do not count as active.
func (s *Store) StatusCounts(ctx context.Context) (StatusCounts, error) {
	var counts StatusCounts
	err := s.db.QueryRowContext(ctx, `
		SELECT
			(SELECT COUNT(*) FROM users),
			(SELECT COUNT(*) FROM users WHERE status = 'active'),
			(SELECT COUNT(*) FROM users WHERE status = 'disabled'),
			(SELECT COUNT(*) FROM chats WHERE deleted_at IS NULL),
			(SELECT COUNT(*) FROM messages WHERE deleted_at IS NULL),
			(SELECT COUNT(*) FROM sessions WHERE revoked_at IS NULL)
	`).Scan(
		&counts.Users, &counts.ActiveUsers, &counts.DisabledUsers,
		&counts.Chats, &counts.Messages, &counts.ActiveSessions,
	)
	if err != nil {
		return StatusCounts{}, fmt.Errorf("status counts: %w", err)
	}
	return counts, nil
}

-- Soft deletion keeps message/task history referentially intact while removing
-- the account from login, directory and admin lists.
ALTER TABLE users ADD COLUMN deleted_at TEXT;
CREATE INDEX idx_users_deleted_at ON users(deleted_at);

-- Schema v2: text chats, realtime event stream and personal pins.
--
-- The v1 schema already contains chats/chat_members/messages/events/chat_pins.
-- This migration adds the fields required by the chat + /sync + WebSocket
-- workstream without changing existing rows semantics.

-- Canonical direct-chat key: the two user IDs sorted lexicographically and
-- joined, protected by a partial unique index (SQLite cannot add a UNIQUE
-- column constraint through ALTER TABLE).
ALTER TABLE chats ADD COLUMN direct_key TEXT;
CREATE UNIQUE INDEX IF NOT EXISTS idx_chats_direct_key
    ON chats(direct_key) WHERE direct_key IS NOT NULL;

-- Chat-scoped events let /sync filter by membership without parsing JSON.
ALTER TABLE events ADD COLUMN chat_id TEXT REFERENCES chats(id) ON DELETE SET NULL;
CREATE INDEX IF NOT EXISTS idx_events_seq ON events(seq);
CREATE INDEX IF NOT EXISTS idx_events_chat_seq ON events(chat_id, seq);

-- Message.seq is the seq of the message.created event. It gives the client a
-- per-chat ordering value used by unread counters and read receipts.
ALTER TABLE messages ADD COLUMN seq INTEGER;
-- deleted_by mirrors the event payload for tombstone responses.
ALTER TABLE messages ADD COLUMN deleted_by TEXT REFERENCES users(id) ON DELETE SET NULL;
CREATE INDEX IF NOT EXISTS idx_messages_chat_seq ON messages(chat_id, seq);
CREATE INDEX IF NOT EXISTS idx_messages_chat_deleted ON messages(chat_id, deleted_at);

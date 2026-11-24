-- Schema v3: file uploads and attachment lifecycle.
--
-- A completed upload keeps its quota reservation until the attachment is
-- linked to a message. upload_sessions.attachment_id makes that hand-off
-- explicit so the reservation can be released exactly once.
ALTER TABLE upload_sessions
    ADD COLUMN attachment_id TEXT REFERENCES attachments(id) ON DELETE SET NULL;

CREATE INDEX IF NOT EXISTS idx_upload_sessions_attachment
    ON upload_sessions(attachment_id);

-- Cleanup scans unlinked attachments and their age.
CREATE INDEX IF NOT EXISTS idx_attachments_unlinked
    ON attachments(linked_at, created_at)
    WHERE linked_at IS NULL;

-- Cleanup orders blobs by the oldest active reference. The join is done at
-- query time; this index keeps the attachment -> blob lookup cheap.
CREATE INDEX IF NOT EXISTS idx_attachments_blob_active
    ON attachments(blob_id, deleted_at);

-- Saved items are listed newest-first per user.
CREATE INDEX IF NOT EXISTS idx_saved_items_user_created
    ON saved_items(user_id, created_at DESC, id DESC);

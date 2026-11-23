-- Schema v1: server foundation for LanChat v2.
-- Chat/files/tasks tables are created here but their APIs and background jobs
-- are implemented in later workstreams.

CREATE TABLE IF NOT EXISTS schema_migrations (
    version    INTEGER PRIMARY KEY,
    name       TEXT NOT NULL DEFAULT '',
    applied_at TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS users (
    id                   TEXT PRIMARY KEY,
    username             TEXT NOT NULL COLLATE NOCASE UNIQUE,
    password_hash        TEXT NOT NULL,
    full_name            TEXT NOT NULL DEFAULT '',
    position             TEXT NOT NULL DEFAULT '',
    workplace            TEXT NOT NULL DEFAULT '',
    department           TEXT NOT NULL DEFAULT '',
    role                 TEXT NOT NULL DEFAULT 'employee'
                             CHECK (role IN ('admin', 'manager', 'employee')),
    status               TEXT NOT NULL DEFAULT 'active'
                             CHECK (status IN ('active', 'disabled')),
    manager_id           TEXT REFERENCES users(id) ON DELETE SET NULL,
    -- v2 support fields: RDP is launched by the client, never proxied here.
    rdp_host             TEXT NOT NULL DEFAULT '',
    rdp_port             INTEGER NOT NULL DEFAULT 3389
                             CHECK (rdp_port BETWEEN 1 AND 65535),
    rdp_enabled          INTEGER NOT NULL DEFAULT 0
                             CHECK (rdp_enabled IN (0, 1)),
    hostname             TEXT NOT NULL DEFAULT '',
    last_ip              TEXT NOT NULL DEFAULT '',
    phone                TEXT NOT NULL DEFAULT '',
    email                TEXT NOT NULL DEFAULT '',
    notes                TEXT NOT NULL DEFAULT '',
    must_change_password INTEGER NOT NULL DEFAULT 0
                             CHECK (must_change_password IN (0, 1)),
    last_seen_at         TEXT,
    last_login_at        TEXT,
    password_changed_at  TEXT,
    created_at           TEXT NOT NULL,
    updated_at           TEXT NOT NULL
);

CREATE INDEX idx_users_role_status ON users(role, status);

CREATE TABLE IF NOT EXISTS devices (
    id          TEXT PRIMARY KEY,
    user_id     TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name        TEXT NOT NULL DEFAULT '',
    platform    TEXT NOT NULL DEFAULT '',
    app_version TEXT NOT NULL DEFAULT '',
    last_ip     TEXT NOT NULL DEFAULT '',
    created_at  TEXT NOT NULL,
    last_seen_at TEXT NOT NULL
);

CREATE INDEX idx_devices_user ON devices(user_id, last_seen_at DESC);

CREATE TABLE IF NOT EXISTS sessions (
    id                 TEXT PRIMARY KEY,
    user_id            TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    device_id          TEXT REFERENCES devices(id) ON DELETE SET NULL,
    access_token_hash  TEXT NOT NULL UNIQUE,
    refresh_token_hash TEXT NOT NULL UNIQUE,
    access_expires_at  TEXT NOT NULL,
    refresh_expires_at TEXT NOT NULL,
    created_at         TEXT NOT NULL,
    last_used_at       TEXT,
    ip                 TEXT NOT NULL DEFAULT '',
    user_agent         TEXT NOT NULL DEFAULT '',
    revoked_at         TEXT,
    revoked_reason     TEXT NOT NULL DEFAULT ''
);

CREATE INDEX idx_sessions_user ON sessions(user_id, created_at DESC);

CREATE TABLE IF NOT EXISTS pairing_tokens (
    id          TEXT PRIMARY KEY,
    user_id     TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    token_hash  TEXT NOT NULL UNIQUE,
    device_name TEXT NOT NULL DEFAULT '',
    expires_at  TEXT NOT NULL,
    used_at     TEXT,
    created_at  TEXT NOT NULL
);

CREATE INDEX idx_pairing_tokens_user ON pairing_tokens(user_id, expires_at);

-- Single-row settings table. Q = quota_bytes, E = daily_extra_quota_bytes,
-- C = cleanup_bytes. server_epoch changes after restore/recreation.
CREATE TABLE IF NOT EXISTS settings (
    id                        INTEGER PRIMARY KEY CHECK (id = 1),
    quota_bytes               INTEGER NOT NULL DEFAULT 10737418240
                                  CHECK (quota_bytes > 0),
    daily_extra_quota_bytes   INTEGER NOT NULL DEFAULT 3221225472
                                  CHECK (daily_extra_quota_bytes >= 0),
    cleanup_bytes             INTEGER NOT NULL DEFAULT 1073741824
                                  CHECK (cleanup_bytes > 0),
    server_epoch              TEXT NOT NULL,
    timezone                  TEXT NOT NULL DEFAULT 'Local',
    disk_pressure_cleanup     INTEGER NOT NULL DEFAULT 1
                                  CHECK (disk_pressure_cleanup IN (0, 1)),
    protect_active_tasks      INTEGER NOT NULL DEFAULT 1
                                  CHECK (protect_active_tasks IN (0, 1)),
    task_grace_days           INTEGER NOT NULL DEFAULT 30,
    task_protection_max_days  INTEGER NOT NULL DEFAULT 365,
    updated_at                TEXT NOT NULL
);

INSERT INTO settings (id, server_epoch, updated_at)
VALUES (1, lower(hex(randomblob(16))), strftime('%Y-%m-%dT%H:%M:%fZ', 'now'));

CREATE TABLE IF NOT EXISTS audit_log (
    id           TEXT PRIMARY KEY,
    actor_id     TEXT REFERENCES users(id) ON DELETE SET NULL,
    action       TEXT NOT NULL,
    target_type  TEXT NOT NULL DEFAULT '',
    target_id    TEXT NOT NULL DEFAULT '',
    ip           TEXT NOT NULL DEFAULT '',
    request_id   TEXT NOT NULL DEFAULT '',
    details_json TEXT NOT NULL DEFAULT '{}',
    created_at   TEXT NOT NULL
);

CREATE INDEX idx_audit_log_created ON audit_log(created_at DESC);
CREATE INDEX idx_audit_log_actor ON audit_log(actor_id, created_at DESC);
CREATE INDEX idx_audit_log_action ON audit_log(action, created_at DESC);

CREATE TABLE IF NOT EXISTS chats (
    id         TEXT PRIMARY KEY,
    type       TEXT NOT NULL CHECK (type IN ('direct', 'group', 'saved')),
    title      TEXT NOT NULL DEFAULT '',
    owner_id   TEXT REFERENCES users(id) ON DELETE SET NULL,
    created_at TEXT NOT NULL,
    updated_at TEXT NOT NULL,
    deleted_at TEXT
);

CREATE UNIQUE INDEX idx_chats_saved_owner
    ON chats(owner_id) WHERE type = 'saved';

CREATE TABLE IF NOT EXISTS chat_members (
    chat_id       TEXT NOT NULL REFERENCES chats(id) ON DELETE CASCADE,
    user_id       TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    role          TEXT NOT NULL DEFAULT 'member'
                      CHECK (role IN ('owner', 'member')),
    last_read_seq INTEGER NOT NULL DEFAULT 0,
    muted         INTEGER NOT NULL DEFAULT 0 CHECK (muted IN (0, 1)),
    joined_at     TEXT NOT NULL,
    PRIMARY KEY (chat_id, user_id)
);

CREATE INDEX idx_chat_members_user ON chat_members(user_id);

CREATE TABLE IF NOT EXISTS messages (
    id            TEXT PRIMARY KEY,
    chat_id       TEXT NOT NULL REFERENCES chats(id) ON DELETE CASCADE,
    sender_id     TEXT REFERENCES users(id) ON DELETE SET NULL,
    kind          TEXT NOT NULL DEFAULT 'text'
                      CHECK (kind IN ('text', 'file', 'task', 'system')),
    text          TEXT NOT NULL DEFAULT '',
    client_msg_id TEXT,
    reply_to_id   TEXT REFERENCES messages(id) ON DELETE SET NULL,
    created_at    TEXT NOT NULL,
    edited_at     TEXT,
    deleted_at    TEXT
);

CREATE UNIQUE INDEX idx_messages_client_msg
    ON messages(sender_id, client_msg_id)
    WHERE client_msg_id IS NOT NULL;
CREATE INDEX idx_messages_chat_created ON messages(chat_id, created_at, id);

CREATE TABLE IF NOT EXISTS events (
    seq        INTEGER PRIMARY KEY AUTOINCREMENT,
    type       TEXT NOT NULL,
    ts         TEXT NOT NULL,
    actor_id   TEXT REFERENCES users(id) ON DELETE SET NULL,
    data_json  TEXT NOT NULL DEFAULT '{}'
);

CREATE INDEX idx_events_ts ON events(ts);

CREATE TABLE IF NOT EXISTS blobs (
    id                  TEXT PRIMARY KEY,
    sha256              TEXT NOT NULL,
    size                INTEGER NOT NULL CHECK (size >= 0),
    path                TEXT NOT NULL DEFAULT '',
    ref_count           INTEGER NOT NULL DEFAULT 0 CHECK (ref_count >= 0),
    protected_ref_count INTEGER NOT NULL DEFAULT 0
                            CHECK (protected_ref_count >= 0),
    created_at          TEXT NOT NULL,
    deleted_at          TEXT,
    CHECK (protected_ref_count <= ref_count)
);

CREATE INDEX idx_blobs_active ON blobs(deleted_at, ref_count);
CREATE INDEX idx_blobs_protected ON blobs(deleted_at, protected_ref_count);

CREATE TABLE IF NOT EXISTS attachments (
    id             TEXT PRIMARY KEY,
    message_id     TEXT REFERENCES messages(id) ON DELETE SET NULL,
    blob_id        TEXT REFERENCES blobs(id) ON DELETE SET NULL,
    filename       TEXT NOT NULL,
    mime           TEXT NOT NULL DEFAULT '',
    size           INTEGER NOT NULL CHECK (size >= 0),
    uploaded_by    TEXT REFERENCES users(id) ON DELETE SET NULL,
    linked_at      TEXT,
    created_at     TEXT NOT NULL,
    deleted_at     TEXT,
    deleted_reason TEXT NOT NULL DEFAULT ''
);

CREATE INDEX idx_attachments_message ON attachments(message_id);
CREATE INDEX idx_attachments_blob ON attachments(blob_id);
CREATE INDEX idx_attachments_uploader ON attachments(uploaded_by, created_at);

CREATE TABLE IF NOT EXISTS attachment_refs (
    id            TEXT PRIMARY KEY,
    attachment_id TEXT NOT NULL REFERENCES attachments(id) ON DELETE CASCADE,
    ref_type      TEXT NOT NULL
                      CHECK (ref_type IN ('message', 'saved', 'task', 'task_source')),
    ref_id        TEXT NOT NULL,
    user_id       TEXT REFERENCES users(id) ON DELETE SET NULL,
    created_at    TEXT NOT NULL,
    revoked_at    TEXT
);

CREATE INDEX idx_attachment_refs_attachment
    ON attachment_refs(attachment_id, revoked_at);
CREATE INDEX idx_attachment_refs_target ON attachment_refs(ref_type, ref_id);

-- "Saved" is a forwarding inbox, NOT an archive. It is deliberately not
-- protected from retention cleanup (no protected column here).
CREATE TABLE IF NOT EXISTS saved_items (
    id            TEXT PRIMARY KEY,
    user_id       TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    message_id    TEXT REFERENCES messages(id) ON DELETE SET NULL,
    attachment_id TEXT REFERENCES attachments(id) ON DELETE SET NULL,
    created_at    TEXT NOT NULL
);

CREATE UNIQUE INDEX idx_saved_items_unique
    ON saved_items(user_id, COALESCE(message_id, ''), COALESCE(attachment_id, ''));
CREATE INDEX idx_saved_items_user ON saved_items(user_id, created_at DESC);

CREATE TABLE IF NOT EXISTS chat_pins (
    user_id   TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    chat_id   TEXT NOT NULL REFERENCES chats(id) ON DELETE CASCADE,
    pinned_at TEXT NOT NULL,
    PRIMARY KEY (user_id, chat_id)
);

CREATE INDEX idx_chat_pins_user ON chat_pins(user_id, pinned_at DESC);

CREATE TABLE IF NOT EXISTS tasks (
    id                TEXT PRIMARY KEY,
    chat_id           TEXT NOT NULL REFERENCES chats(id) ON DELETE CASCADE,
    source_message_id TEXT REFERENCES messages(id) ON DELETE SET NULL,
    creator_id        TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    assignee_id       TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    title             TEXT NOT NULL,
    description       TEXT NOT NULL DEFAULT '',
    priority          TEXT NOT NULL DEFAULT 'normal'
                          CHECK (priority IN ('normal', 'deadline', 'urgent')),
    due_date          TEXT,
    status            TEXT NOT NULL DEFAULT 'new'
                          CHECK (status IN ('new', 'in_progress', 'done', 'cancelled')),
    completed_at      TEXT,
    created_at        TEXT NOT NULL,
    updated_at        TEXT NOT NULL,
    CHECK (priority <> 'normal' OR due_date IS NULL),
    CHECK (priority <> 'deadline' OR due_date IS NOT NULL),
    CHECK (priority <> 'urgent' OR due_date IS NULL)
);

CREATE INDEX idx_tasks_assignee ON tasks(assignee_id, status, due_date);
CREATE INDEX idx_tasks_creator ON tasks(creator_id, created_at DESC);
CREATE INDEX idx_tasks_chat ON tasks(chat_id, created_at DESC);

CREATE TABLE IF NOT EXISTS task_events (
    id          TEXT PRIMARY KEY,
    task_id     TEXT NOT NULL REFERENCES tasks(id) ON DELETE CASCADE,
    actor_id    TEXT REFERENCES users(id) ON DELETE SET NULL,
    type        TEXT NOT NULL,
    from_status TEXT,
    to_status   TEXT,
    details_json TEXT NOT NULL DEFAULT '{}',
    created_at  TEXT NOT NULL
);

CREATE INDEX idx_task_events_task ON task_events(task_id, created_at);

CREATE TABLE IF NOT EXISTS upload_sessions (
    id             TEXT PRIMARY KEY,
    user_id        TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    filename       TEXT NOT NULL,
    size           INTEGER NOT NULL CHECK (size >= 0),
    sha256         TEXT NOT NULL DEFAULT '',
    mime           TEXT NOT NULL DEFAULT '',
    temp_path      TEXT NOT NULL DEFAULT '',
    received_bytes INTEGER NOT NULL DEFAULT 0 CHECK (received_bytes >= 0),
    reserved_bytes INTEGER NOT NULL DEFAULT 0 CHECK (reserved_bytes >= 0),
    chunk_size     INTEGER NOT NULL DEFAULT 4194304,
    created_at     TEXT NOT NULL,
    expires_at     TEXT NOT NULL,
    status         TEXT NOT NULL DEFAULT 'open'
                       CHECK (status IN ('open', 'complete', 'cancelled', 'expired')),
    completed_at   TEXT
);

CREATE INDEX idx_upload_sessions_open ON upload_sessions(status, expires_at);
CREATE INDEX idx_upload_sessions_user ON upload_sessions(user_id, created_at DESC);

CREATE TABLE IF NOT EXISTS cleanup_runs (
    id            TEXT PRIMARY KEY,
    trigger       TEXT NOT NULL,
    started_at    TEXT NOT NULL,
    finished_at   TEXT,
    usage_before  INTEGER NOT NULL DEFAULT 0,
    usage_after   INTEGER NOT NULL DEFAULT 0,
    freed_bytes   INTEGER NOT NULL DEFAULT 0,
    deleted_count INTEGER NOT NULL DEFAULT 0,
    status        TEXT NOT NULL DEFAULT 'running',
    error         TEXT NOT NULL DEFAULT '',
    details_json  TEXT NOT NULL DEFAULT '{}'
);

CREATE INDEX idx_cleanup_runs_started ON cleanup_runs(started_at DESC);

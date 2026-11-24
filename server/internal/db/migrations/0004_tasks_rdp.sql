-- Schema v4: tasks and RDP support.
--
-- `tasks`/`task_events` already exist in 0001 with the priority/due-date CHECK
-- constraints. This migration adds the message card link, cancellation time,
-- idempotency and event bookkeeping used by the task API. RDP preferences
-- already live on `users`; no RDP secrets are stored.

-- A task card is a normal message with kind='task' and a task reference.
-- Several messages can theoretically reference one task (for example a
-- forwarded card); list endpoints resolve the canonical card by created_at.
ALTER TABLE messages
    ADD COLUMN task_id TEXT REFERENCES tasks(id) ON DELETE SET NULL;

CREATE INDEX IF NOT EXISTS idx_messages_task
    ON messages(task_id) WHERE task_id IS NOT NULL;

ALTER TABLE tasks ADD COLUMN cancelled_at TEXT;

-- Idempotency-Key is scoped to the creator, so two managers cannot collide.
ALTER TABLE tasks ADD COLUMN idempotency_key TEXT;
CREATE UNIQUE INDEX IF NOT EXISTS idx_tasks_creator_idempotency
    ON tasks(creator_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL AND idempotency_key <> '';

-- last_event_seq lets clients compare the task snapshot with /sync without
-- scanning the event log; create_event_seq is the seq of task.created and is
-- returned by POST /tasks for idempotent retries.
ALTER TABLE tasks ADD COLUMN last_event_seq INTEGER NOT NULL DEFAULT 0;
ALTER TABLE tasks ADD COLUMN create_event_seq INTEGER NOT NULL DEFAULT 0;

CREATE INDEX IF NOT EXISTS idx_tasks_status_due
    ON tasks(status, due_date, priority);
CREATE INDEX IF NOT EXISTS idx_tasks_priority_due
    ON tasks(priority, due_date);

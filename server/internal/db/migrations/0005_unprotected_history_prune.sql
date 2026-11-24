-- Schema v5: retention and yearly history policy update.
--
-- All attachments are retention candidates. Task/task_source refs are kept
-- for ACL only (task participants may download explicitly attached files) and
-- never protect a blob from cleanup. Existing counters are normalised here;
-- RecomputeBlobCounters keeps protected_ref_count at 0 from now on.
UPDATE blobs SET protected_ref_count = 0 WHERE protected_ref_count <> 0;

-- The yearly text-history job keeps the latest 10 messages per chat. The
-- stored year makes the job idempotent and enables catch-up after downtime.
ALTER TABLE settings
    ADD COLUMN history_pruned_year INTEGER NOT NULL DEFAULT 0;

package db

import (
	"context"
	"database/sql"
	"path/filepath"
	"testing"
)

func TestOpenMigrateAndSchema(t *testing.T) {
	path := filepath.Join(t.TempDir(), "test.db")
	database, err := Open(context.Background(), path)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	defer database.Close()

	version, err := Migrate(context.Background(), database)
	if err != nil {
		t.Fatalf("Migrate: %v", err)
	}
	if version != 6 {
		t.Fatalf("schema version = %d, want 6", version)
	}
	// Re-running migrations must be a no-op.
	again, err := Migrate(context.Background(), database)
	if err != nil {
		t.Fatalf("Migrate again: %v", err)
	}
	if again != 6 {
		t.Fatalf("second schema version = %d, want 5", again)
	}

	requiredTables := []string{
		"schema_migrations", "users", "sessions", "devices", "pairing_tokens",
		"settings", "audit_log", "chats", "chat_members", "messages",
		"events", "blobs", "attachments", "attachment_refs", "saved_items",
		"chat_pins", "tasks", "task_events", "upload_sessions", "cleanup_runs",
	}
	rows, err := database.Query(`SELECT name FROM sqlite_master WHERE type = 'table'`)
	if err != nil {
		t.Fatalf("list tables: %v", err)
	}
	tables := map[string]bool{}
	for rows.Next() {
		var name string
		if err := rows.Scan(&name); err != nil {
			rows.Close()
			t.Fatalf("scan table: %v", err)
		}
		tables[name] = true
	}
	if err := rows.Close(); err != nil {
		t.Fatalf("close tables: %v", err)
	}
	for _, table := range requiredTables {
		if !tables[table] {
			t.Errorf("missing table %q", table)
		}
	}

	// v2 fields required by the bootstrap foundation.
	columns := tableColumns(t, database, "users")
	for _, column := range []string{"rdp_host", "rdp_port", "rdp_enabled", "hostname", "last_ip"} {
		if !columns[column] {
			t.Errorf("users missing column %q", column)
		}
	}
	columns = tableColumns(t, database, "settings")
	for _, column := range []string{"quota_bytes", "daily_extra_quota_bytes", "cleanup_bytes", "server_epoch", "history_pruned_year"} {
		if !columns[column] {
			t.Errorf("settings missing column %q", column)
		}
	}
	// Chat/WS migration (v2).
	if !tableColumns(t, database, "chats")["direct_key"] {
		t.Error("chats missing direct_key column")
	}
	if !tableColumns(t, database, "events")["chat_id"] {
		t.Error("events missing chat_id column")
	}
	if !tableColumns(t, database, "messages")["seq"] {
		t.Error("messages missing seq column")
	}
	if !tableColumns(t, database, "messages")["deleted_by"] {
		t.Error("messages missing deleted_by column")
	}
	// File lifecycle migration (v3).
	if !tableColumns(t, database, "upload_sessions")["attachment_id"] {
		t.Error("upload_sessions missing attachment_id column")
	}
	// Task/RDP migration (v4).
	for _, column := range []string{"task_id"} {
		if !tableColumns(t, database, "messages")[column] {
			t.Errorf("messages missing column %q", column)
		}
	}
	for _, column := range []string{"cancelled_at", "idempotency_key", "last_event_seq", "create_event_seq"} {
		if !tableColumns(t, database, "tasks")[column] {
			t.Errorf("tasks missing column %q", column)
		}
	}
	// Retention/history migration (v5). Task refs are ACL-only and must not
	// mark blobs as protected.
	if !tableColumns(t, database, "settings")["history_pruned_year"] {
		t.Error("settings missing history_pruned_year column")
	}
	var protectedRows int
	if err := database.QueryRow(
		`SELECT COUNT(*) FROM blobs WHERE protected_ref_count <> 0`).Scan(&protectedRows); err != nil {
		t.Fatalf("count protected blobs: %v", err)
	}
	if protectedRows != 0 {
		t.Errorf("blobs with protected_ref_count <> 0: %d", protectedRows)
	}
	// "Saved" must not be protected from cleanup.
	if tableColumns(t, database, "saved_items")["protected"] {
		t.Error("saved_items must not have a protected column")
	}

	var quota, extra, cleanup int64
	var epoch string
	if err := database.QueryRow(
		`SELECT quota_bytes, daily_extra_quota_bytes, cleanup_bytes, server_epoch FROM settings WHERE id = 1`,
	).Scan(&quota, &extra, &cleanup, &epoch); err != nil {
		t.Fatalf("read settings: %v", err)
	}
	if quota != 10<<30 || extra != 3<<30 || cleanup != 1<<30 {
		t.Errorf("unexpected defaults Q=%d E=%d C=%d", quota, extra, cleanup)
	}
	if len(epoch) != 32 {
		t.Errorf("server_epoch = %q, want 32 hex chars", epoch)
	}

	var journalMode string
	if err := database.QueryRow(`PRAGMA journal_mode`).Scan(&journalMode); err != nil {
		t.Fatalf("journal_mode: %v", err)
	}
	if journalMode != "wal" {
		t.Errorf("journal_mode = %q, want wal", journalMode)
	}
	var synchronous int
	if err := database.QueryRow(`PRAGMA synchronous`).Scan(&synchronous); err != nil {
		t.Fatalf("synchronous: %v", err)
	}
	if synchronous != 2 {
		t.Errorf("synchronous = %d, want 2 (FULL)", synchronous)
	}
	var foreignKeys int
	if err := database.QueryRow(`PRAGMA foreign_keys`).Scan(&foreignKeys); err != nil {
		t.Fatalf("foreign_keys: %v", err)
	}
	if foreignKeys != 1 {
		t.Errorf("foreign_keys = %d, want 1", foreignKeys)
	}
	var busyTimeout int
	if err := database.QueryRow(`PRAGMA busy_timeout`).Scan(&busyTimeout); err != nil {
		t.Fatalf("busy_timeout: %v", err)
	}
	if busyTimeout != 5000 {
		t.Errorf("busy_timeout = %d, want 5000", busyTimeout)
	}
}

func tableColumns(t *testing.T, database *sql.DB, table string) map[string]bool {
	t.Helper()
	rows, err := database.Query(`PRAGMA table_info(` + table + `)`)
	if err != nil {
		t.Fatalf("table_info %s: %v", table, err)
	}
	defer rows.Close()
	columns := map[string]bool{}
	for rows.Next() {
		var (
			cid        int
			name       string
			ctype      string
			notNull    int
			defaultV   any
			primaryKey int
		)
		if err := rows.Scan(&cid, &name, &ctype, &notNull, &defaultV, &primaryKey); err != nil {
			t.Fatalf("scan table_info %s: %v", table, err)
		}
		columns[name] = true
	}
	if err := rows.Err(); err != nil {
		t.Fatalf("iterate table_info %s: %v", table, err)
	}
	return columns
}

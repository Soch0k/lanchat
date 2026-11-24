// Package db opens the SQLite database, applies embedded migrations and
// exposes low-level database helpers.
package db

import (
	"context"
	"database/sql"
	"embed"
	"fmt"
	"io/fs"
	"net/url"
	"path/filepath"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"time"

	_ "modernc.org/sqlite" // pure Go SQLite driver
)

//go:embed migrations/*.sql
var migrationsFS embed.FS

// Open opens (or creates) the SQLite database and configures per-connection
// pragmas. SQLite pragmas are connection-local, so they are supplied in the
// DSN to make sure every pooled connection has the same settings.
func Open(ctx context.Context, dbPath string) (*sql.DB, error) {
	absPath, err := filepath.Abs(dbPath)
	if err != nil {
		return nil, fmt.Errorf("resolve database path: %w", err)
	}

	slashPath := filepath.ToSlash(absPath)
	// Go's file URL needs an empty authority. On Windows "C:/..." would be
	// parsed as authority "C:"; a leading slash yields file:///C:/...
	if runtime.GOOS == "windows" && len(slashPath) >= 2 && slashPath[1] == ':' {
		slashPath = "/" + slashPath
	}
	u := url.URL{
		Scheme: "file",
		Path:   slashPath,
	}
	query := url.Values{}
	// busy_timeout gives concurrent writers a chance to finish instead of
	// immediately returning SQLITE_BUSY.
	query.Add("_pragma", "busy_timeout(5000)")
	query.Add("_pragma", "foreign_keys(ON)")
	query.Add("_pragma", "journal_mode(WAL)")
	query.Add("_pragma", "synchronous(FULL)")
	query.Add("_pragma", "temp_store(MEMORY)")
	u.RawQuery = query.Encode()

	database, err := sql.Open("sqlite", u.String())
	if err != nil {
		return nil, fmt.Errorf("open sqlite: %w", err)
	}
	// SQLite allows one writer at a time. A small pool is enough for the
	// target load and keeps WAL checkpoints predictable.
	database.SetMaxOpenConns(8)
	database.SetMaxIdleConns(8)
	database.SetConnMaxLifetime(0)

	pingCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	if err := database.PingContext(pingCtx); err != nil {
		database.Close()
		return nil, fmt.Errorf("ping sqlite: %w", err)
	}
	return database, nil
}

// Migrate applies all embedded migrations that have not been applied yet and
// returns the current schema version.
func Migrate(ctx context.Context, database *sql.DB) (int, error) {
	const createMigrations = `
CREATE TABLE IF NOT EXISTS schema_migrations (
    version    INTEGER PRIMARY KEY,
    name       TEXT NOT NULL DEFAULT '',
    applied_at TEXT NOT NULL
);`
	if _, err := database.ExecContext(ctx, createMigrations); err != nil {
		return 0, fmt.Errorf("create schema_migrations: %w", err)
	}

	files, err := fs.Glob(migrationsFS, "migrations/*.sql")
	if err != nil {
		return 0, fmt.Errorf("list migrations: %w", err)
	}
	sort.Strings(files)

	applied := make(map[int]bool)
	rows, err := database.QueryContext(ctx, `SELECT version FROM schema_migrations`)
	if err != nil {
		return 0, fmt.Errorf("read schema_migrations: %w", err)
	}
	for rows.Next() {
		var version int
		if err := rows.Scan(&version); err != nil {
			rows.Close()
			return 0, fmt.Errorf("scan schema version: %w", err)
		}
		applied[version] = true
	}
	if err := rows.Close(); err != nil {
		return 0, fmt.Errorf("close schema version rows: %w", err)
	}
	if err := rows.Err(); err != nil {
		return 0, fmt.Errorf("iterate schema versions: %w", err)
	}

	current := 0
	for _, name := range files {
		base := filepath.Base(name)
		version, err := migrationVersion(base)
		if err != nil {
			return 0, err
		}
		if applied[version] {
			if version > current {
				current = version
			}
			continue
		}

		body, err := migrationsFS.ReadFile(name)
		if err != nil {
			return 0, fmt.Errorf("read migration %s: %w", base, err)
		}

		tx, err := database.BeginTx(ctx, nil)
		if err != nil {
			return 0, fmt.Errorf("begin migration %s: %w", base, err)
		}
		if _, err := tx.ExecContext(ctx, string(body)); err != nil {
			tx.Rollback()
			return 0, fmt.Errorf("apply migration %s: %w", base, err)
		}
		if _, err := tx.ExecContext(ctx,
			`INSERT INTO schema_migrations (version, name, applied_at) VALUES (?, ?, ?)`,
			version, base, time.Now().UTC().Format("2006-01-02T15:04:05.000000Z"),
		); err != nil {
			tx.Rollback()
			return 0, fmt.Errorf("record migration %s: %w", base, err)
		}
		if err := tx.Commit(); err != nil {
			return 0, fmt.Errorf("commit migration %s: %w", base, err)
		}
		current = version
	}
	if current == 0 {
		// Defensive: a database without migrations must not look healthy.
		return 0, fmt.Errorf("no embedded migrations found")
	}
	return current, nil
}

func migrationVersion(name string) (int, error) {
	prefix, _, ok := strings.Cut(name, "_")
	if !ok {
		return 0, fmt.Errorf("migration %q must be named <version>_<name>.sql", name)
	}
	version, err := strconv.Atoi(prefix)
	if err != nil || version <= 0 {
		return 0, fmt.Errorf("migration %q has invalid version", name)
	}
	return version, nil
}

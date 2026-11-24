#!/usr/bin/env bash
#
# Consistent backup of a LanChat server data directory.
#
# Contents: SQLite online backup, blobs, TLS CA/keys, /etc/lanchat config,
# systemd unit, manifest and SHA-256 checksums.
#
# Safety:
#   * refuses to write into the data directory or onto the same filesystem
#     unless --allow-same-filesystem is given;
#   * refuses an online backup of an active service unless --quiesce
#     (stop/start) or --hot (acknowledged blob-copy race) is given;
#   * never deletes the source data; retention only removes old backup
#     directories inside --dest.
#
# The archive contains private TLS keys and message files. Store it on an
# encrypted, access-controlled disk and never publish it.

set -euo pipefail
umask 077

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

DATA_DIR="/var/lib/lanchat"
DEST=""
KEEP=14
QUIESCE=0
HOT=0
ALLOW_SAME_FILESYSTEM=0
SERVICE="lanchat"
DB_FILE="lanchat.db"
TLS_DIR=""
CONFIG_DIR="/etc/lanchat"
UNIT_FILE="/etc/systemd/system/lanchat.service"
BINARY="/opt/lanchat/bin/lanchat-server"
LOCK_FILE="${LANCHAT_LOCK_DIR:-/run/lock}/lanchat-backup.lock"

log() { printf '[lanchat-backup] %s\n' "$*"; }
warn() { printf '[lanchat-backup] WARNING: %s\n' "$*" >&2; }
die() { printf '[lanchat-backup] ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'EOF'
Usage: sudo ./backup.sh --dest DIR [options]

Create a restorable LanChat backup in DIR. DIR must be on a separate
filesystem/disk from the data directory.

Required:
  --dest DIR               destination directory on a separate disk/NAS

Consistency (one is required when the service is active):
  --quiesce                stop the service during the backup, then start it
                           (recommended; short downtime, consistent blobs)
  --hot                    keep the service running; SQLite is backed up
                           online, but a blob deleted during the copy can be
                           missing from the backup. manifest marks this.

Options:
  --data-dir DIR           default: /var/lib/lanchat
  --tls-dir DIR            default: <data-dir>/tls
  --config-dir DIR         default: /etc/lanchat
  --unit-file FILE         default: /etc/systemd/system/lanchat.service
  --binary FILE            server binary for the manifest, default:
                           /opt/lanchat/bin/lanchat-server
  --service NAME           systemd unit, default: lanchat
  --keep N                 keep the newest N backups (default: 14)
  --allow-same-filesystem  allow a backup on the data disk (unsafe)
  -h, --help               show this help

Examples:
  sudo ./backup.sh --quiesce --dest /mnt/backup/lanchat
  sudo ./backup.sh --hot --dest /mnt/nas/lanchat

Cron (nightly at 02:30, consistent):
  30 2 * * * root /opt/lanchat/deploy/backup.sh --quiesce --dest /mnt/backup/lanchat >>/var/log/lanchat-backup.log 2>&1

RPO/RTO targets and the restore drill are in deploy/restore.md.
EOF
}

need_value() {
  [[ $# -ge 2 && -n $2 ]] || die "option $1 requires a value"
}

while (($#)); do
  case "$1" in
    --dest)                 need_value "$@"; DEST="$2"; shift 2 ;;
    --data-dir)             need_value "$@"; DATA_DIR="$2"; shift 2 ;;
    --tls-dir)              need_value "$@"; TLS_DIR="$2"; shift 2 ;;
    --config-dir)           need_value "$@"; CONFIG_DIR="$2"; shift 2 ;;
    --unit-file)            need_value "$@"; UNIT_FILE="$2"; shift 2 ;;
    --binary)               need_value "$@"; BINARY="$2"; shift 2 ;;
    --service)              need_value "$@"; SERVICE="$2"; shift 2 ;;
    --keep)                 need_value "$@"; KEEP="$2"; shift 2 ;;
    --quiesce)              QUIESCE=1; shift ;;
    --hot)                  HOT=1; shift ;;
    --allow-same-filesystem) ALLOW_SAME_FILESYSTEM=1; shift ;;
    -h|--help)              usage; exit 0 ;;
    *)                      die "unknown option: $1 (use --help)" ;;
  esac
done

[[ ${EUID:-$(id -u)} -eq 0 ]] || die "run as root (sudo $0 ...)"
[[ -n "$DEST" ]] || die "--dest is required"
[[ "$KEEP" =~ ^[1-9][0-9]*$ ]] || die "--keep must be a positive integer"
[[ "$QUIESCE" -eq 0 || "$HOT" -eq 0 ]] || die "--quiesce and --hot are mutually exclusive"

for cmd in sqlite3 find sort xargs sha256sum cp du df stat flock install realpath basename uname date awk grep; do
  command -v "$cmd" >/dev/null 2>&1 || die "required command not found: $cmd"
done

DATA_DIR="$(realpath -m -- "$DATA_DIR")"
DEST="$(realpath -m -- "$DEST")"
DB_PATH="$DATA_DIR/$DB_FILE"
[[ -d "$DATA_DIR" ]] || die "data directory does not exist: $DATA_DIR"
[[ -f "$DB_PATH" ]] || die "database not found: $DB_PATH"
[[ -n "$TLS_DIR" ]] || TLS_DIR="$DATA_DIR/tls"
TLS_DIR="$(realpath -m -- "$TLS_DIR")"

case "$DEST" in
  *"'"*|*$'\n'*) die "destination path may not contain single quotes or newlines" ;;
esac
case "$DEST/" in
  "$DATA_DIR/"*) die "destination must not be inside the data directory" ;;
esac

install -d -m 0700 -o root -g root -- "$DEST"
chmod 0700 "$DEST"

data_dev="$(stat -c %d -- "$DATA_DIR")"
dest_dev="$(stat -c %d -- "$DEST")"
if [[ "$data_dev" == "$dest_dev" ]]; then
  if [[ "$ALLOW_SAME_FILESYSTEM" -eq 1 ]]; then
    warn "backup and data are on the same filesystem; a disk failure loses both"
  else
    die "backup destination is on the same filesystem as $DATA_DIR; use a separate disk/NAS or pass --allow-same-filesystem for a lab test"
  fi
fi

data_kb="$(du -sk -- "$DATA_DIR" | awk '{print $1}')"
need_kb=$((data_kb + data_kb / 10 + 65536))
free_kb="$(df -Pk -- "$DEST" | awk 'NR == 2 {print $4}')"
[[ -n "$free_kb" ]] || die "cannot determine free space on $DEST"
if ((free_kb < need_kb)); then
  die "not enough free space: need about ${need_kb} KiB, have ${free_kb} KiB"
fi

exec 9>"$LOCK_FILE"
flock -n 9 || die "another backup is already running (lock: $LOCK_FILE)"

service_active() {
  command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet "$SERVICE"
}

SERVICE_WAS_ACTIVE=0
QUIESCED=0
SUCCESS=0
STAGE=""
STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
FINAL="$DEST/lanchat-backup-$STAMP"
if [[ -e "$FINAL" ]]; then
  FINAL="$FINAL-$$"
fi

cleanup() {
  local rc=$?
  trap - EXIT
  if [[ "$SUCCESS" -eq 0 && -n "$STAGE" && -d "$STAGE" ]]; then
    warn "removing incomplete backup directory: $STAGE"
    rm -rf -- "$STAGE"
  fi
  if [[ "$QUIESCED" -eq 1 ]]; then
    if command -v systemctl >/dev/null 2>&1 && systemctl start "$SERVICE"; then
      log "service $SERVICE restarted"
    else
      warn "FAILED to restart $SERVICE; start it manually: systemctl start $SERVICE"
      rc=1
    fi
  fi
  exit "$rc"
}
trap cleanup EXIT

if service_active; then
  SERVICE_WAS_ACTIVE=1
  if [[ "$QUIESCE" -eq 1 ]]; then
    log "stopping $SERVICE for a consistent backup"
    systemctl stop "$SERVICE"
    QUIESCED=1
    if service_active; then
      die "service $SERVICE did not stop"
    fi
  elif [[ "$HOT" -eq 1 ]]; then
    warn "hot backup requested: SQLite is consistent, but blobs deleted during the copy may be missing"
  else
    die "service $SERVICE is active; use --quiesce (recommended) or --hot (explicitly inconsistent blobs)"
  fi
else
  log "service $SERVICE is not active; performing a cold backup"
fi

STAGE="$(mktemp -d "$DEST/.lanchat-backup-$STAMP.XXXXXX")"
mkdir -p -- "$STAGE/blobs" "$STAGE/tls" "$STAGE/config"

log "SQLite .backup -> $STAGE/$DB_FILE"
sqlite3 "$DB_PATH" <<SQL
.timeout 5000
.backup '$STAGE/$DB_FILE'
SQL

integrity="$(sqlite3 "$STAGE/$DB_FILE" 'PRAGMA integrity_check;')"
[[ "$integrity" == "ok" ]] || die "backup database integrity_check failed: $integrity"

schema_version="$(sqlite3 "$STAGE/$DB_FILE" 'SELECT COALESCE(MAX(version), 0) FROM schema_migrations;')"
settings_row="$(sqlite3 -separator '|' "$STAGE/$DB_FILE" \
  'SELECT quota_bytes, daily_extra_quota_bytes, cleanup_bytes, server_epoch, timezone, updated_at FROM settings WHERE id = 1;')"
IFS='|' read -r quota_bytes daily_extra cleanup_bytes server_epoch settings_timezone settings_updated_at <<<"$settings_row"
quota_bytes="${quota_bytes:-0}"
daily_extra="${daily_extra:-0}"
cleanup_bytes="${cleanup_bytes:-0}"
server_epoch="${server_epoch:-}"
settings_timezone="${settings_timezone:-}"
settings_updated_at="${settings_updated_at:-}"

users_count="$(sqlite3 "$STAGE/$DB_FILE" 'SELECT COUNT(*) FROM users;')"
chats_count="$(sqlite3 "$STAGE/$DB_FILE" 'SELECT COUNT(*) FROM chats;')"
messages_count="$(sqlite3 "$STAGE/$DB_FILE" 'SELECT COUNT(*) FROM messages;')"
blobs_db_count="$(sqlite3 "$STAGE/$DB_FILE" 'SELECT COUNT(*) FROM blobs WHERE deleted_at IS NULL;')"
snapshot_seq="$(sqlite3 "$STAGE/$DB_FILE" 'SELECT COALESCE(MAX(seq), 0) FROM events;')"

TLS_INCLUDED=false
if [[ -d "$TLS_DIR" && -n "$(find "$TLS_DIR" -type f -print -quit)" ]]; then
  log "copying TLS material from $TLS_DIR"
  cp -a --reflink=auto -- "$TLS_DIR/." "$STAGE/tls/"
  TLS_INCLUDED=true
else
  warn "TLS directory is empty or missing: $TLS_DIR"
fi

if [[ -d "$DATA_DIR/blobs" ]]; then
  log "copying blobs from $DATA_DIR/blobs"
  cp -a --reflink=auto -- "$DATA_DIR/blobs/." "$STAGE/blobs/"
else
  warn "blobs directory is missing: $DATA_DIR/blobs"
fi

CONFIG_INCLUDED=false
if [[ -d "$CONFIG_DIR" ]]; then
  log "copying configuration from $CONFIG_DIR"
  mkdir -p -- "$STAGE/config/lanchat"
  cp -a --reflink=auto -- "$CONFIG_DIR/." "$STAGE/config/lanchat/"
  CONFIG_INCLUDED=true
fi
if [[ -f "$UNIT_FILE" ]]; then
  mkdir -p -- "$STAGE/config/systemd"
  cp -a -- "$UNIT_FILE" "$STAGE/config/systemd/"
fi

binary_sha=""
binary_size=0
if [[ -f "$BINARY" ]]; then
  binary_sha="$(sha256sum "$BINARY" | awk '{print $1}')"
  binary_size="$(stat -c %s -- "$BINARY")"
fi

db_sha="$(sha256sum "$STAGE/$DB_FILE" | awk '{print $1}')"
db_size="$(stat -c %s -- "$STAGE/$DB_FILE")"
blob_files="$(find "$STAGE/blobs" -type f -printf '.' | wc -c | tr -d ' ')"
blob_bytes="$(find "$STAGE/blobs" -type f -printf '%s\n' | awk '{s += $1} END {print s + 0}')"
consistent=false
if [[ "$QUIESCED" -eq 1 || "$SERVICE_WAS_ACTIVE" -eq 0 ]]; then
  consistent=true
fi
HOSTNAME_VALUE="$(uname -n 2>/dev/null || printf 'unknown')"
CREATED_AT="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
BACKUP_ID="$(basename "$FINAL")"

json_escape() {
  local value="$1"
  value="${value//\\/\\\\}"
  value="${value//\"/\\\"}"
  value="${value//$'\n'/\\n}"
  value="${value//$'\r'/}"
  value="${value//$'\t'/\\t}"
  printf '%s' "$value"
}

log "writing manifest"
cat >"$STAGE/manifest.json" <<EOF
{
  "backup_format": 1,
  "backup_id": "$(json_escape "$BACKUP_ID")",
  "created_at": "$(json_escape "$CREATED_AT")",
  "hostname": "$(json_escape "$HOSTNAME_VALUE")",
  "data_dir": "$(json_escape "$DATA_DIR")",
  "service": "$(json_escape "$SERVICE")",
  "service_was_active": $([[ "$SERVICE_WAS_ACTIVE" -eq 1 ]] && echo true || echo false),
  "quiesced": $([[ "$QUIESCED" -eq 1 ]] && echo true || echo false),
  "consistent": $consistent,
  "database": {
    "file": "$(json_escape "$DB_FILE")",
    "schema_version": $schema_version,
    "size_bytes": $db_size,
    "sha256": "$db_sha"
  },
  "snapshot_seq": $snapshot_seq,
  "settings": {
    "quota_bytes": $quota_bytes,
    "daily_extra_quota_bytes": $daily_extra,
    "cleanup_bytes": $cleanup_bytes,
    "server_epoch": "$(json_escape "$server_epoch")",
    "timezone": "$(json_escape "$settings_timezone")",
    "updated_at": "$(json_escape "$settings_updated_at")"
  },
  "counts": {
    "users": $users_count,
    "chats": $chats_count,
    "messages": $messages_count,
    "blobs_active": $blobs_db_count,
    "blob_files": $blob_files
  },
  "blobs": {
    "files": $blob_files,
    "bytes": $blob_bytes
  },
  "tls_included": $TLS_INCLUDED,
  "config_included": $CONFIG_INCLUDED,
  "binary": {
    "path": "$(json_escape "$BINARY")",
    "sha256": "$binary_sha",
    "size_bytes": $binary_size
  },
  "checksums_file": "SHA256SUMS",
  "notes": "$([[ "$consistent" == true ]] && echo 'Consistent database and blob snapshot.' || echo 'Hot backup: SQLite is consistent; blobs may race with deletion. Prefer --quiesce.')"
}
EOF

log "computing SHA-256 checksums"
(
  cd "$STAGE"
  find . -type f ! -name SHA256SUMS -print0 | LC_ALL=C sort -z | xargs -0 -r sha256sum >SHA256SUMS
  sha256sum -c --quiet SHA256SUMS
)

chmod -R u+rwX,go-rwx -- "$STAGE"
mv -- "$STAGE" "$FINAL"
STAGE=""
SUCCESS=1

ln -sfn -- "$(basename "$FINAL")" "$DEST/latest" 2>/dev/null || warn "could not create $DEST/latest symlink"

prune_old() {
  local count=0 line path
  while IFS= read -r line; do
    count=$((count + 1))
    if ((count > KEEP)); then
      path="${line#* }"
      log "removing old backup: $path"
      rm -rf -- "$path"
    fi
  done < <(find "$DEST" -mindepth 1 -maxdepth 1 -type d -name 'lanchat-backup-*' -printf '%T@ %p\n' | sort -nr)
}
prune_old || warn "retention cleanup failed; old backups were not removed"

log "backup complete: $FINAL"
log "manifest: $FINAL/manifest.json"
log "verify:   (cd '$FINAL' && sha256sum -c SHA256SUMS)"
log "size:     $(du -sh -- "$FINAL" | awk '{print $1}')"

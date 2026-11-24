#!/usr/bin/env bash
#
# Update the LanChat server binary with a verified artifact.
#
# Flow:
#   1. verify SHA-256 / signed update manifest (if supplied);
#   2. create a consistent backup with --quiesce;
#   3. save the current binary for rollback;
#   4. atomically replace the binary and start the service (migrations run on
#      startup, as implemented by lanchat-server);
#   5. poll /api/v1/health;
#   6. on failure, restore the previous binary and restart.
#
# Migrations are not reversible by this script. If the new binary fails after
# applying a schema migration and the old binary cannot read the new schema,
# restore the backup using deploy/restore.md.

set -euo pipefail
umask 027

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

SERVICE="lanchat"
INSTALL_BIN="/opt/lanchat/bin/lanchat-server"
DATA_DIR="/var/lib/lanchat"
ENV_FILE="/etc/lanchat/lanchat.env"
UNIT_FILE="/etc/systemd/system/lanchat.service"
BACKUP_BIN_DIR="/var/backups/lanchat/bin"
BACKUP_DIR=""
SKIP_BACKUP=0
KEEP=14
BINARY=""
EXPECTED_SHA256=""
MANIFEST=""
ARTIFACT_NAME=""
PUBKEY=""
SIGNATURE=""
REQUIRE_SIGNATURE=0
ALLOW_UNVERIFIED=0
HEALTH_URL="https://127.0.0.1:8443/api/v1/health"
CA_FILE="/var/lib/lanchat/tls/ca.crt"
HEALTH_TIMEOUT=90
INSECURE_HEALTH=0
OLD_BIN=""
SWITCH_ATTEMPTED=0
SUCCESS=0
LOCK_FILE="${LANCHAT_LOCK_DIR:-/run/lock}/lanchat-update.lock"

log() {
  printf '[lanchat-update] %s\n' "$*"
  if command -v logger >/dev/null 2>&1; then
    logger -t lanchat-update -- "$*" 2>/dev/null || true
  fi
}
warn() {
  printf '[lanchat-update] WARNING: %s\n' "$*" >&2
  if command -v logger >/dev/null 2>&1; then
    logger -t lanchat-update -p user.warning -- "WARNING: $*" 2>/dev/null || true
  fi
}
die() { printf '[lanchat-update] ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'EOF'
Usage: sudo ./update-server.sh --binary PATH --backup-dir DIR [options]

Update the LanChat server binary with rollback. Run as root.

Required:
  --binary PATH            new linux/amd64 lanchat-server binary
  --backup-dir DIR         destination on a separate disk/NAS for the
                           pre-update backup

Integrity (one is required unless --allow-unverified):
  --sha256 HEX             expected SHA-256 (64 hex characters)
  --manifest FILE          update manifest JSON (see update-manifest.example.json)

Options:
  --artifact-name NAME     artifact name inside the manifest (if several)
  --pubkey FILE            public key for an openssl-detached signature
  --signature FILE         detached signature file (default: manifest field)
  --require-signature      fail if the manifest has no real signature
  --allow-unverified       accept an unverified binary (lab only; dangerous)
  --keep N                 keep the newest N backups (default: 14)
  --skip-backup            skip the pre-update backup (lab only)
  --health-url URL         default: https://127.0.0.1:8443/api/v1/health
  --ca-file FILE           CA for the HTTPS health check
                           default: /var/lib/lanchat/tls/ca.crt
  --insecure-health        use curl -k for the health check (lab only)
  --health-timeout SEC     total health wait (default: 90)
  -h, --help               show this help

Examples:
  sudo ./update-server.sh \
    --binary ./lanchat-server-0.2.0 \
    --sha256 0123... \
    --backup-dir /mnt/backup/lanchat

  sudo ./update-server.sh \
    --binary ./lanchat-server-0.2.0 \
    --manifest ./update-manifest.json \
    --pubkey ./release.pub \
    --require-signature \
    --backup-dir /mnt/backup/lanchat

The script installs the same /opt/lanchat/bin/lanchat-server path and keeps
the previous binary in /var/backups/lanchat/bin/ for a manual rollback.
EOF
}

need_value() {
  [[ $# -ge 2 && -n $2 ]] || die "option $1 requires a value"
}

while (($#)); do
  case "$1" in
    --binary)            need_value "$@"; BINARY="$2"; shift 2 ;;
    --sha256)            need_value "$@"; EXPECTED_SHA256="$2"; shift 2 ;;
    --manifest)          need_value "$@"; MANIFEST="$2"; shift 2 ;;
    --artifact-name)     need_value "$@"; ARTIFACT_NAME="$2"; shift 2 ;;
    --pubkey)            need_value "$@"; PUBKEY="$2"; shift 2 ;;
    --signature)         need_value "$@"; SIGNATURE="$2"; shift 2 ;;
    --require-signature) REQUIRE_SIGNATURE=1; shift ;;
    --allow-unverified)  ALLOW_UNVERIFIED=1; shift ;;
    --backup-dir)        need_value "$@"; BACKUP_DIR="$2"; shift 2 ;;
    --keep)              need_value "$@"; KEEP="$2"; shift 2 ;;
    --skip-backup)       SKIP_BACKUP=1; shift ;;
    --health-url)        need_value "$@"; HEALTH_URL="$2"; shift 2 ;;
    --ca-file)           need_value "$@"; CA_FILE="$2"; shift 2 ;;
    --insecure-health)   INSECURE_HEALTH=1; shift ;;
    --health-timeout)    need_value "$@"; HEALTH_TIMEOUT="$2"; shift 2 ;;
    -h|--help)           usage; exit 0 ;;
    *)                   die "unknown option: $1 (use --help)" ;;
  esac
done

[[ ${EUID:-$(id -u)} -eq 0 ]] || die "run as root (sudo $0 ...)"
[[ -n "$BINARY" ]] || die "--binary is required"
[[ -f "$BINARY" ]] || die "binary does not exist: $BINARY"
[[ -r "$BINARY" ]] || die "binary is not readable: $BINARY"
[[ -f "$UNIT_FILE" ]] || die "unit not found: $UNIT_FILE (run install-lanchat-server.sh first)"
[[ -f "$INSTALL_BIN" ]] || die "installed binary not found: $INSTALL_BIN (run install-lanchat-server.sh first)"
[[ "$KEEP" =~ ^[1-9][0-9]*$ ]] || die "--keep must be a positive integer"
[[ "$HEALTH_TIMEOUT" =~ ^[1-9][0-9]*$ ]] || die "--health-timeout must be a positive integer"
[[ "$HEALTH_URL" == http://* || "$HEALTH_URL" == https://* ]] || die "--health-url must start with http:// or https://"

BINARY="$(realpath -m -- "$BINARY")"
if [[ -n "$EXPECTED_SHA256" ]]; then
  [[ "$EXPECTED_SHA256" =~ ^[0-9a-fA-F]{64}$ ]] || die "--sha256 must be 64 hex characters"
fi
if [[ "$SKIP_BACKUP" -eq 0 && -z "$BACKUP_DIR" ]]; then
  die "--backup-dir is required (or --skip-backup for a lab)"
fi
if [[ "$REQUIRE_SIGNATURE" -eq 1 && -z "$MANIFEST" ]]; then
  die "--require-signature requires --manifest"
fi
if [[ -n "$PUBKEY$SIGNATURE" && -z "$MANIFEST" ]]; then
  die "--pubkey/--signature require --manifest"
fi

for cmd in curl sha256sum install systemctl flock realpath od tr awk mktemp cp chmod chown date; do
  command -v "$cmd" >/dev/null 2>&1 || die "required command not found: $cmd"
done

magic="$(od -An -tx1 -N4 "$BINARY" | tr -d ' \n')"
[[ "$magic" == "7f454c46" ]] || die "not a Linux ELF binary: $BINARY"

actual_sha="$(sha256sum "$BINARY" | awk '{print $1}')"
if [[ -n "$MANIFEST" ]]; then
  [[ -f "$MANIFEST" ]] || die "manifest not found: $MANIFEST"
  verify_args=(--manifest "$MANIFEST" --artifact "$BINARY" --print-sha256 --product lanchat-server)
  [[ -n "$ARTIFACT_NAME" ]] && verify_args+=(--artifact-name "$ARTIFACT_NAME")
  [[ -n "$PUBKEY" ]] && verify_args+=(--pubkey "$PUBKEY")
  [[ -n "$SIGNATURE" ]] && verify_args+=(--signature "$SIGNATURE")
  [[ "$REQUIRE_SIGNATURE" -eq 1 ]] && verify_args+=(--require-signature)
  manifest_sha="$(bash "$SCRIPT_DIR/verify-update-manifest.sh" "${verify_args[@]}")" \
    || die "update manifest verification failed"
  [[ "${manifest_sha,,}" == "${actual_sha,,}" ]] || die "manifest SHA-256 does not match the binary"
  if [[ -n "$EXPECTED_SHA256" && "${EXPECTED_SHA256,,}" != "${manifest_sha,,}" ]]; then
    die "--sha256 and the manifest declare different hashes"
  fi
  EXPECTED_SHA256="$manifest_sha"
  log "manifest verified for $BINARY"
elif [[ -z "$EXPECTED_SHA256" && "$ALLOW_UNVERIFIED" -eq 0 ]]; then
  die "provide --sha256 or --manifest; use --allow-unverified only in a lab"
fi

if [[ -n "$EXPECTED_SHA256" ]]; then
  [[ "${actual_sha,,}" == "${EXPECTED_SHA256,,}" ]] || die "SHA-256 mismatch: got $actual_sha"
  log "SHA-256 OK: $actual_sha"
else
  warn "binary is NOT verified (--allow-unverified)"
fi

exec 9>"$LOCK_FILE"
flock -n 9 || die "another update is already running (lock: $LOCK_FILE)"

if [[ "$SKIP_BACKUP" -eq 1 ]]; then
  warn "pre-update backup skipped (--skip-backup); rollback of data is not possible"
else
  BACKUP_DIR="$(realpath -m -- "$BACKUP_DIR")"
  log "creating consistent pre-update backup in $BACKUP_DIR"
  if ! bash "$SCRIPT_DIR/backup.sh" --dest "$BACKUP_DIR" --keep "$KEEP" --quiesce; then
    die "pre-update backup failed; update aborted"
  fi
fi

STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
install -d -m 0700 -o root -g root "$BACKUP_BIN_DIR"
old_sha="$(sha256sum "$INSTALL_BIN" | awk '{print $1}')"
OLD_BIN="$BACKUP_BIN_DIR/lanchat-server-${STAMP}-${old_sha:0:12}"
cp -a -- "$INSTALL_BIN" "$OLD_BIN"
chmod 0700 "$OLD_BIN"
log "saved rollback binary: $OLD_BIN"

rollback() {
  local rc=$?
  trap - EXIT
  if [[ "$SUCCESS" -eq 0 && "$SWITCH_ATTEMPTED" -eq 1 ]]; then
    warn "update failed (exit $rc); attempting rollback"
    if [[ -n "$OLD_BIN" && -f "$OLD_BIN" ]]; then
      if install -m 0755 -o root -g root "$OLD_BIN" "$INSTALL_BIN"; then
        log "previous binary restored"
      else
        warn "could not restore previous binary; copy manually: $OLD_BIN -> $INSTALL_BIN"
      fi
    fi
    if systemctl is-active --quiet "$SERVICE"; then
      systemctl restart "$SERVICE" || warn "service restart with the previous binary failed"
    else
      systemctl start "$SERVICE" || warn "service start with the previous binary failed"
    fi
    if systemctl is-active --quiet "$SERVICE"; then
      log "service $SERVICE is running with the previous binary"
    else
      warn "service did not start; inspect: journalctl -u $SERVICE -n 100"
    fi
  fi
  exit "$rc"
}
trap rollback EXIT

SWITCH_ATTEMPTED=1
if systemctl is-active --quiet "$SERVICE"; then
  log "stopping $SERVICE"
  systemctl stop "$SERVICE"
fi

new_tmp="$(mktemp "/opt/lanchat/bin/.lanchat-server.XXXXXX")"
install -m 0755 -o root -g root "$BINARY" "$new_tmp"
mv -f -- "$new_tmp" "$INSTALL_BIN"
chown root:root "$INSTALL_BIN"
chmod 0755 "$INSTALL_BIN"
log "installed new binary: $INSTALL_BIN"

log "starting $SERVICE (database migrations run at startup)"
if ! systemctl start "$SERVICE"; then
  systemctl --no-pager --full status "$SERVICE" || true
  journalctl -u "$SERVICE" -n 60 --no-pager || true
  die "failed to start $SERVICE"
fi

health_check() {
  local args=(-fsS --max-time 5)
  if [[ "$HEALTH_URL" == https://* ]]; then
    if [[ -r "$CA_FILE" ]]; then
      args+=(--cacert "$CA_FILE")
    elif [[ "$INSECURE_HEALTH" -eq 1 ]]; then
      args+=(-k)
    else
      warn "CA file is not readable: $CA_FILE (use --ca-file or --insecure-health in a lab)"
      return 1
    fi
  fi
  curl "${args[@]}" "$HEALTH_URL" >/dev/null 2>&1
}

log "waiting for health: $HEALTH_URL"
if ! health_check; then
  waited=0
  while ((waited < HEALTH_TIMEOUT)); do
    sleep 2
    waited=$((waited + 2))
    if health_check; then
      break
    fi
    if ! systemctl is-active --quiet "$SERVICE"; then
      journalctl -u "$SERVICE" -n 60 --no-pager || true
      die "service $SERVICE stopped during health wait"
    fi
  done
fi
if ! health_check; then
  systemctl --no-pager --full status "$SERVICE" || true
  journalctl -u "$SERVICE" -n 80 --no-pager || true
  die "new binary did not become healthy within ${HEALTH_TIMEOUT}s"
fi

info_url="${HEALTH_URL%/health}/server/info"
server_version=""
if [[ "$info_url" == http://* || "$info_url" == https://* ]]; then
  info_args=(-fsS --max-time 5)
  if [[ "$info_url" == https://* ]]; then
    if [[ -r "$CA_FILE" ]]; then
      info_args+=(--cacert "$CA_FILE")
    elif [[ "$INSECURE_HEALTH" -eq 1 ]]; then
      info_args+=(-k)
    fi
  fi
  info_json="$(curl "${info_args[@]}" "$info_url" 2>/dev/null || true)"
  server_version="$(printf '%s' "$info_json" \
    | sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' \
    | head -n 1 || true)"
fi

SUCCESS=1
trap - EXIT
log "update complete"
log "binary:   $BINARY"
log "sha256:   $actual_sha"
log "rollback: $OLD_BIN"
[[ -n "$server_version" ]] && log "server version reported by /server/info: $server_version"
if [[ "$SKIP_BACKUP" -eq 0 ]]; then
  log "backup:   $BACKUP_DIR/latest"
fi
log "check:    systemctl status $SERVICE && journalctl -u $SERVICE -n 100"

#!/usr/bin/env bash
#
# Install or update the LanChat server on a systemd Linux host.
#
# Layout:
#   /opt/lanchat/bin/lanchat-server      binary
#   /var/lib/lanchat                     database, blobs, TLS CA/keys
#   /etc/lanchat/lanchat.env             effective runtime environment
#   /etc/lanchat/config.toml             reserved documentation (not parsed yet)
#   /etc/systemd/system/lanchat.service  systemd unit
#
# The script is idempotent: it never deletes the data directory, never
# regenerates TLS keys, and preserves an existing lanchat.env unless
# --force-config is given.

set -euo pipefail
umask 027

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"

SERVICE="lanchat"
SERVICE_USER="lanchat"
SERVICE_GROUP="lanchat"
INSTALL_DIR="/opt/lanchat"
BIN_DIR="$INSTALL_DIR/bin"
BIN_PATH="$BIN_DIR/lanchat-server"
DATA_DIR="/var/lib/lanchat"
TLS_DIR="$DATA_DIR/tls"
CONFIG_DIR="/etc/lanchat"
ENV_FILE="$CONFIG_DIR/lanchat.env"
TOML_FILE="$CONFIG_DIR/config.toml"
UNIT_FILE="/etc/systemd/system/$SERVICE.service"
UNIT_SRC="$SCRIPT_DIR/lanchat-server.service"

BINARY_SRC=""
EXPECTED_SHA256=""
PUBLIC_HOST=""
PUBLIC_HOST_SET=0
SERVER_NAME=""
SERVER_NAME_SET=0
TIMEZONE=""
TIMEZONE_SET=0
TLS_HOSTS=""
HTTP_ADDR="127.0.0.1:8080"
HTTPS_ADDR=":8443"
TLS_MODE="on"
FORCE_CONFIG=0
START=1
ENABLE=1
PRINT_TOKEN=1

log() { printf '[lanchat-install] %s\n' "$*"; }
warn() { printf '[lanchat-install] WARNING: %s\n' "$*" >&2; }
die() { printf '[lanchat-install] ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'EOF'
Usage: sudo ./install-lanchat-server.sh --binary PATH [options]

Install or update the LanChat server for systemd. Run as root.

Required on first install:
  --binary PATH           built linux/amd64 lanchat-server binary
                           (auto-detected in server/bin/ or server/ if omitted)

Recommended:
  --sha256 HEX            expected SHA-256 of the binary (64 hex characters)
  --public-host HOST      LAN hostname/IP advertised in QR and CA URL
                           (default: hostname -f, else hostname)
  --server-name NAME      display name shown by clients (default: hostname)
  --timezone TZ           IANA timezone, for example Europe/Moscow
                           (default: timedatectl, else UTC)
  --tls-hosts LIST        extra comma-separated DNS names/IPs for certificate SAN
  --tls-mode MODE         on | auto | off (default: on)
                           off disables HTTPS and Android QR pairing

Other options:
  --http-addr ADDR        HTTP listen address (default: 127.0.0.1:8080)
  --https-addr ADDR       HTTPS listen address (default: :8443)
  --force-config          rewrite lanchat.env/config.toml, keeping .bak copies
  --no-start              install files but do not start/restart the service
  --no-enable             do not enable the service at boot
  --no-print-token        do not read the first-run bootstrap token from journal
  -h, --help              show this help

Examples:
  sudo ./install-lanchat-server.sh \
    --binary ../server/bin/lanchat-server \
    --sha256 "$(sha256sum ../server/bin/lanchat-server | cut -d' ' -f1)" \
    --public-host lanchat.office.local \
    --server-name "Офис" \
    --timezone Europe/Moscow

The first administrator is created with the one-time bootstrap token printed
by the server on first start. It is also stored in the systemd journal:
  journalctl -u lanchat -o cat | grep -A2 'BOOTSTRAP TOKEN'

No secret is written by this script. Keep /var/lib/lanchat and backups
root/lanchat-only: they contain the CA private key, session hashes and files.
EOF
}

need_value() {
  [[ $# -ge 2 && -n $2 ]] || die "option $1 requires a value"
}

while (($#)); do
  case "$1" in
    --binary)          need_value "$@"; BINARY_SRC="$2"; shift 2 ;;
    --sha256)          need_value "$@"; EXPECTED_SHA256="$2"; shift 2 ;;
    --public-host)     need_value "$@"; PUBLIC_HOST="$2"; PUBLIC_HOST_SET=1; shift 2 ;;
    --server-name)     need_value "$@"; SERVER_NAME="$2"; SERVER_NAME_SET=1; shift 2 ;;
    --timezone)        need_value "$@"; TIMEZONE="$2"; TIMEZONE_SET=1; shift 2 ;;
    --tls-hosts)       need_value "$@"; TLS_HOSTS="$2"; shift 2 ;;
    --tls-mode)        need_value "$@"; TLS_MODE="$2"; shift 2 ;;
    --http-addr)       need_value "$@"; HTTP_ADDR="$2"; shift 2 ;;
    --https-addr)      need_value "$@"; HTTPS_ADDR="$2"; shift 2 ;;
    --force-config)    FORCE_CONFIG=1; shift ;;
    --no-start)        START=0; shift ;;
    --no-enable)       ENABLE=0; shift ;;
    --no-print-token)  PRINT_TOKEN=0; shift ;;
    -h|--help)         usage; exit 0 ;;
    *)                 die "unknown option: $1 (use --help)" ;;
  esac
done

[[ ${EUID:-$(id -u)} -eq 0 ]] || die "run as root (sudo $0 ...)"

for cmd in install useradd groupadd getent id od tr sha256sum mktemp cmp date uname; do
  command -v "$cmd" >/dev/null 2>&1 || die "required command not found: $cmd"
done

case "$TLS_MODE" in
  on|auto|off) ;;
  *) die "--tls-mode must be on, auto or off" ;;
esac

[[ "$HTTP_ADDR" == *:* ]] || die "--http-addr must contain host:port"
[[ "$HTTPS_ADDR" == *:* ]] || die "--https-addr must contain host:port"
http_port="${HTTP_ADDR##*:}"
https_port="${HTTPS_ADDR##*:}"
[[ "$http_port" =~ ^[0-9]+$ ]] || die "bad HTTP port in $HTTP_ADDR"
[[ "$https_port" =~ ^[0-9]+$ ]] || die "bad HTTPS port in $HTTPS_ADDR"
if [[ "$TLS_MODE" != "off" && "$HTTP_ADDR" == "$HTTPS_ADDR" ]]; then
  die "HTTP and HTTPS listen addresses must differ"
fi

for value in "$PUBLIC_HOST" "$SERVER_NAME" "$TLS_HOSTS"; do
  [[ "$value" != *$'\n'* && "$value" != *$'\r'* ]] || die "newlines are not allowed in configuration values"
done

if [[ -z "$BINARY_SRC" ]]; then
  for candidate in \
    "$PROJECT_DIR/server/bin/lanchat-server" \
    "$PROJECT_DIR/server/lanchat-server" \
    "$PROJECT_DIR/bin/lanchat-server"; do
    if [[ -f "$candidate" ]]; then
      BINARY_SRC="$candidate"
      break
    fi
  done
fi
[[ -n "$BINARY_SRC" ]] || die "binary not found; build it (cd server && go build -o bin/lanchat-server ./cmd/lanchat-server) or pass --binary PATH"
[[ -f "$BINARY_SRC" ]] || die "binary does not exist: $BINARY_SRC"
[[ -r "$BINARY_SRC" ]] || die "binary is not readable: $BINARY_SRC"
[[ -f "$UNIT_SRC" ]] || die "unit file is missing next to the script: $UNIT_SRC"

if [[ -n "$EXPECTED_SHA256" ]]; then
  [[ "$EXPECTED_SHA256" =~ ^[0-9a-fA-F]{64}$ ]] || die "--sha256 must be 64 hex characters"
  actual_sha="$(sha256sum "$BINARY_SRC" | awk '{print $1}')"
  [[ "${actual_sha,,}" == "${EXPECTED_SHA256,,}" ]] || die "SHA-256 mismatch: got $actual_sha"
  log "SHA-256 OK: $actual_sha"
fi

magic="$(od -An -tx1 -N4 "$BINARY_SRC" | tr -d ' \n')"
[[ "$magic" == "7f454c46" ]] || die "not a Linux ELF binary: $BINARY_SRC"

if [[ "$PUBLIC_HOST_SET" -eq 0 ]]; then
  PUBLIC_HOST="$(hostname -f 2>/dev/null || uname -n 2>/dev/null || true)"
fi
if [[ "$SERVER_NAME_SET" -eq 0 ]]; then
  SERVER_NAME="$(uname -n 2>/dev/null || true)"
  [[ -n "$SERVER_NAME" ]] || SERVER_NAME="LanChat"
fi
if [[ "$TIMEZONE_SET" -eq 0 ]]; then
  TIMEZONE="$(timedatectl show --property=Timezone --value 2>/dev/null || true)"
  [[ -n "$TIMEZONE" ]] || TIMEZONE="UTC"
fi
case "$TIMEZONE" in
  Local|UTC) ;;
  /*|*..*) die "invalid timezone: $TIMEZONE" ;;
  *) [[ -e "/usr/share/zoneinfo/$TIMEZONE" ]] || warn "timezone $TIMEZONE is not present in /usr/share/zoneinfo; the server embeds tzdata and may still accept it" ;;
esac

case "$PUBLIC_HOST" in
  localhost|127.*|::1|"")
    warn "LANCHAT_PUBLIC_HOST is '$PUBLIC_HOST'; Android QR/ca_url may point to loopback. Pass --public-host with the LAN IP or DNS name."
    ;;
esac

if ! getent group "$SERVICE_GROUP" >/dev/null 2>&1; then
  log "creating system group $SERVICE_GROUP"
  groupadd --system "$SERVICE_GROUP"
fi

if ! id -u "$SERVICE_USER" >/dev/null 2>&1; then
  nologin="$(command -v nologin || true)"
  [[ -n "$nologin" ]] || nologin="/bin/false"
  log "creating system user $SERVICE_USER"
  useradd --system --gid "$SERVICE_GROUP" --home-dir "$DATA_DIR" \
    --shell "$nologin" --no-create-home "$SERVICE_USER"
else
  log "user $SERVICE_USER already exists; leaving it unchanged"
fi

log "creating directories"
install -d -m 0755 -o root -g root "$INSTALL_DIR" "$BIN_DIR"
install -d -m 0700 -o "$SERVICE_USER" -g "$SERVICE_GROUP" "$DATA_DIR"
install -d -m 0750 -o root -g "$SERVICE_GROUP" "$CONFIG_DIR"
[[ -d "$TLS_DIR" ]] || install -d -m 0700 -o "$SERVICE_USER" -g "$SERVICE_GROUP" "$TLS_DIR"

# Keep the operator runbooks/scripts available next to the binary. The unit's
# Documentation= points at /opt/lanchat/README.md.
install -d -m 0755 -o root -g root "$INSTALL_DIR/deploy"
if [[ -f "$SCRIPT_DIR/README.md" ]]; then
  install -m 0644 -o root -g root "$SCRIPT_DIR/README.md" "$INSTALL_DIR/README.md"
fi
for helper in backup.sh update-server.sh verify-update-manifest.sh; do
  if [[ -f "$SCRIPT_DIR/$helper" ]]; then
    install -m 0755 -o root -g root "$SCRIPT_DIR/$helper" "$INSTALL_DIR/deploy/$helper"
  fi
done
for doc in restore.md update-manifest.example.json; do
  if [[ -f "$SCRIPT_DIR/$doc" ]]; then
    install -m 0644 -o root -g root "$SCRIPT_DIR/$doc" "$INSTALL_DIR/deploy/$doc"
  fi
done

backup_file() {
  local file="$1" stamp="$2"
  [[ -e "$file" ]] || return 0
  cp -a "$file" "$file.bak.$stamp"
  log "backup: $file -> $file.bak.$stamp"
}

env_quote() {
  local value="$1"
  value="${value//\\/\\\\}"
  value="${value//\"/\\\"}"
  value="${value//$'\r'/}"
  value="${value//$'\n'/ }"
  printf '"%s"' "$value"
}

toml_escape() {
  local value="$1"
  value="${value//\\/\\\\}"
  value="${value//\"/\\\"}"
  value="${value//$'\r'/}"
  value="${value//$'\n'/ }"
  printf '%s' "$value"
}

write_env_file() {
  local tmp
  tmp="$(mktemp "$CONFIG_DIR/.lanchat.env.XXXXXX")"
  {
    cat <<EOF
# Generated by install-lanchat-server.sh. Effective systemd configuration.
# The current server reads environment variables only; see deploy/README.md.
# File is root:$SERVICE_GROUP 0640 because it may contain a bootstrap token.
LANCHAT_DATA_DIR=$(env_quote "$DATA_DIR")
LANCHAT_TLS_DIR=$(env_quote "$TLS_DIR")
LANCHAT_HTTP_ADDR=$(env_quote "$HTTP_ADDR")
LANCHAT_HTTPS_ADDR=$(env_quote "$HTTPS_ADDR")
LANCHAT_TLS=$(env_quote "$TLS_MODE")
LANCHAT_PUBLIC_HOST=$(env_quote "$PUBLIC_HOST")
LANCHAT_TLS_HOSTS=$(env_quote "$TLS_HOSTS")
LANCHAT_SERVER_NAME=$(env_quote "$SERVER_NAME")
LANCHAT_TIMEZONE=$(env_quote "$TIMEZONE")
LANCHAT_PAIRING_TTL="10m"

# Do not put a permanent bootstrap token here. If you must use one, uncomment
# the next line, set a random value, run `systemctl restart lanchat`, create
# the first administrator, then remove the line and restart again.
#LANCHAT_BOOTSTRAP_TOKEN=
EOF
  } >"$tmp"
  chown root:"$SERVICE_GROUP" "$tmp"
  chmod 0640 "$tmp"
  mv -f "$tmp" "$ENV_FILE"
}

write_toml_file() {
  local tmp
  tmp="$(mktemp "$CONFIG_DIR/.config.toml.XXXXXX")"
  {
    cat <<EOF
# RESERVED / INFORMATIONAL FILE.
#
# The current lanchat-server binary (0.1.x) reads environment variables ONLY.
# It does NOT parse this file. The effective runtime configuration is:
#     $ENV_FILE
# Edit that file and run: systemctl restart lanchat
#
# This TOML layout documents the intended /etc/lanchat/config.toml from
# docs/05-platforms.md and can be adopted when the server learns TOML.
# Generated at $(date -u +%Y-%m-%dT%H:%M:%SZ).

[server]
data_dir = "$(toml_escape "$DATA_DIR")"
http_addr = "$(toml_escape "$HTTP_ADDR")"
https_addr = "$(toml_escape "$HTTPS_ADDR")"
server_name = "$(toml_escape "$SERVER_NAME")"
timezone = "$(toml_escape "$TIMEZONE")"

[tls]
mode = "$(toml_escape "$TLS_MODE")"
dir = "$(toml_escape "$TLS_DIR")"
public_host = "$(toml_escape "$PUBLIC_HOST")"
hosts = "$(toml_escape "$TLS_HOSTS")"
EOF
  } >"$tmp"
  chown root:"$SERVICE_GROUP" "$tmp"
  chmod 0640 "$tmp"
  mv -f "$tmp" "$TOML_FILE"
}

stamp="$(date -u +%Y%m%dT%H%M%SZ)"
if [[ -e "$ENV_FILE" && "$FORCE_CONFIG" -eq 0 ]]; then
  log "preserving existing $ENV_FILE (use --force-config to rewrite)"
else
  if [[ -e "$ENV_FILE" ]]; then
    backup_file "$ENV_FILE" "$stamp"
  fi
  write_env_file
  log "wrote $ENV_FILE"
fi

if [[ -e "$TOML_FILE" && "$FORCE_CONFIG" -eq 0 ]]; then
  log "preserving existing $TOML_FILE (informational only)"
else
  if [[ -e "$TOML_FILE" ]]; then
    backup_file "$TOML_FILE" "$stamp"
  fi
  write_toml_file
  log "wrote $TOML_FILE (informational; not parsed by the current server)"
fi

log "installing binary"
tmp_bin="$(mktemp "$BIN_DIR/.lanchat-server.XXXXXX")"
install -m 0755 -o root -g root "$BINARY_SRC" "$tmp_bin"
mv -f "$tmp_bin" "$BIN_PATH"
chown root:root "$BIN_PATH"
chmod 0755 "$BIN_PATH"

if [[ -f "$UNIT_FILE" ]] && ! cmp -s "$UNIT_SRC" "$UNIT_FILE"; then
  backup_file "$UNIT_FILE" "$stamp"
fi
install -m 0644 -o root -g root "$UNIT_SRC" "$UNIT_FILE"
log "installed $UNIT_FILE"

if ! command -v systemctl >/dev/null 2>&1; then
  if [[ "$START" -eq 1 || "$ENABLE" -eq 1 ]]; then
    die "systemctl not found; use --no-start --no-enable on non-systemd images"
  fi
else
  systemctl daemon-reload
  if [[ "$ENABLE" -eq 1 ]]; then
    systemctl enable "$SERVICE" >/dev/null
    log "enabled $SERVICE at boot"
  fi
fi

health_host="$http_port"
http_host="${HTTP_ADDR%:*}"
http_host="${http_host#[}"
http_host="${http_host%]}"
case "$http_host" in
  ""|0.0.0.0|"::"|"*") health_host="127.0.0.1" ;;
  *) health_host="$http_host" ;;
esac
[[ "$health_host" == *:* && "$health_host" != \[*\] ]] && health_host="[$health_host]"
health_url="http://$health_host:$http_port/api/v1/health"
https_host="$https_port"
raw_https_host="${HTTPS_ADDR%:*}"
raw_https_host="${raw_https_host#[}"
raw_https_host="${raw_https_host%]}"
case "$raw_https_host" in
  ""|0.0.0.0|"::"|"*") https_host="127.0.0.1" ;;
  *) https_host="$raw_https_host" ;;
esac
[[ "$https_host" == *:* && "$https_host" != \[*\] ]] && https_host="[$https_host]"
https_url="https://$https_host:$https_port/api/v1/health"

wait_health() {
  command -v curl >/dev/null 2>&1 || {
    warn "curl not found; skipping HTTP health check"
    return 0
  }
  local attempt
  for attempt in $(seq 1 30); do
    if curl -fsS --max-time 2 "$health_url" >/dev/null 2>&1; then
      return 0
    fi
    sleep 1
  done
  return 1
}

started_at="$(date '+%Y-%m-%d %H:%M:%S')"
if [[ "$START" -eq 1 ]]; then
  was_active=0
  if systemctl is-active --quiet "$SERVICE"; then
    was_active=1
  fi
  if [[ "$was_active" -eq 1 ]]; then
    log "restarting $SERVICE to apply the binary/unit"
    if ! systemctl restart "$SERVICE"; then
      systemctl --no-pager --full status "$SERVICE" || true
      journalctl -u "$SERVICE" -n 30 --no-pager || true
      die "failed to restart $SERVICE"
    fi
  else
    log "starting $SERVICE"
    if ! systemctl start "$SERVICE"; then
      systemctl --no-pager --full status "$SERVICE" || true
      journalctl -u "$SERVICE" -n 30 --no-pager || true
      die "failed to start $SERVICE"
    fi
  fi

  if ! wait_health; then
    systemctl --no-pager --full status "$SERVICE" || true
    journalctl -u "$SERVICE" -n 40 --no-pager || true
    die "service did not become healthy at $health_url"
  fi
  log "health OK: $health_url"

  if [[ "$TLS_MODE" != "off" ]]; then
    if [[ -r "$TLS_DIR/ca.crt" ]] && command -v curl >/dev/null 2>&1; then
      if curl -fsS --max-time 5 --cacert "$TLS_DIR/ca.crt" "$https_url" >/dev/null 2>&1; then
        log "HTTPS health OK: $https_url"
      else
        warn "HTTPS health check failed at $https_url (certificate SAN/port/firewall?)"
      fi
    fi
  fi
else
  log "service not started (--no-start); start it with: systemctl start $SERVICE"
fi

printf '\n'
printf '%s\n' '------------------------------------------------------------'
printf '%s\n' ' LanChat server installed'
printf '  Binary:       %s\n' "$BIN_PATH"
printf '  Data:         %s  (never rewritten by this script)\n' "$DATA_DIR"
printf '  Config:       %s (effective)\n' "$ENV_FILE"
printf '  TOML (info):  %s (not parsed yet)\n' "$TOML_FILE"
printf '  Unit:         %s\n' "$UNIT_FILE"
printf '  HTTP:         %s (keep loopback/firewalled)\n' "$HTTP_ADDR"
printf '  HTTPS:        %s\n' "$HTTPS_ADDR"
printf '  CA:           %s\n' "$TLS_DIR/ca.crt"
if [[ -r "$TLS_DIR/server.crt" ]] && command -v openssl >/dev/null 2>&1; then
  fingerprint="$(openssl x509 -in "$TLS_DIR/server.crt" -noout -fingerprint -sha256 2>/dev/null || true)"
  [[ -n "$fingerprint" ]] && printf '  Fingerprint:  %s\n' "${fingerprint#*=}"
fi
printf '%s\n' '------------------------------------------------------------'

if [[ "$TLS_MODE" != "off" ]]; then
  printf 'Firewall: allow TCP/%s only from the LAN. Example (do not run blindly):\n' "$https_port"
  printf '  ufw allow from 192.168.0.0/16 to any port %s proto tcp\n' "$https_port"
  printf '  firewall-cmd --permanent --add-port=%s/tcp && firewall-cmd --reload\n\n' "$https_port"
else
  warn "TLS is off: HTTPS and Android QR pairing are unavailable; do not use this in production"
fi

if [[ "$START" -eq 1 && "$PRINT_TOKEN" -eq 1 ]]; then
  token=""
  if command -v journalctl >/dev/null 2>&1; then
    token="$(journalctl -u "$SERVICE" --since "$started_at" -o cat --no-pager 2>/dev/null \
      | awk '/LANCHAT FIRST-RUN BOOTSTRAP TOKEN/ { getline; gsub(/^[[:space:]]+|[[:space:]]+$/, ""); if ($0 != "" && $0 !~ /^=+$/) { print; exit } }' || true)"
  fi
  if [[ -n "$token" ]]; then
    cat <<EOF
First-run bootstrap token (one-time, also in the journal):
  $token

Create the first administrator:
  curl -sS -X POST http://$health_host:$http_port/api/v1/setup/bootstrap \\
    -H 'Content-Type: application/json' \\
    -d '{"token":"$token","username":"admin","password":"CHANGE-ME-10+","full_name":"Администратор"}'

The token is invalidated after the first administrator is created. Do not
paste it into tickets or chats. Delete the journal entry if policy requires:
  journalctl --rotate && journalctl --vacuum-time=1s   # affects ALL journal logs
EOF
  else
    cat <<EOF
No new bootstrap token was found in the journal. This is expected if an
administrator already exists. Otherwise inspect:
  journalctl -u $SERVICE -o cat | grep -A2 'BOOTSTRAP TOKEN'

Create the first administrator (if needed):
  curl -sS -X POST http://$health_host:$http_port/api/v1/setup/bootstrap \\
    -H 'Content-Type: application/json' \\
    -d '{"token":"<TOKEN>","username":"admin","password":"CHANGE-ME-10+","full_name":"Администратор"}'
EOF
  fi
fi

printf '\nNext steps:\n'
printf '  1. Put the server CA (%s/ca.crt) on clients or download it from /api/v1/server/ca.\n' "$TLS_DIR"
printf '  2. Configure a nightly backup on a separate disk: deploy/backup.sh --quiesce --dest /mnt/backup/lanchat\n'
printf '  3. Run a restore drill before the pilot: deploy/restore.md\n'
printf '  4. Do not expose HTTP port %s outside loopback.\n' "$http_port"

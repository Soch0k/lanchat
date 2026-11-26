#!/usr/bin/env bash
# Start the LanChat server in the background.
#
# Closing the terminal does NOT stop the server: it is started with nohup and
# a PID file. Use ./stop-server.sh to stop it.
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SERVER_DIR="$ROOT/server"
BIN="$SERVER_DIR/bin/lanchat-server"

DATA_DIR="${LANCHAT_DATA_DIR:-$ROOT/runtime/server}"
LOG="${LANCHAT_SERVER_LOG:-$DATA_DIR/server.log}"
PID_FILE="$DATA_DIR/server.pid"

HTTP_ADDR="${LANCHAT_HTTP_ADDR:-127.0.0.1:8080}"
HTTPS_ADDR="${LANCHAT_HTTPS_ADDR:-0.0.0.0:8443}"
TLS_MODE="${LANCHAT_TLS:-on}"
PUBLIC_HOST="${LANCHAT_PUBLIC_HOST:-}"

say() { printf '%s\n' "$*"; }
fail() { printf 'Ошибка: %s\n' "$*" >&2; exit 1; }

mkdir -p "$DATA_DIR"
command -v curl >/dev/null 2>&1 || fail "не найден curl (нужен для health-check)"

detect_lan_ip() {
    ip -4 route get 1.1.1.1 2>/dev/null |
        awk '{for (i = 1; i <= NF; i++) if ($i == "src") { print $(i + 1); exit }}'
}

if [[ -z "$PUBLIC_HOST" ]]; then
    PUBLIC_HOST="$(detect_lan_ip || true)"
fi
if [[ -z "$PUBLIC_HOST" ]]; then
    PUBLIC_HOST="127.0.0.1"
fi
TLS_HOSTS="${LANCHAT_TLS_HOSTS:-$PUBLIC_HOST,localhost,127.0.0.1}"

# Do not start a second copy if the PID file points at a live process.
if [[ -f "$PID_FILE" ]]; then
    old_pid="$(tr -d '[:space:]' < "$PID_FILE" 2>/dev/null || true)"
    if [[ "$old_pid" =~ ^[0-9]+$ ]] && kill -0 "$old_pid" 2>/dev/null; then
        old_cmdline="$(tr '\0' ' ' < "/proc/$old_pid/cmdline" 2>/dev/null || true)"
        if [[ "$old_cmdline" == *"lanchat-server"* ]]; then
            say "Сервер уже запущен (PID $old_pid)."
            say "Лог: $LOG"
            exit 0
        fi
    fi
    rm -f "$PID_FILE"
fi

# Serialise concurrent starts, but do not require flock if it is unavailable.
if command -v flock >/dev/null 2>&1; then
    exec 9>"$DATA_DIR/.start.lock"
    flock -n 9 || fail "другой запуск сервера уже выполняется"
fi

# Rebuild only when the binary is missing or older than Go sources.
need_build=0
if [[ ! -x "$BIN" ]]; then
    need_build=1
elif [[ -n "$(find "$SERVER_DIR" -type f \( -name '*.go' -o -name '*.sql' \) -newer "$BIN" -print -quit 2>/dev/null)" ]]; then
    need_build=1
fi
if [[ "$need_build" -eq 1 ]]; then
    command -v go >/dev/null 2>&1 || fail "не найден Go; установите Go 1.27+ или положите готовый $BIN"
    say "Сборка сервера..."
    (
        cd "$SERVER_DIR"
        CGO_ENABLED=0 go build -trimpath -ldflags "-s -w" \
            -o "$BIN" ./cmd/lanchat-server
    )
fi

export LANCHAT_DATA_DIR="$DATA_DIR"
export LANCHAT_HTTP_ADDR="$HTTP_ADDR"
export LANCHAT_HTTPS_ADDR="$HTTPS_ADDR"
export LANCHAT_TLS="$TLS_MODE"
export LANCHAT_PUBLIC_HOST="$PUBLIC_HOST"
export LANCHAT_TLS_HOSTS="$TLS_HOSTS"
export LANCHAT_SERVER_NAME="${LANCHAT_SERVER_NAME:-LanChat}"

say "Запуск LanChat server..."
say "  data:  $DATA_DIR"
say "  https: $HTTPS_ADDR"
say "  host:  $PUBLIC_HOST"

# nohup keeps the server alive after the terminal closes. The PID is the real
# server process because nohup execs the binary directly.
nohup "$BIN" >>"$LOG" 2>&1 </dev/null &
pid=$!
printf '%s\n' "$pid" >"$PID_FILE"
disown "$pid" 2>/dev/null || true

http_port="${HTTP_ADDR##*:}"
health_url="http://127.0.0.1:${http_port}/api/v1/health"
healthy=0
for _ in $(seq 1 60); do
    if ! kill -0 "$pid" 2>/dev/null; then
        rm -f "$PID_FILE"
        say "Сервер завершился при старте. Последние строки лога:" >&2
        tail -n 40 "$LOG" >&2 || true
        exit 1
    fi
    if curl -fsS --max-time 2 "$health_url" >/dev/null 2>&1; then
        healthy=1
        break
    fi
    sleep 0.25
done

if [[ "$healthy" -ne 1 ]]; then
    say "Сервер не ответил на $health_url. Последние строки лога:" >&2
    tail -n 40 "$LOG" >&2 || true
    kill -TERM "$pid" 2>/dev/null || true
    rm -f "$PID_FILE"
    exit 1
fi

https_port="${HTTPS_ADDR##*:}"
ca_file="$DATA_DIR/tls/ca.crt"
fingerprint=""
ca_fingerprint=""
if command -v openssl >/dev/null 2>&1; then
    if [[ -f "$DATA_DIR/tls/server.crt" ]]; then
        fingerprint="$(openssl x509 -in "$DATA_DIR/tls/server.crt" -noout \
            -fingerprint -sha256 2>/dev/null | sed 's/^.*=//' | tr -d ':' | tr 'A-F' 'a-f')"
    fi
    if [[ -f "$ca_file" ]]; then
        ca_fingerprint="$(openssl x509 -in "$ca_file" -noout \
            -fingerprint -sha256 2>/dev/null | sed 's/^.*=//' | tr -d ':' | tr 'A-F' 'a-f')"
    fi
fi

say ""
say "Сервер запущен (PID $pid)."
say "  HTTPS:        https://$PUBLIC_HOST:$https_port"
say "  HTTP (local): http://127.0.0.1:$http_port"
say "  CA:           $ca_file"
if [[ -n "$ca_fingerprint" ]]; then
    say "  CA fingerprint: $ca_fingerprint"
fi
if [[ -n "$fingerprint" ]]; then
    say "  Leaf fingerprint: $fingerprint"
fi
say "  Лог:          $LOG"
say ""
say "Закрытие консоли сервер не остановит."
say "Остановить:     ./stop-server.sh"
say "Следить за логом: tail -f \"$LOG\""

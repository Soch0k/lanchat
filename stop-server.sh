#!/usr/bin/env bash
# Stop the LanChat server started by ./start-server.sh.
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BIN="$ROOT/server/bin/lanchat-server"
DATA_DIR="${LANCHAT_DATA_DIR:-$ROOT/runtime/server}"
PID_FILE="$DATA_DIR/server.pid"
LOG="${LANCHAT_SERVER_LOG:-$DATA_DIR/server.log}"

say() { printf '%s\n' "$*"; }

pid=""
if [[ -f "$PID_FILE" ]]; then
    pid="$(tr -d '[:space:]' < "$PID_FILE" 2>/dev/null || true)"
fi

# If the PID file is missing (for example the old server was started manually),
# fall back to the process whose command line contains this binary path.
if [[ ! "$pid" =~ ^[0-9]+$ ]]; then
    pid="$(pgrep -f -- "$BIN" 2>/dev/null | head -n 1 || true)"
fi

if [[ ! "$pid" =~ ^[0-9]+$ ]] || ! kill -0 "$pid" 2>/dev/null; then
    rm -f "$PID_FILE"
    say "Сервер не запущен."
    exit 0
fi

# Do not kill a reused PID that no longer belongs to LanChat.
cmdline="$(tr '\0' ' ' < "/proc/$pid/cmdline" 2>/dev/null || true)"
if [[ "$cmdline" != *"lanchat-server"* ]]; then
    rm -f "$PID_FILE"
    say "PID $pid больше не принадлежит lanchat-server; PID-файл удалён."
    exit 0
fi

say "Остановка LanChat server (PID $pid)..."
kill -TERM "$pid" 2>/dev/null || true

for _ in $(seq 1 50); do
    if ! kill -0 "$pid" 2>/dev/null; then
        rm -f "$PID_FILE"
        say "Сервер остановлен."
        if [[ -f "$LOG" ]]; then
            say "Последние строки лога:"
            tail -n 5 "$LOG" || true
        fi
        exit 0
    fi
    sleep 0.2
done

say "Сервер не завершился за 10 секунд, отправляю SIGKILL."
kill -KILL "$pid" 2>/dev/null || true
sleep 0.2
rm -f "$PID_FILE"
say "Сервер принудительно остановлен."

#!/usr/bin/env bash
# Stop the LanChat desktop client (including a copy running in the tray).
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
APP="${LANCHAT_APP_BIN:-$ROOT/desktop/build/lanchat}"
PID_FILE="$ROOT/runtime/LanChat-app.pid"

say() { printf '%s\n' "$*"; }

# Match by the real /proc/<pid>/exe, not by command line: the client may have
# been started as "./build/lanchat" or through a desktop shortcut.
find_app_pids() {
    local proc exe pid
    for proc in /proc/[0-9]*; do
        [[ -e "$proc/exe" ]] || continue
        exe="$(readlink -f "$proc/exe" 2>/dev/null || true)"
        exe="${exe% (deleted)}"
        if [[ "$exe" == "$APP" ]]; then
            pid="${proc##*/}"
            printf '%s\n' "$pid"
        fi
    done
}

pids="$(find_app_pids || true)"
if [[ -z "$pids" ]]; then
    rm -f "$PID_FILE"
    say "LanChat desktop не запущен."
    exit 0
fi

for pid in $pids; do
    say "Остановка LanChat desktop (PID $pid)..."
    kill -TERM "$pid" 2>/dev/null || true
done

for _ in $(seq 1 25); do
    alive=0
    for pid in $pids; do
        if kill -0 "$pid" 2>/dev/null; then
            alive=1
        fi
    done
    if [[ "$alive" -eq 0 ]]; then
        rm -f "$PID_FILE"
        say "LanChat desktop остановлен."
        exit 0
    fi
    sleep 0.2
done

for pid in $pids; do
    if kill -0 "$pid" 2>/dev/null; then
        kill -KILL "$pid" 2>/dev/null || true
    fi
done
rm -f "$PID_FILE"
say "LanChat desktop принудительно остановлен."

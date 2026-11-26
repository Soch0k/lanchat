#!/usr/bin/env bash
# Start the LanChat desktop client and, if needed, the local server.
#
# Usage:
#   ./start-app.sh               # foreground: logs stay in this terminal
#   ./start-app.sh --background  # detached, log in runtime/LanChat-app.log
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
APP="${LANCHAT_APP_BIN:-$ROOT/desktop/build/lanchat}"
LOG="$ROOT/runtime/LanChat-app.log"
PID_FILE="$ROOT/runtime/LanChat-app.pid"

background=0
if [[ "${1:-}" == "--background" ]]; then
    background=1
    shift
fi

say() { printf '%s\n' "$*"; }
fail() { printf 'Ошибка: %s\n' "$*" >&2; exit 1; }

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

existing_app_pids="$(find_app_pids || true)"
if [[ -n "$existing_app_pids" ]]; then
    stale_app=0
    for proc_pid in $existing_app_pids; do
        link="$(readlink "/proc/$proc_pid/exe" 2>/dev/null || true)"
        if [[ "$link" == *"(deleted)"* ]]; then
            stale_app=1
        fi
    done
    if [[ "$stale_app" -eq 1 ]]; then
        say "Найден старый экземпляр клиента после обновления; перезапускаю."
        "$ROOT/stop-app.sh" || true
    else
        say "LanChat desktop уже запущен; показываю существующее окно."
        "$APP" >/dev/null 2>&1 || true
        exit 0
    fi
fi

HTTP_ADDR="${LANCHAT_HTTP_ADDR:-127.0.0.1:8080}"
health_url="http://127.0.0.1:${HTTP_ADDR##*:}/api/v1/health"
if ! curl -fsS --max-time 2 "$health_url" >/dev/null 2>&1; then
    say "Сервер не отвечает, запускаю его..."
    "$ROOT/start-server.sh"
fi

# Rebuild only when the binary is missing or older than UI sources.
need_build=0
if [[ ! -x "$APP" ]]; then
    need_build=1
elif [[ "$ROOT/desktop/lanchat.pro" -nt "$APP" ]]; then
    need_build=1
elif [[ -n "$(find "$ROOT/desktop/src" "$ROOT/desktop/resources" \
        -type f -newer "$APP" -print -quit 2>/dev/null)" ]]; then
    need_build=1
fi
if [[ "$need_build" -eq 1 ]]; then
    command -v qmake6 >/dev/null 2>&1 || fail "не найден qmake6 (Qt 6.8+)"
    command -v make >/dev/null 2>&1 || fail "не найден make"
    say "Сборка desktop-клиента..."
    (
        cd "$ROOT/desktop"
        qmake6 lanchat.pro
        make -j"$(nproc)"
    )
fi

if [[ -z "${DISPLAY:-}" && -z "${WAYLAND_DISPLAY:-}" ]]; then
    fail "не задан DISPLAY/WAYLAND_DISPLAY; запустите скрипт из графической сессии"
fi

mkdir -p "$ROOT/runtime"

if [[ "$background" -eq 1 ]]; then
    nohup "$APP" "$@" >>"$LOG" 2>&1 </dev/null &
    pid=$!
    printf '%s\n' "$pid" >"$PID_FILE"
    disown "$pid" 2>/dev/null || true
    say "LanChat desktop запущен в фоне (PID $pid)."
    say "Лог: $LOG"
    say "Остановить: ./stop-app.sh"
else
    say "Запуск LanChat desktop..."
    exec "$APP" "$@"
fi

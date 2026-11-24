# 12. Статус реализации

Дата: 24.11.2026. Коммиты: `8ea2693` (foundation), `9a049e3` (sync/status), `1975fca` (docs v2), `0a804ea` (initial plan). Текущая итерация: chat + WS + sync + pins (коммит после проверки).

## 1. Что уже работает

### Server (`server/`)

- Go 1.27, stdlib HTTP, SQLite `modernc.org/sqlite`.
- WAL, `synchronous=FULL`, `busy_timeout`, foreign keys, embedded migrations.
- Схема v2: users, sessions, devices, pairing_tokens, settings, audit, chats, messages, events, blobs, attachments, refs, saved, chat_pins, tasks, task_events, uploads, cleanup_runs; `chats.direct_key`, `events.chat_id`, `messages.seq/deleted_by`.
- Bootstrap первого админа: одноразовый токен, печатается в stdout, инвалидируется.
- Auth: Argon2id, login/refresh/logout/me, opaque access/refresh, rotation, must_change_password, отзыв сессий при disable.
- Admin: users list/create/patch, storage Q/E/C get/put/usage, audit.
- Public: health, server info (protocol 2, Q/E/C, epoch), users directory.
- Chat: direct идемпотентно, group, saved, список с last/unread/pinned, история, send/reply/edit/delete tombstone, read, pins (max 20), `/sync`, `/snapshot`, WS hub (`hello`, `event`, ping/pong, 4401/4403).
- Security: timing-equalized login, request id, security headers, JSON limits, no secrets in logs (кроме bootstrap token), IDOR-тесты чатов.
- Тесты: `go test ./...`, `go test -race ./...`, `go vet ./...` — зелёные; WS/чат тесты.
- Smoke: bootstrap → login → saved chat → direct → send → list → sync → pin; graceful shutdown.

**Ограничения:** HTTP без TLS; нет rate limit/lockout; нет файлов/uploads/заданий/pairing/RDP API; нет scheduler Q+E; нет backup automation; WS-события хранятся без retention.

### Protocol (`protocol/`)

- `openapi.yaml` — OpenAPI 3.1, 53 paths/66 операций/98 схем, v2.
- `asyncapi.yaml` — AsyncAPI 3.0, WSS, 18 событий.
- 8 JSON-фикстур.
- YAML синтаксис/refs проверены; стандартный линтер не запускался (нет зависимостей).
- Server foundation синхронизирован: protocol 2, bootstrap без сессии, ServerSummary/ServerInfo, Q/E/C.

### Modern desktop (`desktop/`)

- Qt 6.12 Widgets, C++17, qmake; собирается.
- Логин (server URL/username/password), health, login, me, logout.
- Реальные чаты: список pinned/unread/last, direct creation, история, composer, send, reply, read, pin/unpin, WS events, reconnect/backoff, SQLite WAL-кэш, outbox в памяти.
- Трей, close-to-tray, autostart (Windows/Linux), single instance, QSettings.
- Русский UI; Win7 не поддерживается.
- Бинарник: `desktop/build/lanchat` (v0.2.0).
- **Ограничения:** нет файлов, задач, RDP, QR, refresh/secure token store, snapshot recovery, шифрования кэша.

### Legacy Win7 (`legacy-win7/`)

- Qt 5.15 `.pro`, C++17, отдельный installer-план.
- Логин, список чатов-заглушка, трей, autostart, single instance, TLS pinning через QSettings.
- Собран против Qt 6.12 для проверки синтаксиса; реальная Qt5/Win7/MSVC2019 сборка не выполнялась.
- **Ограничения:** feature-limited skeleton; нет WS/файлов/заданий/pins/QR/RDP.

### Android (`android/`)

- Kotlin/Compose, minSdk 29, target 36, Gradle wrapper 8.11.1.
- QR pairing screen (ZXing), fallback login, DataStore + AES-GCM token store, TLS pinning.
- Room v1: chats/messages/sync_state/pins/outbox; snapshot + `/sync` + WS event merge; unread/read; outbox; direct chat creation; ChatList/ChatScreen; pinned.
- FGS `specialUse`, boot receiver, WorkManager fallback, notification channels, WS reconnect.
- Debug build + 25 unit tests (Room/merge/outbox) + lint — успешно; debug APK собран.
- **Ограничения:** нет файлов/заданий/RDP/групп UI/поиска; refresh нет; реальные устройства/OEM/release signing не тестировались; Room не шифрован.

## 2. Ближайший порядок работ

1. **TLS/CA + fingerprint + pairing API** на сервере; перевести desktop/legacy на HTTPS.
2. **Файлы/Q+E/очистка**: upload chunks, refcounts, favorites unprotected, 00:00, force cleanup, disk guard, backup.
3. **Задания/RDP**: auto-assignee, offline, три цвета, RDP launch + audit.
4. **Refresh-токен + secure token store** desktop/Android; snapshot recovery.
5. **Android release APK + GitHub/cloud**, проверка на устройствах/OEM.
6. **Legacy Win7 Qt5/MSVC2019 build + installer**.
7. **Security hardening**: rate limit/lockout, bootstrap TTL, TLS, backup/restore, IDOR tests, WS revoke.

## 3. Как проверить сейчас

```bash
cd server
LANCHAT_DATA_DIR=/tmp/lanchat-dev LANCHAT_HTTP_ADDR=127.0.0.1:8080 go run ./cmd/lanchat-server
```

```bash
cd desktop
qmake6 lanchat.pro && make -j2
./build/lanchat
```

Android: `android/README.md`. Legacy: `legacy-win7/README.md` (Windows/MSVC2019).

## 4. Важно

Сервер сейчас **не production-ready**: HTTP без TLS, нет rate limit, нет файлов/заданий/RDP. Текстовый чат/WS уже работают, но в общую LAN без TLS выпускать нельзя. План v2 и ограничения — в `docs/11-v2-changes.md`, `docs/08-risks-and-pitfalls.md`.

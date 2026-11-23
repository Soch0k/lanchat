# 12. Статус реализации

Дата: 23.11.2026. Коммиты: `8ea2693` (foundation), `1975fca` (docs v2), `0a804ea` (initial plan).

## 1. Что уже работает

### Server (`server/`)

- Go 1.27, stdlib HTTP, SQLite `modernc.org/sqlite`.
- WAL, `synchronous=FULL`, `busy_timeout`, foreign keys, embedded migrations.
- Схема v1: users, sessions, devices, pairing_tokens, settings, audit, chats, messages, events, blobs, attachments, refs, saved, chat_pins, tasks, task_events, uploads, cleanup_runs.
- Bootstrap первого админа: одноразовый токен, печатается в stdout, инвалидируется.
- Auth: Argon2id, login/refresh/logout/me, opaque access/refresh, rotation, must_change_password, отзыв сессий при disable.
- Admin: users list/create/patch, storage Q/E/C get/put/usage, audit.
- Public: health, server info (protocol 2, Q/E/C, epoch), users directory.
- Security: timing-equalized login, request id, security headers, JSON limits, no secrets in logs (кроме bootstrap token по необходимости).
- Тесты: `go test ./...`, `go test -race ./...`, `go vet ./...` — зелёные.
- Smoke: bootstrap → login → me → create user → storage usage → restart/graceful shutdown.

**Ограничения:** HTTP без TLS; нет rate limit/lockout; нет WS/чатов/файлов/заданий/pairing/RDP API; нет scheduler Q+E; нет backup automation.

### Protocol (`protocol/`)

- `openapi.yaml` — OpenAPI 3.1, 53 paths/66 операций/98 схем, v2.
- `asyncapi.yaml` — AsyncAPI 3.0, WSS, 18 событий.
- 8 JSON-фикстур.
- YAML синтаксис/refs проверены; стандартный линтер не запускался (нет зависимостей).
- Server foundation синхронизирован: protocol 2, bootstrap без сессии, ServerSummary/ServerInfo, Q/E/C.

### Modern desktop (`desktop/`)

- Qt 6.12 Widgets, C++17, qmake; собирается.
- Логин (server URL/username/password), health, login, me, logout.
- Трей, close-to-tray, autostart (Windows/Linux), single instance, QSettings.
- Русский UI; Win7 не поддерживается.
- Бинарник: `desktop/build/lanchat`.
- **Ограничения:** нет WS, реальных чатов, SQLite-кэша, файлов, задач, pins, RDP, QR, refresh/secure token store.

### Legacy Win7 (`legacy-win7/`)

- Qt 5.15 `.pro`, C++17, отдельный installer-план.
- Логин, список чатов-заглушка, трей, autostart, single instance, TLS pinning через QSettings.
- Собран против Qt 6.12 для проверки синтаксиса; реальная Qt5/Win7/MSVC2019 сборка не выполнялась.
- **Ограничения:** feature-limited skeleton; нет WS/файлов/заданий/pins/QR/RDP.

### Android (`android/`)

- Kotlin/Compose, minSdk 29, target 36, Gradle wrapper 8.11.1.
- QR pairing screen (ZXing), fallback login, DataStore + AES-GCM token store, TLS pinning.
- FGS `specialUse`, boot receiver, WorkManager fallback, notification channels, WS reconnect skeleton.
- Debug build/test/lint прошли у субагента: 7/7 unit, lint без ошибок, debug APK собран.
- **Ограничения:** Room/Entity/Dao нет; `/sync`/snapshot/Room/outbox нет; refresh нет; реальные устройства/OEM/release signing не тестировались.

## 2. Ближайший порядок работ

1. **TLS/CA + fingerprint + pairing API** на сервере; перевести desktop/legacy на HTTPS.
2. **WebSocket + чаты/сообщения/sync/snapshot**; SQLite-кэш/outbox desktop; Room Android.
3. **Файлы/Q+E/очистка**: upload chunks, refcounts, favorites unprotected, 00:00, force cleanup, disk guard, backup.
4. **Задания/pins/RDP**: auto-assignee, offline, три цвета, RDP launch + audit, pin sync.
5. **Android Room/sync, release APK, GitHub/cloud**.
6. **Legacy Win7 Qt5/MSVC2019 build + installer**.
7. **Security hardening**: rate limit/lockout, bootstrap TTL, TLS, backup/restore, IDOR tests.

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

Сервер сейчас **не production-ready**: HTTP без TLS, нет rate limit, нет чатов/файлов/WS. Не выставлять в общую LAN до TLS и security-hardening. План v2 и ограничения — в `docs/11-v2-changes.md`, `docs/08-risks-and-pitfalls.md`.

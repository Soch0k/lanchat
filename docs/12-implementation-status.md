# 12. Статус реализации

Дата: 24.11.2026. Коммиты: `8ea2693` (foundation), `9a049e3` (sync/status), `1975fca` (docs v2), `0a804ea` (initial plan), `2171393` (chat/WS), далее — TLS/файлы/задания/админка (коммит после проверки).

## 1. Что уже работает

### Server (`server/`)

- Go 1.27, stdlib HTTP/HTTPS, SQLite `modernc.org/sqlite`, WAL, `synchronous=FULL`, миграции до v4.
- Auth: Argon2id, login/refresh/logout/me, opaque access/refresh, ротация, must_change_password, отзыв сессий.
- Bootstrap первого админа; admin users CRUD, reset-password, revoke-sessions, disable/enable, sessions, status, storage Q/E/C, audit.
- TLS/CA: локальный CA + server cert, HTTPS и HTTP одновременно, fingerprint, `/server/ca`; TLS 1.2+.
- Android pairing: `/auth/pairing/start|redeem`, одноразовый QR-токен TTL 10 мин.
- Chat: direct/group/saved, сообщения/reply/edit/delete tombstone, read, pins (max 20), `/sync`, `/snapshot`, WS hub.
- Files: chunk upload/resume/cancel/complete, SHA-256, attachment linking, Range download, ACL, saved refs, Q+E pressure cleanup, 00:00/catch-up cleanup, disk guard, manual cleanup, cleanup_runs. **Все файлы (включая задания и «Избранное») не защищены** от retention.
- Tasks: manager/admin create, auto-assignee validation, offline allowed, priority/deadline/urgent, status/cancel/reopen, task cards, task events, task attachments, visibility.
- History: 1 января 00:00 в каждом чате остаются 10 последних сообщений; catch-up при старте; `history.pruned`.
- Новый пользователь без пароля получает `11111111` + `must_change_password`; `/me/password` обязателен.
- Client update: `GET /api/v1/client/update` + раздача файлов из `LANCHAT_UPDATE_DIR`; версия 0.3.0.
- RDP: `/admin/users/{id}/support`, `rdp-audit`, `PATCH /me` opt-in; no passwords.
- Tests: `go test ./...`, `go vet`, `go test -race` — зелёные; chat/WS/files/tasks/TLS/pairing/admin tests.
- Smoke: TLS bootstrap → login → pairing → chat → file upload/download → task → RDP audit → cleanup.

**Ограничения:** нет mDNS, нет ClamAV/превью, нет event retention, task protection max days не enforced; rate limit/bootstrap TTL/audit retention/WS revoke есть, но лимитеры in-memory (single-process).

### Protocol (`protocol/`)

- `openapi.yaml` OpenAPI 3.1, `asyncapi.yaml` AsyncAPI 3.0, fixtures.
- Версия 2; ключевые endpoints auth/pairing/chats/files/tasks/admin/TLS.
- Часть новых endpoint'ов (admin reset/status, RDP audit 204, task.reopened, leaf fingerprint) требует финальной сверки с YAML — отмечено в README/коде.

### Modern desktop (`desktop/`)

- Qt 6.12 Widgets/C++17, qmake; собирается.
- Реальные чаты + WS + SQLite-кэш + outbox; создание direct, ответы, read, pins.
- Файлы: attach/drag&drop, SHA-256, chunk upload, прогресс/отмена, скачивание, вложения в ленте, «Избранное» с предупреждением (не protected).
- Задания: контекстное меню, auto-assignee, форма normal/deadline/urgent, карточки, список/фильтры/статусы, уведомления.
- RDP: admin support/audit + `mstsc`/`xfreeRDP`/`remmina`; пользовательский opt-in в настройках.
- Админка: users CRUD/reset/disable/sessions, storage Q/E/C + usage + cleanup, audit/status; только admin.
- Refresh-токен: DPAPI (Windows) / файл 0600 (Linux), refresh на 401/4401, TLS CA/fingerprint.
- Логин: только логин/пароль; сервер/CA/fingerprint — скрытые настройки по шестерне; default `https://192.168.10.6:8443`, CA в ресурсе.
- Force-change пароля после временного входа; поиск чатов; «Новый чат» со всеми сотрудниками без direct; задача с вложениями; меню аккаунта последним.
- Проверка `/client/update` с баннером загрузки (без тихой установки).
- Трей, close-to-tray, autostart, single instance, русский UI; v0.3.0.

**Ограничения:** нет snapshot recovery и шифрования SQLite-кэша; NSIS-установщик собран в CI и приложен к релизу, но не подписан и не проверен на чистой Windows; AppImage не собран; `libqrencode` runtime dependency.

### Legacy Win7 (`legacy-win7/`)

- Qt 5.15 `.pro`, C++17, отдельный installer-план; syntax-check против Qt 6.12.
- Реальные чаты/WS, файлы upload/download, saved, tasks, pins, RDP-меню, refresh, TLS CA/pin.
- Real-server smoke на Qt6: login/refresh/chat/files/tasks/WS/saved/RDP — PASS.
- **Не проверено:** реальная Qt 5.15.x + MSVC2019 + Win7 сборка/линковка, installer, balloon/autostart/DPI/AV.

### Android (`android/`)

- Kotlin/Compose, minSdk 29, target 36; QR pairing, fallback login, TLS pinning, FGS `specialUse`.
- Room v3: chats/messages/tasks/pins/saved/outbox; snapshot + `/sync` + WS merge; unread/read, offline outbox.
- Files: SAF attach/upload chunks/SHA-256/progress/cancel, download/share, saved warning, 507/503 errors.
- Tasks: list/create (manager long-press/author auto), priority/date/status, overdue, task notifications, history.
- Refresh-токен: single-flight, AES-GCM DataStore, 401/4401 handling, logout on 4403.
- Force-change временного пароля, default server fallback `https://192.168.10.6:8443`, проверка обновлений Android с download/install.
- Debug build + **84 unit tests** + assembleDebug — успешно.
- **Ограничения:** real devices/OEM/release signing/R8 не проверялись; Room не шифрован; нет RDP; групповое создание UI/поиск; нет instrumented/e2e.

## 2. Ближайший порядок работ до production

1. **Финальная сверка OpenAPI/AsyncAPI** с реализацией; добавить admin/TLS/CA/RDP/task.reopened.
2. **Rate limit/lockout**, bootstrap TTL, WS revoke, audit retention.
3. **Installer'ы**: smoke NSIS Win10+ на чистой VM, legacy Win7, AppImage; code signing.
4. **Win7 Qt5/MSVC2019 build** на реальной VM; legacy smoke.
5. **Android release signing**, проверка на Android 10/13/15/16, OEM, FGS/Doze.
6. **Backup/restore drill**, disk-full/power-loss, 10GB/Q+E нагрузка.
7. **Security review**: IDOR, path traversal, TLS pinning, RDP, QR, rate limit.
8. **Пилот 10–20 сотрудников**, затем раскатка.

## 3. Windows test artifacts

- `dist/windows10/server/lanchat-server.exe` — реальный Windows x64 server, Go cross-build, Wine smoke; SHA-256 в `dist/windows10/server/SHA256SUMS`.
- `dist/windows10/client/LanChat-Setup-Windows10-11-x64.exe` — собран GitHub Actions (Qt 6.8.3/MSVC2022/NSIS), SHA-256 `719a2c75…26fa3`, приложен к релизу; не подписан.
- `dist/windows7/client/LanChat-Setup-Windows7-x64.exe` — **не собран**; требуется Windows + Qt 5.15.x/MSVC2019/NSIS.
- Точные пути/требования: `docs/13-windows-builds.md`, `dist/windows10/README.md`, `dist/windows7/README.md`.

## 4. Как проверить

```bash
cd server
LANCHAT_DATA_DIR=/tmp/lanchat-dev LANCHAT_HTTP_ADDR=127.0.0.1:8080 LANCHAT_HTTPS_ADDR=127.0.0.1:8443 go run ./cmd/lanchat-server
# bootstrap token в stdout; CA: /tmp/lanchat-dev/tls/ca.crt
```

```bash
cd desktop
qmake6 lanchat.pro && make -j2
./build/lanchat
# https://127.0.0.1:8443, CA: /tmp/.../tls/ca.crt
```

Android: `android/README.md` (debug APK). Legacy: `legacy-win7/README.md` (Windows/MSVC2019).

## 5. Важно

Это уже функциональный MVP. Rate limit/lockout, bootstrap TTL, audit retention, WS revoke и deploy/backup/NSIS/AppImage заготовки добавлены. **Не production-ready** без реальной Win7-сборки, проверки Android на устройствах, собранных/подписанных installer'ов, backup drill и закрытия оставшихся security P2 (refresh replay исправлен, остались session limit/pairing cleanup/task protection max days).

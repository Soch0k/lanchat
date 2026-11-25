# Changelog

## v0.3.0 — 2026-11-25

Первый публичный тестовый срез LAN-мессенджера.

### Добавлено

- Go-сервер: TLS/CA, Argon2id, bootstrap, пользователи/роли, аудит, rate limit/lockout, refresh-сессии.
- Чаты: direct/group/saved, история, replies, edit/delete tombstone, read receipts, pins, `/sync`, `/snapshot`, WebSocket.
- Файлы: chunk upload/resume, SHA-256, Range download, ACL, квоты Q+E, очистка 00:00/catch-up, disk guard, cleanup_runs.
- «Избранное» как пересылка; файлы «Избранного» и заданий не защищены от автоочистки.
- Задания: auto-assignee, offline, normal/deadline/urgent, статусы/отмена/переоткрытие, вложения, аудит, уведомления.
- RDP: admin-only support/audit, пользовательский opt-in, запуск системного клиента.
- Админка desktop: пользователи, сброс пароля, disable/enable, сессии, storage Q/E/C, cleanup, audit, status.
- Modern desktop Qt 6: чат/WS, SQLite-кэш, файлы, задания, RDP, refresh, TLS CA/pin, трей.
- Android: QR-пейринг, чат/файлы/задания, Room, FGS, refresh, force-change пароля, обновления APK.
- Legacy Win7 Qt 5.15: чат/WS, файлы, saved, задания, pins, RDP, refresh, TLS.
- Ежегодная чистка: 1 января в каждом чате остаются 10 последних сообщений.
- Временный пароль `11111111` + принудительная смена.
- Клиентские обновления через `/api/v1/client/update`.

### Тестовые артефакты

- Windows 10/11 x64 server: `dist/windows10/server/lanchat-server.exe`.
- Android debug APK: `android/app/build/outputs/apk/debug/app-debug.apk`.
- Windows 10/11 и Windows 7 клиенты требуют Windows-сборки (Qt/MSVC/NSIS); см. `docs/13-windows-builds.md`.

### Известные ограничения

- Windows-клиенты не собраны в Linux-окружении.
- Нет production code signing/installer-подписи.
- Нет mDNS auto-discovery (QR/ручной адрес).
- Нет E2EE.
- Android release signing и проверка на реальных OEM-устройствах не выполнены.
- Автоматическая установка обновлений не выполняется; только скачивание с подтверждением.

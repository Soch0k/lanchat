# Changelog

## v0.5.2 — 2026-12-01

### Исправлено

- Win7: поддержка обязательной смены временного пароля прямо в legacy-клиенте
  (диалог нового пароля, повторная авторизация).
- Win7: читаемый экран входа — шире карточка и видимые подписи полей.
- Версия desktop/legacy/server/Android — `0.5.2`.

## v0.5.1 — 2026-12-01

### Исправлено

- Win7-клиент: адрес `https://192.168.10.6:8443` подставляется при первом
  запуске; в установщик встроен CA текущего сервера.
- Desktop: пустой сохранённый `server/url` больше не оставляет поле пустым.
- Android APK пересобран с тем же адресом по умолчанию.
- Версия desktop/legacy/server/Android — `0.5.1`.

## v0.5.0 — 2026-11-26

### Добавлено

- Админ-панель: удаление пользователей (soft delete, schema v6). Вход,
  сессии, устройства и pairing-токены блокируются; история сообщений и
  заданий сохраняется; логин освобождается.
- «Новый чат» desktop: вкладка «Создать группу» с названием и выбором
  нескольких сотрудников.
- Android: создание группового чата из диалога «Новый чат».

### Исправлено

- `/users`: оба клиента поддерживают контракт `users` (и старый `items`).
- Ручные кнопки обновления убраны; доставка через WebSocket/sync.
- Контраст тёмной темы desktop и Android.
- Версия приложения/сервера — `0.5.0`.

## v0.4.2 — 2026-11-26

### Исправлено

- Desktop: убраны отдельные кнопки поиска по чатам и ручного обновления;
  доставка сообщений работает через WebSocket/sync автоматически.
- «Новый чат»: desktop и Android теперь читают контракт `/users`
  (`{"users":[...]}`), а не только `{"items":[...]}`.
- Контраст тёмной темы: подписи/подсказки/статусы переведены с `palette(mid)`
  и `palette(dark)` на `palette(text)`, убраны нечитаемые подсказки,
  ошибки/предупреждения получили контрастные цвета.
- Android: убрана кнопка ручного обновления списка чатов, исправлен список
  сотрудников, контраст статусов и просрочек.
- Версия desktop/legacy/server/Android — `0.4.2`.

## v0.4.1 — 2026-11-26

### Исправлено

- TLS: сертификат сервера больше не перевыпускается из-за временных IPv6
  link-local адресов; в цепочку добавлен CA.
- Desktop: CA-pin принимается как доверенный корень; при ротации leaf
  fingerprint обновляется автоматически, если сертификат подписан тем же CA.
- Server info отдаёт `tls.ca_fingerprint_sha256`, QR содержит `cafp`.
- `start-server.sh` печатает CA fingerprint и leaf fingerprint отдельно.

### Android

- Самостоятельный вход без QR и без desktop: адрес сервера, CA fingerprint,
  логин/пароль.
- Кнопка «Получить отпечаток CA с сервера» (TOFU с подтверждением).
- CA-pin переживает перевыпуск сертификата; старые leaf-pin QR совместимы.
- Версия APK 0.4.1 (versionCode 3).

## v0.4.0 — 2026-11-25

### Исправлено

- Экран входа modern-клиента: подписи над полями, одинаковая ширина логина и
  пароля, корректное поведение при 125/150% DPI на Windows.

### Сборка и релизы

- Платформенные имена артефактов: `LanChat-Setup-Windows10-11-x64.exe`,
  `LanChat-Setup-Windows7-x64.exe`, `LanChat-Server-Windows-x64.exe`,
  `LanChat-Android-10plus-debug.apk`.
- Windows 7: поддержка Qt 5.15.2 (open-source binary) и 5.15.19-lts-lgpl;
  принудительное копирование `Qt5Concurrent.dll` в payload.
- Добавлен `scripts/windows/collect-release.ps1` для сборки комплекта релиза
  с явными именами и `SHA256SUMS.txt`.
- Добавлена инструкция `docs/14-windows-local-build-and-release.md`.
- Версия desktop/legacy/server/Android — `0.4.0`.

### Артефакты

- `LanChat-Setup-Windows10-11-x64.exe` — Qt 6.8.3, MSVC2022, NSIS; собран в CI.
- `LanChat-Setup-Windows7-x64.exe` — Qt 5.15.2, MSVC2019 v142, NSIS; собран в CI.
- `LanChat-Server-Windows-x64.exe` — Go cross-compile.
- `LanChat-Android-10plus-debug.apk` — debug APK, versionName 0.4.0.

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

- Windows 10/11 x64 client: `dist/windows10/client/LanChat-Setup.exe` — собран GitHub Actions (Qt 6.8.3 MSVC2022, NSIS), приложен к релизу.
- Windows 10/11 x64 server: `dist/windows10/server/lanchat-server.exe`.
- Android debug APK: `android/app/build/outputs/apk/debug/app-debug.apk`.
- Windows 7 client: `dist/windows7/client/LanChat-Setup-Win7.exe` — не собран; нужен self-hosted runner с Qt 5.15.19/MSVC2019/NSIS; см. `docs/13-windows-builds.md`.

### Известные ограничения

- Windows installer не подписан и не проверен на чистой Windows 10/11 VM.
- Windows 7 клиент не собран; Qt 5.15.19/MSVC2019/Win7 не проверены.
- Нет production code signing/installer-подписи.
- Нет mDNS auto-discovery (QR/ручной адрес).
- Нет E2EE.
- Android release signing и проверка на реальных OEM-устройствах не выполнены.
- Автоматическая установка обновлений не выполняется; только скачивание с подтверждением.

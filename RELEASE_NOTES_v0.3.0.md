# LanChat v0.3.0 — test MVP

Тестовый срез корпоративного LAN-мессенджера: сервер, modern desktop, Android и legacy Win7.

## Что внутри

- Центральный Go-сервер (Linux): TLS/CA, SQLite, чаты, файлы, Q+E/очистка, задания, RDP, админка, аудит.
- Modern desktop (Qt 6, Windows 10/11 + Linux): чаты/WS, файлы, задания, RDP, refresh, трей.
- Android 10+: QR-пейринг, чат, файлы, задания, FGS, force-change, обновления.
- Legacy Win7 (Qt 5.15): чат/WS, файлы, задачи, pins, RDP, TLS.
- Ежегодная чистка текста: 10 последних сообщений в каждом чате.
- Временный пароль `11111111` + обязательная смена.
- Файлы «Избранного» и заданий не защищены от автоочистки.

## Assets

- `lanchat-server.exe` — сервер Windows 10/11 x64 (Go cross-build).
- `app-debug.apk` — debug APK Android; для установки разрешите неизвестные источники.
- `SHA256SUMS` — контрольные суммы серверных файлов.

## Windows-клиенты

`LanChat-Setup.exe` (Win10/11) и `LanChat-Setup-Win7.exe` **не приложены** к релизу: они требуют Windows-сборки с Qt 6.8/MSVC2022 и Qt 5.15.19/MSVC2019 соответственно.

Build kit и CI:

- `.github/workflows/windows.yml`
- `scripts/windows/build-windows10.ps1`
- `scripts/windows/build-windows7.ps1`
- `docs/13-windows-builds.md`

После Windows-сборки файлы кладутся в `dist/windows10/client/` и `dist/windows7/client/`.

## Важно

Это тестовый MVP, не production-релиз: нет code signing, реальной проверки Win7/Android-устройств, backup drill и mDNS. Не выставляйте сервер в интернет; HTTP-порт только loopback, клиенты — HTTPS.

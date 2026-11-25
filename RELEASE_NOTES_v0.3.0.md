# LanChat v0.3.0 — тестовый MVP

Первый публичный тестовый срез корпоративного LAN-мессенджера: сервер, modern desktop, Android и legacy Win7.

## Скачать

| Файл | Платформа | Размер | SHA-256 |
|---|---|---|---|
| `LanChat-Setup.exe` | Windows 10/11 x64 | 39 035 534 Б | `719a2c7559d0d5f02d6babd3f40fe23181181209a9dd4e52240eab512b826fa3` |
| `lanchat-server.exe` | Windows 10/11 x64 | 13 860 864 Б | `17ddf7c7ae108cb488f2a7f3497807cf2a3655275657469cae531ac9a2449615` |
| `app-debug.apk` | Android 10+ | 34 МБ | `dd68f9ac099761ae39c4732a1186d0b5940aed1e2bddd51445085cae8cec941b` |

`SHA256SUMS.txt` содержит контрольные суммы всех файлов релиза. Установщик Windows 10/11 собран в GitHub Actions: `windows-2022`, Qt 6.8.3 MSVC2022, NSIS 3.

## Установка Windows 10/11

1. Скачайте `LanChat-Setup.exe`.
2. Запустите установщик. Права администратора не нужны: приложение ставится в `%LOCALAPPDATA%\LanChat\App`.
3. SmartScreen может предупредить, потому что файл не подписан. Для тестового MVP это ожидаемо: «Подробнее» → «Выполнить в любом случае».
4. Укажите адрес сервера, CA и отпечаток в настройках (шестерня на экране входа), затем войдите.

При удалении настройки, кэш сообщений и сохранённая сессия сохраняются по умолчанию; удалить их можно отдельным подтверждением в uninstaller.

## Сервер

`lanchat-server.exe` — консольный сервер для Windows 10/11 x64. Для постоянной работы рекомендуется Linux-сервер (systemd); Windows-служба и MSI в этот релиз не входят. Инструкция: `deploy/README.md`, Windows-заметки: `docs/13-windows-builds.md`.

## Android

`app-debug.apk` — debug-сборка для Android 10+. Разрешите установку из неизвестных источников. Подключение к серверу — по QR из desktop-клиента или вручную; сервер должен быть доступен по LAN-IP, а не `127.0.0.1`.

## Что внутри

- Go-сервер: TLS/CA, Argon2id, bootstrap, пользователи/роли, аудит, rate limit/lockout, refresh-сессии.
- Чаты: direct/group/saved, история, replies, edit/delete tombstone, read receipts, pins, `/sync`, `/snapshot`, WebSocket.
- Файлы: chunk upload/resume, SHA-256, Range download, ACL, квоты Q+E, очистка 00:00/catch-up, disk guard, `cleanup_runs`.
- «Избранное» как пересылка; файлы «Избранного» и заданий **не защищены** от автоочистки.
- Задания: auto-assignee, offline, normal/deadline/urgent, статусы/отмена/переоткрытие, вложения, аудит, уведомления.
- RDP: admin-only support/audit, пользовательский opt-in, запуск системного клиента.
- Админка desktop: пользователи, сброс пароля, disable/enable, сессии, storage Q/E/C, cleanup, audit, status.
- Modern desktop Qt 6: чат/WS, SQLite-кэш, файлы, задания, RDP, refresh, TLS CA/pin, трей.
- Android: QR-пейринг, чат/файлы/задания, Room, FGS, refresh, force-change пароля, обновления APK.
- Legacy Win7 Qt 5.15: чат/WS, файлы, saved, задания, pins, RDP, refresh, TLS.
- Ежегодная чистка: 1 января в каждом чате остаются 10 последних сообщений.
- Временный пароль `11111111` + принудительная смена.
- Клиентские обновления через `/api/v1/client/update`.

## Windows 7

`LanChat-Setup-Win7.exe` **не приложен** к релизу: для него нужен self-hosted Windows runner с Qt 5.15.19-lts-lgpl, MSVC2019 (v142), OpenSSL и NSIS. GitHub-hosted runners такую сборку не предоставляют. Workflow `.github/workflows/windows7.yml` запускается вручную после регистрации runner с метками `self-hosted, Windows, X64, win7-qt515`.

Сборка на своей Windows-машине:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\windows\build-windows7.ps1 `
  -QtDir C:\Qt\5.15.19\msvc2019_64 `
  -OpenSslDir C:\OpenSSL\1.1.1\x64
```

Подробности и требования: `docs/13-windows-builds.md`, `dist/windows7/README.md`.

## Известные ограничения

- Все артефакты **не подписаны**: нет production code signing, SmartScreen может предупреждать.
- Windows-клиент не прошёл smoke на чистой Windows 10/11 VM; проверена только сборка и упаковка в CI.
- Windows 7-клиент не собран, реальная Qt 5.15.19/MSVC2019/Win7-проверка не выполнена.
- Нет mDNS auto-discovery (QR/ручной адрес) и E2EE.
- Android release signing и проверка на реальных OEM-устройствах не выполнены.
- Автоматическая установка обновлений не выполняется; только скачивание с подтверждением.

Это тестовый MVP, не production-релиз. Не выставляйте сервер в интернет; HTTP-порт только loopback, клиенты — HTTPS.

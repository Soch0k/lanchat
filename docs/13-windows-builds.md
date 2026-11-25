# 13. Windows builds, artifacts and signing

Документ описывает **фактическое** состояние Windows-сборок LanChat на
2026-11-25, а не целевое. Server собран cross-compile на Linux, modern client
— в GitHub Actions на `windows-2022`; legacy Win7 требует отдельного
self-hosted runner и в релизе отсутствует.

## 1. Матрица

| Цель | ОС | Сборочный хост | Toolchain | Артефакт | Состояние |
|---|---|---|---|---|---|
| Modern client | Windows 10/11 x64 | `windows-2022` GitHub Actions | VS2022/MSVC v143, Qt 6.8.3 MSVC2022 x64, qmake/nmake, NSIS 3 | `dist/windows10/client/LanChat-Setup-Windows10-11-x64.exe` | **собран и приложен к v0.4.0**; unsigned, smoke не выполнен |
| Legacy client | Windows 7 SP1 x64 | Windows x64 с VS2019 | MSVC2019 v142, Qt 5.15.x MSVC2019 x64 (5.15.2 или 5.15.19), qmake/nmake, NSIS 3 | `dist/windows7/client/LanChat-Setup-Windows7-x64.exe` | **не собран**; нужен self-hosted runner |
| Server | Windows 10/11 x64 | Linux (cross) | Go 1.27, `windows/amd64`, CGO off | `dist/windows10/server/lanchat-server.exe` | собран; Wine smoke; реальная Windows не проверена |
| Server | Windows 7 | — | — | — | **не поддерживается**: Go 1.21+ требует Win10/Server 2016+ |

Клиенты — два разных продукта. Нельзя ставить `LanChat-Setup-Windows7-x64.exe` на
Windows 10/11 или выдавать modern-сборку за legacy. Modern-установщик
отказывает на Windows 7, legacy-установщик отказывает на Windows 8+.

## 2. Файлы сборки

```
scripts/windows/build-windows10.ps1   modern client + LanChat-Setup-Windows10-11-x64.exe
scripts/windows/build-windows7.ps1    legacy client + LanChat-Setup-Windows7-x64.exe
scripts/windows/build-common.ps1      общие проверки, PE, NSIS, подпись
scripts/windows/build-server-windows.sh  Windows server cross-compile
scripts/windows/go/disk_unix.go       legacy overlay fallback (не используется)
scripts/windows/go/disk_windows.go    legacy overlay fallback (не используется)
.github/workflows/windows.yml         CI matrix + server cross-build
dist/windows10/README.md              что уже есть и чего нет
dist/windows7/README.md               что уже есть и чего нет
```

Все PowerShell-скрипты рассчитаны на Windows PowerShell 5.1 и PowerShell 7.
Они ничего не скачивают, не подставляют фиктивные версии Qt и падают, если
prerequisite отсутствует.

## 3. Windows server (Go)

### 3.1 Официальная команда

Из `server/` на Linux:

```bash
cd server
GOOS=windows GOARCH=amd64 CGO_ENABLED=0 \
  go build -trimpath -ldflags="-s -w" \
  -o ../dist/windows10/server/lanchat-server.exe ./cmd/lanchat-server
```

`CGO_ENABLED=0` даёт pure-Go бинарник без CGO; `modernc.org/sqlite` не
требует CGO. Версия по умолчанию — `0.3.0`, protocol 2. Флага `--version`
у сервера нет; версия видна в `/api/v1/server/info`.

### 3.2 Исправленные блокеры

- `DiskStats` разделён на `storage_unix.go` и `storage_windows.go`
  (`GetDiskFreeSpaceEx`), поэтому обычная cross-compile-команда работает без
  overlay.
- `db.Open` на Windows добавляет ведущий `/` к диску, формируя
  `file:///C:/...`; SQLite принимает обычный `C:\...` data dir.
- `overlay_used=no` в `BUILD-INFO.txt`; overlay-файлы оставлены только как
  исторический fallback и не используются.

### 3.3 Что реально собрано

`dist/windows10/server/lanchat-server.exe`:

```
PE32+ executable for MS Windows 10.00 (console), x86-64, 8 sections
size: 13 860 864 bytes
sha256: e4090b7164acea1bf916e1a079233d5b6bff020e7a74b3e7b68acad606a8b089
Go 1.27.0, CGO_ENABLED=0, -trimpath -ldflags="-s -w"
overlay: no
```

Wine 11.20 smoke (не Windows): с обычным `Z:\...` data dir сервер создал
SQLite WAL, CA и TLS, ответил `200` на HTTP/HTTPS `/api/v1/health`; см.
`dist/windows10/server/WINE-SMOKE.txt`. Админ-bootstrap, загрузка файлов,
RDP-аудит, Windows Firewall и работа на реальной Windows **не проверены**.

Проверка артефакта:

```bash
cd dist/windows10/server
sha256sum -c SHA256SUMS
file lanchat-server.exe
go version -m lanchat-server.exe
```

### 3.4 Запуск на Windows 10/11

Только console-процесс; службы, MSI и установщика сервера нет.

```bat
set LANCHAT_HTTP_ADDR=127.0.0.1:8080
set LANCHAT_HTTPS_ADDR=:8443
set LANCHAT_TLS=on
set LANCHAT_PUBLIC_HOST=lanchat.office.local
set LANCHAT_TLS_HOSTS=192.168.1.5,lanchat.office.local
set LANCHAT_DATA_DIR=\\?\C:\ProgramData\LanChat
set LANCHAT_TIMEZONE=Europe/Moscow
lanchat-server.exe
```

- Не открывайте 8080 в LAN: это HTTP. Наружу — только 8443/tcp из LAN.
- Firewall (пример, выполнять от администратора):

```bat
netsh advfirewall firewall add rule name="LanChat 8443" dir=in action=allow ^
  protocol=TCP localport=8443
```

- Bootstrap-токен печатается в консоль при первом старте; первый админ
  создаётся через loopback `POST /api/v1/setup/bootstrap`.
- `LANCHAT_TLS=on` обязателен для пилота. `LANCHAT_TLS=auto` при ошибке
  продолжит по HTTP — это удобно для отладки, но не для эксплуатации.
- Данные: `lanchat.db`, `blobs/`, `tls/ca.key`, `server.key`, `updates/`.
  Ключи и БД не публиковать; бэкап — по `deploy/README.md` (Linux) с
  поправкой на Windows-пути, отдельного Windows-бэкап-скрипта нет.
- Windows 7 server не собирать и не обещать.

### 3.5 Ограничения server

- Нет Windows service, MSI/MSIX, автообновления и Windows-бэкап-скрипта.
- Server EXE не подписан; Code Signing для серверного бинарника не настроен.
- Нет smoke на реальной Windows; Wine не заменяет Win10/11 VM.
- `GetDiskFreeSpaceEx` и storage/quota/cleanup на NTFS в реальной Windows не
  тестировались; в Wine smoke проверен только health/TLS/DB.
- Кодировка консоли и русские сообщения на Windows не проверялись.

## 4. Modern client (Windows 10/11 x64)

### 4.1 Prerequisites

- Windows 10/11 x64 build-хост; Visual Studio 2022, MSVC v143 x64.
- Qt **6.8 LTS** MSVC2022 x64 (`win64_msvc2022_64`), модули Widgets,
  Network, WebSockets, Sql, Concurrent; SQLite driver, TLS backend.
- `qmake.exe`, `nmake.exe`, `windeployqt.exe`.
- NSIS 3.x (`makensis.exe`) в PATH или
  `C:\Program Files (x86)\NSIS\makensis.exe`.
- Для релиза: Code Signing SHA-256 + RFC3161 timestamp.

CMake в `desktop/` не используется — только qmake. CI ставит Qt через
`jurplel/install-qt-action@v4` (`QT6_VERSION=6.8.3`, `arch=win64_msvc2022_64`,
`modules=qtwebsockets`). Версию Qt можно поднять в workflow, но скрипт
требует >= 6.8.

### 4.2 Скрипт

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\windows\build-windows10.ps1 `
  -QtDir C:\Qt\6.8.3\msvc2022_64
```

Что проверяется/делается:

1. Windows x64, Qt >= 6.8, `QMAKE_XSPEC=win32-msvc*`, MSVC 19.3x.
2. Наличие `Qt6Core/Gui/Widgets/Network/WebSockets/Sql/Concurrent.dll`,
   `platforms\qwindows.dll`, `sqldrivers\qsqlite.dll`, TLS-плагина.
3. Release-сборка в shadow build (`CONFIG+=release`, без debug).
4. PE machine x64 у `lanchat.exe`.
5. `windeployqt --release --compiler-runtime --no-translations
   --no-system-d3d-compiler --no-opengl-sw`.
6. Обязательные DLL/плагины в payload; предупреждения о VC runtime и
   `libqrencode`.
7. NSIS: `/DVERSION`, `/DVERSION_QUAD`, `/DPAYLOAD_DIR`, `/DOUTFILE`.
8. Опционально: подпись payload-EXE и установщика.
9. `SHA256SUMS.txt` и `build-info.txt`.

Выход:

```
dist/windows10/client/LanChat-Setup-Windows10-11-x64.exe
dist/windows10/client/SHA256SUMS.txt
dist/windows10/client/build-info.txt
```

Фактический артефакт v0.4.0 (CI run `45558839110`): 39 032 603 байт,
SHA-256 `9e1d3606abdc8e86267b8c4e7d52be5bf5b3e6ee0e2b07c5f928796aeef43b48`,
Qt 6.8.3, MSVC 19.44, `signed=no`. В payload входят Qt6Concurrent.dll и
app-local VC++ runtime (`vcruntime140*.dll`, `msvcp140*.dll`). Установщик
приложен к релизу; локально в git бинарник не коммитится.

Установщик per-user: `%LOCALAPPDATA%\LanChat\App`, без UAC; QSettings
`HKCU\Software\LanChat\LanChatModern`; кэш/сессия
`%LOCALAPPDATA%\LanChat\LanChatModern`; uninstaller сохраняет их по умолчанию.

### 4.3 Ручная сборка

```bat
cd /d <repo>\desktop
C:\Qt\6.8.3\msvc2022_64\bin\qmake.exe lanchat.pro -spec win32-msvc "CONFIG+=release"
nmake /NOLOGO release

mkdir dist
copy build\release\lanchat.exe dist\ 2>nul || copy build\lanchat.exe dist\
C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe --release --compiler-runtime ^
  --no-translations --no-system-d3d-compiler --no-opengl-sw dist\lanchat.exe

mkdir ..\dist\windows10\client
"C:\Program Files (x86)\NSIS\makensis.exe" /DVERSION=0.3.0 ^
  /DVERSION_QUAD=0.3.0.0 /DPAYLOAD_DIR=dist ^
  /DOUTFILE=..\dist\windows10\client\LanChat-Setup-Windows10-11-x64.exe ^
  packaging\windows\lanchat.nsi
```

Точный путь EXE зависит от mkspec (`build\release\` или `build\`); скрипт
ищет его рекурсивно. Проверьте на чистой Win10/11 без Qt и Visual Studio:
`platforms\qwindows.dll`, `sqldrivers\qsqlite.dll`, TLS backend,
`vcruntime140.dll`/`msvcp140.dll`.

## 5. Legacy client (Windows 7 SP1 x64)

### 5.1 Qt 5.15.x

Официальные открытые binary-пакеты Qt 5.15 заканчиваются на **5.15.2**.
Это практичный вариант для локальной сборки Win7. **5.15.19-lts-lgpl**
не скачивается workflow: организация должна собрать/предоставить его сама и
проверить лицензионные условия. Скрипт принимает любой Qt 5.15.x (>= 5.15.2)
и предупреждает, если версия не 5.15.19. Если LTS-срез коммерческий,
лицензионный план меняется — это решение не принимается CI.

### 5.2 Toolchain

- MSVC 2019, toolset v142, `cl.exe` 19.2x, x64.
- `_WIN32_WINNT=0x0601`, `WINVER=0x0601` уже в `lanchat-win7.pro`.
- OpenSSL DLL, точно совместимые с Qt 5.15.x (major/ABI/архитектура/патчи);
  OpenSSL 1.1.1 EOL — нужен поддерживаемый/пропатченный вариант и отдельное
  решение по лицензии/поддержке. Не смешивать 1.1.1 и 3.x.
- App-local CRT предпочтителен: `vcruntime140.dll`, `vcruntime140_1.dll`,
  `msvcp140.dll`; полный UCRT (`ucrtbase.dll` + `api-ms-win-crt-*.dll`) или
  KB2999226 + VC++ redist.
- NSIS 3.x; установщик per-user (`%LOCALAPPDATA%\LanChatWin7`).

### 5.3 Скрипт

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\windows\build-windows7.ps1 `
  -QtDir C:\Qt\5.15.2\msvc2019_64 `
  -OpenSslDir C:\OpenSSL\1.1.1w\x64
```

Проверки: Qt 5.15.x, `win32-msvc`, PE x64 у `Qt5Core.dll`, MSVC 19.2x,
обязательные Qt5-модули, `platforms\qwindows.dll`, OpenSSL x64, app-local
CRT/UCRT (если найдены), NSIS. Затем qmake/nmake, `windeployqt --release
--compiler-runtime --no-translations --no-opengl-sw`, проверка payload,
`makensis /DARCH=x64`. Выход:

```
dist/windows7/client/LanChat-Setup-Windows7-x64.exe
dist/windows7/client/SHA256SUMS.txt
dist/windows7/client/build-info.txt
```

`-MsvcRuntimeDir` и `-UcrtDir` позволяют указать каталоги явно. Если
app-local runtime нет, скрипт предупреждает; установщик тоже предупреждает,
но не блокирует. Для релиза это нужно решить до публикации.

### 5.4 Обязательные KB для целевой Windows 7

| KB | Назначение |
|---|---|
| KB2999226 | Universal CRT, если UCRT не app-local. |
| KB4490628 | Servicing stack; до KB4474419, обычно перезагрузка. |
| KB4474419 | SHA-2 code signing; иначе подпись может не проверяться. |
| KB3140245 | TLS 1.2 в Schannel/WinHTTP; ОС тоже должна быть обновлена. |

Нужна Windows 7 **SP1 build 7601**, x64. На «голой» SP1 установщик
показывает требование KB и просит подтверждение, а не падает молча. x86 —
только при подтверждённом парке; отдельный артефакт `-x86` и отдельный
smoke.

### 5.5 Ограничения legacy

- Нет локального кэша, outbox, поиска, QR-пейринга, админ-раздела,
  автообновления и сохранения сессии — это feature-freeze.
- WSS pin проверяется после handshake; для строгой модели используйте
  CA-pin и сетевую изоляцию.
- Qt 5.15 и Win7 EOL; нужен план вывода и security-патчи.
- Реальная сборка/линковка Qt 5.15.x/MSVC2019 в этом окружении не
  выполнялась.

## 6. CI

`.github/workflows/windows.yml`:

| Job | Runner | Что делает |
|---|---|---|
| `clients` / `windows10` | `windows-2022` | Qt 6.8.3 MSVC2022 + `qtwebsockets`, MSVC 2022, NSIS, installer + checksums |
| `windows7` (workflow `windows7.yml`, manual) | `[self-hosted, Windows, X64, win7-qt515]` | проверяет Qt 5.15.x/VS2019, собирает legacy installer |
| `server-windows` | `ubuntu-latest` | Go cross-compile Windows server, `SHA256SUMS`, artifact |

### 6.1 Windows 7 runner

GitHub-hosted `windows-2019` не содержит Qt 5.15.x, поэтому job не
притворяется, что она есть. Нужен self-hosted Windows x64 runner с:

- Qt 5.15.x MSVC2019 x64 в `C:\Qt\5.15.2\msvc2019_64` или в
  repository variable `QT5_ROOT`;
- Visual Studio 2019 / v142 и Windows SDK;
- NSIS 3.x;
- OpenSSL DLL, совместимые с Qt, в Qt `bin` или в каталоге из repository
  variable `WIN7_OPENSSL_DIR` (workflow передаёт его как `-OpenSslDir`).

Workflow `windows7.yml` запускается вручную и не влияет на windows10/server.
GitHub-hosted runners не содержат Qt 5.15.x, поэтому job возможен только на
своём runner или локально на Windows. Qt 5.15.2 и 5.15.19 — разные срезы:
версия Qt фиксируется в `build-info.txt`.

### 6.2 Signing в CI

Secrets:

- `WINDOWS_SIGN_PFX_BASE64` — base64 PFX (Code Signing, SHA-256);
- `WINDOWS_SIGN_PFX_PASSWORD` — пароль PFX.

Variable:

- `WINDOWS_SIGN_TIMESTAMP_URL` — RFC3161 timestamp URL.

Без secrets установщики собираются unsigned, а `build-info.txt` пишет
`signed=no`. Такие файлы нельзя публиковать как релиз. Workflow декодирует
PFX во временный файл runner и удаляет его в `always()` шаге; `.pfx`,
пароль и приватный ключ никогда не коммитятся.

### 6.3 Artifacts

- `lanchat-windows10-client` — `LanChat-Setup-Windows10-11-x64.exe`, `SHA256SUMS.txt`,
  `build-info.txt`.
- `lanchat-windows7-client` — `LanChat-Setup-Windows7-x64.exe`, checksums, info.
- `lanchat-windows10-server` — server EXE, checksums, `BUILD-INFO.txt`,
  known issues/smoke evidence (если файлы есть в `dist/`).

`lanchat-windows10-client` собран 2026-11-25 и приложен к релизу v0.4.0.
Artifacts CI не равны production-релизу: нужен smoke на целевой ОС, подпись
и проверка checksums на машине пользователя.

## 7. Подпись

Windows Code Signing, SHA-256 + RFC3161 timestamp. Подписывать оба
исполняемых артефакта: `lanchat.exe`/`LanChatWin7.exe` внутри payload и
установщик; желательно также uninstaller.

```bat
signtool sign /fd SHA256 /td SHA256 /tr <RFC3161-url> ^
  /f cert.pfx /p <password> LanChat-Setup-Windows10-11-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows10-11-x64.exe
certutil -hashfile LanChat-Setup-Windows10-11-x64.exe SHA256
```

```powershell
Get-AuthenticodeSignature .\LanChat-Setup-Windows10-11-x64.exe
Get-FileHash .\LanChat-Setup-Windows10-11-x64.exe -Algorithm SHA256
```

- SHA-1 fallback не делать. На Win7 без KB4474419 + KB4490628 SHA-256
  подпись может не проверяться — это требование к ОС.
- Сертификат и пароль — только в CI secret store; не в Git, не в README,
  не в логах.
- Публиковать installer, SHA-256, release notes; желательно SBOM.
- SmartScreen без репутации может предупреждать даже при валидной подписи;
  не обещать «без предупреждений».

## 8. Smoke-тест

Сборка без smoke — не релиз.

| Цель | Минимум |
|---|---|
| Modern client | Чистая Win10 22H2 x64, Win11 24H2/25H2; 125/150% DPI, dark mode; вход, чат, файл, задания, трей, автозапуск, upgrade/uninstall |
| Legacy client | Чистая Win7 SP1 x64 с KB2999226/KB4490628/KB4474419/KB3140245; HDD/2 ГБ RAM, AV, RDP-сессия; вход, чат, файл, «Избранное», задания, трей, RDP, upgrade/uninstall |
| Server | Чистая Win10/11 x64 VM; нормальный локальный data dir после фикса `db.Open`; TLS, bootstrap, health, storage/quota/cleanup, firewall, restart; отдельно — проверка копии БД/данных |

Legacy-чек-лист подробно — `legacy-win7/README.md` §11; modern —
`desktop/packaging/README.md`; server — `deploy/README.md` (Linux) плюс
Windows-пункты выше.

## 9. Что не сделано и почему

- `dist/windows10/client/LanChat-Setup-Windows10-11-x64.exe` собран в CI и приложен к релизу,
  но не подписан и не прошёл smoke на чистой Windows 10/11 VM.
- `dist/windows7/client/LanChat-Setup-Windows7-x64.exe` отсутствует: нет Qt 5.15.x,
  MSVC2019 и NSIS; self-hosted runner не зарегистрирован.
- Windows 7 server отсутствует: Go 1.21+ не поддерживает Win7.
- Server EXE собран чисто, без overlay, и запускается с обычным локальным
  data dir; это всё ещё тестовый артефакт до smoke на реальной Windows.
- Нет подписанных артефактов, Windows smoke, MSI/MSIX, Windows service,
  Windows-бэкап-скрипта и автообновления.
- CI не заменяет ручную проверку Win7/10/11 и не доказывает отсутствие
  проблем с Qt/OpenSSL/AV.

## 10. Troubleshooting

| Симптом | Проверить |
|---|---|
| `qmake.exe not found` | `-QtDir` указывает на prefix или `bin`; Qt в PATH; для self-hosted — `QT5_ROOT`. |
| `Qt 6.8 or newer is required` | Версия Qt и MSVC-архитектура (`win64_msvc2022_64`). |
| `QMAKE_XSPEC=...` не `win32-msvc` | Установлен MinGW/Qt для другой платформы; нужен MSVC-пакет. |
| `cl.exe`/`nmake.exe not found` | Запустить из x64 Native Tools Prompt или `ilammy/msvc-dev-cmd`; для legacy — v142. |
| `Qt6WebSockets.dll`/`Qt6Sql.dll` нет | Qt установлен без модулей; добавьте `qtwebsockets`, SQLite driver. |
| Нет TLS backend в payload | Проверить `plugins\tls` в Qt и вывод `windeployqt`; без него HTTPS не работает. |
| `makensis.exe not found` | Установить NSIS 3.x или передать PATH; на self-hosted — заранее. |
| Checksum mismatch | Пересобрать; сравнить `SHA256SUMS.txt` и файл; не публиковать. |
| Server: `invalid uri authority: C:` | Исправлено в `db.Open`; обновите бинарник из текущей сборки. |
| Server: `undefined: syscall.Statfs` | Исправлено build-tagged `storage_unix.go`/`storage_windows.go`; обновите исходники. |
| Win7 installer отказывает | Это нормально: только Win7 SP1 x64; Win8+ → modern installer. |
| Win7 app не стартует | UCRT/KB2999226, VC++ runtime, OpenSSL DLL, KB4474419; проверить зависимости. |

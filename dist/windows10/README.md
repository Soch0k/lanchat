# Windows 10/11 x64 artifacts

Состояние на 2026-11-25. Server собран cross-compile на Linux; клиентский
установщик собран в GitHub Actions на `windows-2022` (Qt 6.8.3 MSVC2022,
NSIS 3). Локально в Linux Windows-клиент не собирается.

## Что уже есть

### `server/lanchat-server.exe`

- Тип: `PE32+ executable for MS Windows 10.00 (console), x86-64`.
- Размер: **13 862 400** байт.
- SHA-256: `bdd64694e925809f0b981654d58f20a3bee1c78ed45398dc6e0b00e40e080ef2`.
- Go 1.27.0, `GOOS=windows GOARCH=amd64`, `CGO_ENABLED=0`,
  `-trimpath -ldflags="-s -w"`.
- Собран чисто, без overlay: `DiskStats` вынесен в build-tagged
  `storage_unix.go` / `storage_windows.go`, `db.Open` корректно формирует
  `file:///C:/...`. Подтверждено `overlay_used=no` в `BUILD-INFO.txt`.
- Wine 11.20 smoke: сервер запускается с обычным `Z:\...` путём, создаёт
  SQLite WAL, CA и TLS, отвечает на `/api/v1/health` по HTTP и HTTPS.
  Это не тест на реальной Windows; см. `server/WINE-SMOKE.txt`.
- Windows 7 server **не поддерживается и не собран**: Go 1.21+ требует
  Windows 10 / Server 2016+. Для Win7 предназначен только legacy-клиент.

Файлы:

```
dist/windows10/server/lanchat-server.exe
dist/windows10/server/lanchat-server.exe.sha256
dist/windows10/server/SHA256SUMS
dist/windows10/server/BUILD-INFO.txt
dist/windows10/server/KNOWN-ISSUES.txt
dist/windows10/server/WINE-SMOKE.txt
```

Проверка:

```powershell
Get-FileHash .\dist\windows10\server\lanchat-server.exe -Algorithm SHA256
Get-Content .\dist\windows10\server\SHA256SUMS
```

```bash
cd dist/windows10/server
sha256sum -c SHA256SUMS
file lanchat-server.exe
```

Запуск на Windows 10/11 x64 — только как console-процесс, без службы и
установщика (для реальной эксплуатации используйте systemd/Linux-сервер или
оформите службу Windows отдельно):

```bat
set LANCHAT_DATA_DIR=C:\ProgramData\LanChat
set LANCHAT_HTTPS_ADDR=:8443
set LANCHAT_HTTP_ADDR=127.0.0.1:8080
set LANCHAT_TLS=on
lanchat-server.exe
```

Не публикуйте этот бинарник как готовую Windows-сборку до smoke-теста на
чистой Windows 10/11 VM и подписи.

## Клиентский установщик

`client/LanChat-Setup-Windows10-11-x64.exe` **собран** в GitHub Actions
(run `45774524313`, job `windows-2022`, Qt 6.8.3 MSVC2022, NSIS).
Версия 0.4.0, файл приложен к релизу
[v0.4.2](https://github.com/Soch0k/lanchat/releases/tag/v0.4.2).

```
Размер:  39 038 624 байт
SHA-256: e42b86a54ad848a734b2b4298211e6ae4df0d32f89ee9b4352029df6fc0b80d8
Тип:     NSIS 3 Unicode self-extracting installer (PE32 stub, payload x64)
```

Внутри: `lanchat.exe`, Qt 6.8.3 (Core/Gui/Widgets/Network/WebSockets/Sql/
Concurrent/Svg), platform/SQLite/TLS-плагины, app-local VC++ runtime.
Установка per-user в `%LOCALAPPDATA%\LanChat\App`, без UAC. Файл **не
подписан**, smoke на чистой Windows 10/11 не выполнялся.

```
dist/windows10/client/LanChat-Setup-Windows10-11-x64.exe
dist/windows10/client/SHA256SUMS.txt
dist/windows10/client/build-info.txt
```

`build-info.txt` фиксирует версию Qt/MSVC, SHA-256 и commit, из которого
собрано. Локальная копия installer'а в git не коммитится — скачивайте из
релиза или артефакта Actions.

### Требования для клиента

- Windows 10/11 x64 build-хост (не Windows 7);
- Visual Studio 2022, MSVC v143 x64, `cl.exe` + `nmake.exe`;
- Qt **6.8 LTS** MSVC2022 x64: Widgets, Network, WebSockets, Sql, Concurrent,
  SQLite driver `qsqlite.dll`, TLS backend (`qschannelbackend.dll` или
  OpenSSL-плагин), `windeployqt.exe`;
- NSIS 3.x (`makensis.exe`);
- для релиза — Code Signing сертификат SHA-256 + RFC3161 timestamp.

### Сборка клиента

Из корня репозитория в PowerShell:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\windows\build-windows10.ps1 `
  -QtDir C:\Qt\6.8.3\msvc2022_64
```

Скрипт проверит Qt >= 6.8, MSVC 2022, модули, SQLite/TLS-плагины, NSIS,
соберёт release через qmake/nmake, выполнит `windeployqt`, проверит payload
и соберёт NSIS. Он не скачивает Qt/NSIS и падает с понятным сообщением, если
чего-то нет. Подпись (опционально):

```powershell
$env:LANCHAT_SIGN_PFX_PASSWORD = "<password>"
.\scripts\windows\build-windows10.ps1 -QtDir C:\Qt\6.8.3\msvc2022_64 `
  -Sign -PfxPath C:\certs\lanchat.pfx `
  -TimestampUrl http://timestamp.example.local
```

Ручной эквивалент:

```bat
cd /d <repo>\desktop
C:\Qt\6.8.3\msvc2022_64\bin\qmake.exe lanchat.pro -spec win32-msvc "CONFIG+=release"
nmake /NOLOGO release

mkdir dist
copy build\release\lanchat.exe dist\ 2>nul || copy build\lanchat.exe dist\
C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe --release --compiler-runtime ^
  --no-translations --no-system-d3d-compiler --no-opengl-sw dist\lanchat.exe

mkdir ..\dist\windows10\client
"C:\Program Files (x86)\NSIS\makensis.exe" /DVERSION=0.4.0 ^
  /DVERSION_QUAD=0.4.0.0 /DPAYLOAD_DIR=dist ^
  /DOUTFILE=..\dist\windows10\client\LanChat-Setup-Windows10-11-x64.exe ^
  packaging\windows\lanchat.nsi
```

Точный путь `lanchat.exe` зависит от mkspec (`build\release\` или `build\`);
скрипт ищет его рекурсивно и проверяет PE machine x64.

### CI

`.github/workflows/windows.yml`, job `clients`, matrix `windows10`:
`windows-2022`, Qt 6.8.3 MSVC2022, `qtwebsockets`, MSVC v143, NSIS,
checksums и artifact `lanchat-windows10-client`. Подпись включается только
при наличии secrets; без них установщик не является релизным.

## Подпись и публикация

```bat
signtool sign /fd SHA256 /td SHA256 /tr <RFC3161-url> /f cert.pfx /p <password> LanChat-Setup-Windows10-11-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows10-11-x64.exe
certutil -hashfile LanChat-Setup-Windows10-11-x64.exe SHA256
```

Подписывать нужно и `lanchat.exe` внутри payload, и установщик; SHA-1
fallback не использовать. Пароль/`.pfx` — только в CI secret store, не в
репозитории. Подробная матрица, Win7 KB и ограничения:
`docs/13-windows-builds.md`.

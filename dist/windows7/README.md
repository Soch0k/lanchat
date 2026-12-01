# Windows 7 SP1 x64 artifacts (legacy)

Состояние на 2026-11-25. Windows 7-клиент **собран** в GitHub Actions
`windows-2022` с Qt 5.15.2 MSVC2019 x64 (toolset v142) и приложен к релизу
v0.5.2. Локальная сборка на Windows остаётся запасным вариантом.

## Что уже есть

```
Размер:  36 566 319 байт
SHA-256: 787099491f215b29228c6d7d90624b56bd85db60871a5cecc5a62b43772845f8
Qt:      5.15.2 MSVC2019 x64
MSVC:    19.29.30159 (v142)
```

Файлы:

```
dist/windows7/client/LanChat-Setup-Windows7-x64.exe
dist/windows7/client/SHA256SUMS.txt
dist/windows7/client/build-info.txt
```

Скачать: [LanChat-Setup-Windows7-x64.exe](https://github.com/Soch0k/lanchat/releases/download/v0.5.2/LanChat-Setup-Windows7-x64.exe).

`dist/windows7/server/` намеренно отсутствует: Go 1.27 требует Windows 10 /
Server 2016+, поэтому Windows 7 server не поддерживается и не обещается.
Легаси-клиент работает с сервером, запущенным на Windows 10+ или Linux.

## Требования для клиента

- Windows 7 **SP1 x64** — целевая ОС; сборка выполняется на Windows x64
  build-машине (Windows 10/11/Server 2019) с MSVC2019. Запуск и smoke —
  обязательно на целевой Win7 SP1.
- Qt **5.15.x**, MSVC2019 x64: Widgets, Network, WebSockets, Sql,
  Concurrent. Проще всего использовать официальный **Qt 5.15.2**
  MSVC2019 x64 — последний открытый binary. **5.15.19-lts-lgpl** нужен,
  если организация собрала его сама или имеет соответствующую лицензию;
  скрипт принимает оба варианта.
- MSVC 2019, toolset **v142**, `cl.exe` 19.2x, `nmake.exe`; в `.pro` уже
  заданы `_WIN32_WINNT=0x0601`, `WINVER=0x0601`.
- OpenSSL DLL, **точно совместимые** с конкретной сборкой Qt 5.15.x
  (`libssl*.dll`, `libcrypto*.dll`, x64), app-local.
- NSIS 3.x (`makensis.exe`).
- app-local CRT: `vcruntime140.dll`, `vcruntime140_1.dll`, `msvcp140.dll`
  (VC++ 2019 x64 redist) и, предпочтительно, полный UCRT (`ucrtbase.dll` +
  `api-ms-win-crt-*.dll`). Альтернатива — KB2999226 + VC++ Redistributable,
  но тогда установка перестаёт быть полностью per-user.
- Для релиза — Code Signing SHA-256 + RFC3161 timestamp.

## Сборка

Из корня репозитория в PowerShell на build-машине:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\windows\build-windows7.ps1 `
  -QtDir C:\Qt\5.15.2\msvc2019_64 `
  -OpenSslDir C:\OpenSSL\1.1.1w\x64
```

Скрипт проверяет Qt 5.15.x, MSVC 2019 (19.2x), x64 PE у Qt/OpenSSL,
модули Qt5, OpenSSL, app-local CRT/UCRT, NSIS; собирает release, выполняет
`windeployqt`, проверяет payload и вызывает `makensis` с `/DARCH=x64`.
Параметры `-MsvcRuntimeDir` и `-UcrtDir` позволяют указать каталоги CRT
явно; без них скрипт ищет `VCToolsRedistDir` и Windows SDK.

Подпись (опционально):

```powershell
$env:LANCHAT_SIGN_PFX_PASSWORD = "<password>"
.\scripts\windows\build-windows7.ps1 `
  -QtDir C:\Qt\5.15.2\msvc2019_64 `
  -OpenSslDir C:\OpenSSL\1.1.1w\x64 `
  -Sign -PfxPath C:\certs\lanchat.pfx `
  -TimestampUrl http://timestamp.example.local
```

Ручной эквивалент:

```bat
cd /d <repo>\legacy-win7
C:\Qt\5.15.2\msvc2019_64\bin\qmake.exe lanchat-win7.pro -spec win32-msvc "CONFIG+=release"
nmake /NOLOGO release

mkdir dist-win7
copy bin\LanChatWin7.exe dist-win7\
C:\Qt\5.15.2\msvc2019_64\bin\windeployqt.exe --release --compiler-runtime ^
  --no-translations --no-opengl-sw dist-win7\LanChatWin7.exe

rem скопировать libssl*.dll/libcrypto*.dll, vcruntime140*.dll, msvcp140.dll,
rem ucrtbase.dll и api-ms-win-crt-*.dll в dist-win7\

mkdir ..\dist\windows7\client
"C:\Program Files (x86)\NSIS\makensis.exe" /DVERSION=0.4.0 ^
  /DVERSION_QUAD=0.4.0.0 /DARCH=x64 /DPAYLOAD_DIR=dist-win7 ^
  /DOUTFILE=..\dist\windows7\client\LanChat-Setup-Windows7-x64.exe ^
  packaging\windows\lanchat-win7.nsi
```

Установщик per-user: `%LOCALAPPDATA%\LanChatWin7`, без UAC; на Windows 8+
отказывает и отправляет к `LanChat-Setup-Windows10-11-x64.exe`. x86 не собирается без
подтверждённого парка 32-битных машин.

## Обязательные обновления Windows 7

| Обновление | Зачем |
|---|---|
| **KB2999226** | Universal CRT для MSVC2019-сборки (если нет app-local UCRT). |
| **KB4490628** | Servicing stack; ставится до KB4474419, обычно с перезагрузкой. |
| **KB4474419** | Поддержка SHA-2 подписи кода/установщика. |
| **KB3140245** | TLS 1.2 в Schannel/WinHTTP (клиент использует OpenSSL, но ОС тоже должна быть обновлена). |

На «голой» SP1 установщик показывает предупреждение по отсутствующим KB и
требует подтверждения; без UCRT приложение может не запуститься. Проверять
на чистой Win7 SP1 x64 VM с HDD/2 ГБ RAM и корпоративным AV.

## CI

`.github/workflows/windows7.yml`:

- `runs-on: windows-2022` (GitHub-hosted);
- MSVC v142 через `ilammy/msvc-dev-cmd`, Qt 5.15.2 MSVC2019 x64 через
  `install-qt-action` (Qt WebSockets входит в base-архив 5.15.2);
- NSIS уже установлен на образе; OpenSSL 1.1.1w берётся из Qt `bin` или
  скачивается;
- запускается по push в `legacy-win7/**`, `scripts/windows/**` и вручную;
- artifact: `lanchat-windows7-client` (`LanChat-Setup-Windows7-x64.exe`,
  checksums, build-info).

## Проверка и подпись

```powershell
Get-FileHash .\dist\windows7\client\LanChat-Setup-Windows7-x64.exe -Algorithm SHA256
Get-Content .\dist\windows7\client\SHA256SUMS.txt
```

```bat
signtool sign /fd SHA256 /td SHA256 /tr <RFC3161-url> /f cert.pfx /p <password> LanChatWin7.exe
signtool sign /fd SHA256 /td SHA256 /tr <RFC3161-url> /f cert.pfx /p <password> LanChat-Setup-Windows7-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows7-x64.exe
certutil -hashfile LanChat-Setup-Windows7-x64.exe SHA256
```

Без KB4474419 + KB4490628 подпись SHA-256 на чистой Win7 может не
проверяться; SHA-1 fallback не добавлять. Установщик не является релизным,
пока не подписан и не прошёл smoke на целевой Win7 SP1 VM. Полная матрица,
smoke-чек-лист и ограничения: `docs/13-windows-builds.md`.

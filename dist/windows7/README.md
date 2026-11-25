# Windows 7 SP1 x64 artifacts (legacy)

Состояние на 2026-11-25. В этом Linux-окружении Windows 7-клиент и
установщик собрать нельзя: нет Qt 5.15.19, MSVC2019 и NSIS. Фейковые
EXE/установщики не создавались. GitHub-hosted `windows-2022` собирает только
modern-клиент; для Win7 нужен self-hosted runner с Qt 5.15.19.

## Что уже есть

Пока **ничего**. Ожидаемые пути после Windows/CI-сборки:

```
dist/windows7/client/LanChat-Setup-Win7.exe
dist/windows7/client/SHA256SUMS.txt
dist/windows7/client/build-info.txt
```

`dist/windows7/server/` намеренно отсутствует: Go 1.27 требует Windows 10 /
Server 2016+, поэтому Windows 7 server не поддерживается и не обещается.
Легаси-клиент работает с сервером, запущенным на Windows 10+ или Linux.

## Требования для клиента

- Windows 7 **SP1 x64** — целевая ОС; сборка выполняется на Windows x64
  build-машине (Windows 10/11/Server 2019) с MSVC2019. Запуск и smoke —
  обязательно на целевой Win7 SP1.
- Qt **5.15.19-lts-lgpl**, MSVC2019 x64: Widgets, Network, WebSockets, Sql,
  Concurrent. Официальные открытые binary-пакеты Qt 5.15 фактически
  заканчиваются на 5.15.2; 5.15.19 нужно собрать/иметь внутри организации и
  проверить LGPL-условия. Workflow не скачивает и не выдумывает эту версию.
- MSVC 2019, toolset **v142**, `cl.exe` 19.2x, `nmake.exe`; в `.pro` уже
  заданы `_WIN32_WINNT=0x0601`, `WINVER=0x0601`.
- OpenSSL DLL, **точно совместимые** с конкретной сборкой Qt 5.15.19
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
  -QtDir C:\Qt\5.15.19\msvc2019_64 `
  -OpenSslDir C:\OpenSSL\1.1.1\x64
```

Скрипт проверяет ровно Qt 5.15.19, MSVC 2019 (19.2x), x64 PE у Qt/OpenSSL,
модули Qt5, OpenSSL, app-local CRT/UCRT, NSIS; собирает release, выполняет
`windeployqt`, проверяет payload и вызывает `makensis` с `/DARCH=x64`.
Параметры `-MsvcRuntimeDir` и `-UcrtDir` позволяют указать каталоги CRT
явно; без них скрипт ищет `VCToolsRedistDir` и Windows SDK.

Подпись (опционально):

```powershell
$env:LANCHAT_SIGN_PFX_PASSWORD = "<password>"
.\scripts\windows\build-windows7.ps1 `
  -QtDir C:\Qt\5.15.19\msvc2019_64 `
  -OpenSslDir C:\OpenSSL\1.1.1\x64 `
  -Sign -PfxPath C:\certs\lanchat.pfx `
  -TimestampUrl http://timestamp.example.local
```

Ручной эквивалент:

```bat
cd /d <repo>\legacy-win7
C:\Qt\5.15.19\msvc2019_64\bin\qmake.exe lanchat-win7.pro -spec win32-msvc "CONFIG+=release"
nmake /NOLOGO release

mkdir dist-win7
copy bin\LanChatWin7.exe dist-win7\
C:\Qt\5.15.19\msvc2019_64\bin\windeployqt.exe --release --compiler-runtime ^
  --no-translations --no-opengl-sw dist-win7\LanChatWin7.exe

rem скопировать libssl*.dll/libcrypto*.dll, vcruntime140*.dll, msvcp140.dll,
rem ucrtbase.dll и api-ms-win-crt-*.dll в dist-win7\

mkdir ..\dist\windows7\client
"C:\Program Files (x86)\NSIS\makensis.exe" /DVERSION=0.2.0 ^
  /DVERSION_QUAD=0.2.0.0 /DARCH=x64 /DPAYLOAD_DIR=dist-win7 ^
  /DOUTFILE=..\dist\windows7\client\LanChat-Setup-Win7.exe ^
  packaging\windows\lanchat-win7.nsi
```

Установщик per-user: `%LOCALAPPDATA%\LanChatWin7`, без UAC; на Windows 8+
отказывает и отправляет к `LanChat-Setup-Win10+.exe`. x86 не собирается без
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

`.github/workflows/windows.yml`, job `clients`, matrix `windows7`:

- `runs-on: [self-hosted, Windows, X64, win7-qt515]`;
- на runner должен быть установлен Qt 5.15.19 MSVC2019 x64 (по умолчанию
  `C:\Qt\5.15.19\msvc2019_64`, либо repository variable `QT5_ROOT`),
  VS2019/v142 и NSIS; OpenSSL DLL — в Qt `bin` или в каталоге из
  repository variable `WIN7_OPENSSL_DIR`;
- GitHub-hosted `windows-2019` **не** содержит Qt 5.15.19, поэтому сборка
  туда не перекладывается и доступность не выдумывается;
- пока self-hosted runner не зарегистрирован, job остаётся в очереди;
  windows10/server jobs от него не зависят (`fail-fast: false`);
- artifact: `lanchat-windows7-client`.

## Проверка и подпись

```powershell
Get-FileHash .\dist\windows7\client\LanChat-Setup-Win7.exe -Algorithm SHA256
Get-Content .\dist\windows7\client\SHA256SUMS.txt
```

```bat
signtool sign /fd SHA256 /td SHA256 /tr <RFC3161-url> /f cert.pfx /p <password> LanChatWin7.exe
signtool sign /fd SHA256 /td SHA256 /tr <RFC3161-url> /f cert.pfx /p <password> LanChat-Setup-Win7.exe
signtool verify /pa /all /v LanChat-Setup-Win7.exe
certutil -hashfile LanChat-Setup-Win7.exe SHA256
```

Без KB4474419 + KB4490628 подпись SHA-256 на чистой Win7 может не
проверяться; SHA-1 fallback не добавлять. Установщик не является релизным,
пока не подписан и не прошёл smoke на целевой Win7 SP1 VM. Полная матрица,
smoke-чек-лист и ограничения: `docs/13-windows-builds.md`.

# Windows 7 installer

Script: `lanchat-win7.nsi`. Full packaging context: `../README.md`.

Separate artifact from `LanChat-Setup-Windows10-11-x64.exe`. Do not mix Qt 5/Qt 6 DLLs,
payload directories, signing identities, or support branches.

## Build payload (Windows, Qt 5.15.x + MSVC2019)

```bat
cd <repo>\legacy-win7
C:\Qt\5.15.2\msvc2019_64\bin\qmake.exe lanchat.pro
nmake /NOLOGO release

rmdir /S /Q dist-win7
mkdir dist-win7
copy bin\LanChatWin7.exe dist-win7\
C:\Qt\5.15.2\msvc2019_64\bin\windeployqt.exe ^
  --release --no-translations --no-opengl-sw dist-win7\LanChatWin7.exe
```

Add app-local runtime (preferred for per-user install): `vcruntime140.dll`,
`vcruntime140_1.dll`, `msvcp140.dll`, and full UCRT (`ucrtbase.dll` plus
`api-ms-win-crt-*.dll`). Verify `Qt5WebSockets.dll` and `Qt5Concurrent.dll`
are present, and that `libssl`/`libcrypto` exactly match the Qt build. Remove
`.pdb`, debug DLLs, `Qt5WebEngine*`, QML and unused plugins.

## Build installer

```bat
cd <repo>\legacy-win7
"C:\Program Files (x86)\NSIS\makensis.exe" ^
  /DVERSION=0.4.0 ^
  /DVERSION_QUAD=0.4.0.0 ^
  /DARCH=x64 ^
  /DPAYLOAD_DIR=dist-win7 ^
  packaging\windows\lanchat-win7.nsi

rem x86: only when real 32-bit machines exist; separate artifact name
"C:\Program Files (x86)\NSIS\makensis.exe" ^
  /DVERSION=0.4.0 /DVERSION_QUAD=0.4.0.0 ^
  /DARCH=x86 ^
  /DOUTFILE=LanChat-Setup-Windows7-x86.exe ^
  /DPAYLOAD_DIR=dist-win7-x86 ^
  packaging\windows\lanchat-win7.nsi
```

Output: `LanChat-Setup-Windows7-x64.exe` (x64) or
`LanChat-Setup-Windows7-x86.exe`. Install dir:
`%LOCALAPPDATA%\LanChatWin7`; settings:
`HKCU\Software\LanChat\LanChat Win7`; autostart:
`HKCU\...\Run\LanChatWin7`; uninstall key: `...\Uninstall\LanChatWin7`.

Preflight checks:

- Windows 7 only; Windows 8+ is sent to `LanChat-Setup-Windows10-11-x64.exe`;
- build 7601 / SP1 required;
- exact architecture of the artifact;
- advisory KB check for KB2999226 (UCRT), KB4474419 (SHA-2), KB4490628
  (servicing stack), KB3140245 (TLS 1.2) via `Component Based Servicing`;
- post-copy warning if app-local UCRT/VC++/OpenSSL DLLs are missing;
- optional process check with `/DHAVE_NSPROCESS` + `nsProcess` plugin;
- QSettings preserved by default on uninstall; Run key and uninstall entry
  always removed.

## Sign

Sign `LanChatWin7.exe` and the installer with SHA-256 + RFC3161 timestamp:

```bat
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
  /f cert.pfx /p <password> LanChatWin7.exe
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
  /f cert.pfx /p <password> LanChat-Setup-Windows7-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows7-x64.exe
certutil -hashfile LanChat-Setup-Windows7-x64.exe SHA256
```

Without KB4474419 + KB4490628 a clean Win7 may not validate a SHA-256
signature. Do not add a SHA-1 fallback.

## Feature freeze

Legacy receives protocol compatibility and critical security fixes only. Do
not publish it as the main client, add modern features, or let it block the
modern release. No auto-update: replace with a new signed installer after
manual SHA-256/signature verification.

## Not tested

`makensis` and a real Windows 7/Qt 5.15/MSVC2019 environment are unavailable
here. The installer was not compiled; KB detection, app-local CRT, OpenSSL,
signature validation, tray/autostart and upgrade/uninstall on Win7 SP1 are
unverified. Use a clean Win7 SP1 VM (with and without KB2999226), HDD/2 GB RAM,
corporate AV, and paths with spaces/Cyrillic.

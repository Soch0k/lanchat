# Windows 10/11 x64 installer

Script: `lanchat.nsi`. Full packaging context: `../README.md`.

## Build

From `desktop/` in «x64 Native Tools Command Prompt for VS 2022»:

```bat
C:\Qt\6.8.0\msvc2022_64\bin\qmake.exe lanchat.pro
nmake /NOLOGO release

rmdir /S /Q dist
mkdir dist
copy build\release\lanchat.exe dist\
C:\Qt\6.8.0\msvc2022_64\bin\windeployqt.exe ^
  --release --no-translations --no-system-d3d-compiler ^
  --no-opengl-sw --compiler-runtime dist\lanchat.exe
```

Payload must contain `platforms\qwindows.dll`, Qt 6 DLLs, a working TLS
backend, and app-local `vcruntime140.dll`/`msvcp140.dll`. Test on a clean
Win10/11 VM without Qt or Visual Studio.

## Installer

```bat
cd /d <repo>\desktop
"C:\Program Files (x86)\NSIS\makensis.exe" ^
  /DVERSION=0.4.0 ^
  /DVERSION_QUAD=0.4.0.0 ^
  /DPAYLOAD_DIR=dist ^
  packaging\windows\lanchat.nsi
```

Optional defines:

- `/DOUTFILE=LanChat-Setup-Windows10-11-x64.exe`;
- `/DHAVE_NSPROCESS` — compile the optional running-process check; requires
  the `nsProcess` NSIS plugin in the plugin path.

Result: per-user installer in `desktop\`. It installs to
`%LOCALAPPDATA%\LanChat\App` without UAC, creates Start Menu shortcuts,
optional desktop shortcut/autostart, uninstaller and uninstall registry entry.
It preserves `%LOCALAPPDATA%\LanChat\LanChatModern` and
`HKCU\Software\LanChat\LanChatModern` on upgrade and by default on uninstall.
Autostart uses the same `HKCU\...\Run\LanChatModern` value as the app; the
in-app toggle may show "off" until toggled because the installer does not write
the QSettings `ui/autostart` value.

## Sign

```bat
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
  /f cert.pfx /p <password> LanChat-Setup-Windows10-11-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows10-11-x64.exe
certutil -hashfile LanChat-Setup-Windows10-11-x64.exe SHA256
```

Never commit the `.pfx`, password, or private key. Publish SHA-256 and release
notes next to the installer.

## Not tested

`makensis` is not available in this environment, so the `.nsi` has not been
compiled. MSVC/Qt build, windeployqt payload, VC runtime, autostart, upgrade,
uninstall and signing are not tested here. Validate on Win10 22H2 and
Win11 24H2/25H2 (125/150% DPI, dark mode) before release.

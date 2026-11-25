# LanChat v0.4.0 — Windows 10/11 + Windows 7 + Android

Релиз с явными именами файлов по платформам и исправленным экраном входа
Windows-клиента.

## Файлы релиза

| Файл | Платформа | Что это |
|---|---|---|
| `LanChat-Setup-Windows10-11-x64.exe` | **Windows 10/11 x64** | Modern-клиент, Qt 6.8, NSIS, per-user |
| `LanChat-Setup-Windows7-x64.exe` | **Windows 7 SP1 x64** | Legacy-клиент, Qt 5.15, отдельный установщик |
| `LanChat-Server-Windows-x64.exe` | Windows 10/11 x64 | Сервер как console-процесс |
| `LanChat-Android-10plus-debug.apk` | **Android 10+** | Debug APK |
| `SHA256SUMS.txt` | — | Контрольные суммы всех файлов |

> Windows 7 installer добавляется в релиз после сборки на Windows-машине
> с Qt 5.15.x/MSVC2019. Если файла `...-Windows7-x64.exe` нет в списке
> assets, значит сборка ещё не приложена.

Текущие SHA-256:

```text
0d0b98095accfa8da4500a305a528a8cd9aa707240fcb664fa923ac86d7d1de5  LanChat-Setup-Windows10-11-x64.exe
0a641a0e1adf0b719c34a2b7e269d6db38026ceecc90521ef4c19966a69fae03  LanChat-Server-Windows-x64.exe
a5bcd5cde206cb2aa65a46ca333b444f4ccee3bfe87e151e4436ea6c77882eda  LanChat-Android-10plus-debug.apk
```

SHA-256 для `LanChat-Setup-Windows7-x64.exe` будет добавлен в
`SHA256SUMS.txt` после сборки.

## Что изменилось

- Исправлен экран входа modern-клиента: подписи расположены над полями,
  поля логина и пароля имеют одинаковую ширину при 100/125/150% DPI.
- Имена артефактов теперь содержат платформу: `Windows10-11`, `Windows7`,
  `Android-10plus`, `Server-Windows`.
- Сборка Windows 7 принимает Qt **5.15.2** (последний официальный
  open-source binary) и **5.15.19-lts-lgpl** при наличии лицензии.
- `Qt5Concurrent.dll` принудительно попадает в Win7 payload, даже если
  `windeployqt` её пропустил.
- Версия приложения и сервера — `0.4.0`.
- Добавлена инструкция `docs/14-windows-local-build-and-release.md`.

## Установка Windows 10/11

1. Скачайте `LanChat-Setup-Windows10-11-x64.exe`.
2. Запустите без прав администратора: установка в
   `%LOCALAPPDATA%\LanChat\App`.
3. SmartScreen может предупредить: файл не подписан.
4. Сервер, CA и fingerprint задаются по шестерне на экране входа.

## Установка Windows 7

1. Скачайте `LanChat-Setup-Windows7-x64.exe`, когда он появится в релизе.
2. Нужна Windows 7 **SP1 x64** с KB4474419, KB4490628, KB2999226,
   KB3140245.
3. Установка per-user в `%LOCALAPPDATA%\LanChatWin7`, без UAC.
4. Этот установщик отказывается ставиться на Windows 10/11.

Сборка Win7 на своей машине:

```bat
git clone https://github.com/Soch0k/lanchat.git
cd lanchat
powershell -NoProfile -ExecutionPolicy Bypass ^
  -File scripts\windows\build-windows7.ps1 ^
  -QtDir C:\Qt\5.15.2\msvc2019_64 ^
  -OpenSslDir C:\OpenSSL\1.1.1w\x64
```

Подробно: `docs/14-windows-local-build-and-release.md`.

## Android

`LanChat-Android-10plus-debug.apk` — debug-сборка для Android 10+. Разрешите
установку из неизвестных источников. Сервер должен быть доступен по LAN-IP,
не `127.0.0.1`; подключение — по QR из desktop или вручную.

## Сервер

`LanChat-Server-Windows-x64.exe` — console-сервер для Windows 10/11 x64.
Для постоянной эксплуатации предпочтителен Linux/systemd; Windows-служба в
релиз не входит.

## Проверка

```powershell
Get-FileHash .\LanChat-Setup-Windows10-11-x64.exe -Algorithm SHA256
Get-FileHash .\LanChat-Setup-Windows7-x64.exe -Algorithm SHA256
Get-Content .\SHA256SUMS.txt
```

## Известные ограничения

- Windows-файлы **не подписаны**; SmartScreen может предупреждать.
- Windows 10/11 installer требует smoke на чистой VM.
- Windows 7 installer требует smoke на чистой Win7 SP1 x64 VM.
- Android APK — debug, без release signing.
- Нет E2EE, mDNS autodiscovery и автоматической установки обновлений.
- Это тестовый MVP, не production-релиз.

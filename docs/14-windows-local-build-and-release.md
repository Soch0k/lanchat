# 14. Сборка на Windows и следующий релиз

Практическая инструкция: что установить на Windows-машину, как собрать
modern-клиент и legacy-клиент для Windows 7 и как выложить релиз с
однозначными именами файлов.

Оба Windows-клиента уже собираются в GitHub Actions: modern —
`.github/workflows/windows.yml`, Win7 — `.github/workflows/windows7.yml`
(`windows-2022`, Qt 5.15.2, MSVC v142). Локальная сборка нужна только для
отладки, кастомной Qt или если CI недоступен.

## 1. Что понадобится

### Общее

- Windows 10/11 x64 для сборки (не Windows 7).
- Git for Windows.
- NSIS 3.x (`makensis.exe`).
- 7-Zip — для проверки содержимого installer'а.
- Чистая Windows 10/11 VM для smoke modern-клиента.
- Чистая Windows 7 SP1 x64 VM для smoke legacy-клиента.

### Для Windows 10/11 (modern, Qt 6)

- Visual Studio 2022 с workload **Desktop development with C++**
  (MSVC v143 x64, Windows 10/11 SDK).
- Qt **6.8.3** MSVC2022 x64 из Qt Online Installer, модуль
  **Qt WebSockets**.
- Больше ничего: `qmake`, `nmake`, `windeployqt` входят в поставку.

### Для Windows 7 (legacy, Qt 5)

- Visual Studio 2019 Build Tools **или** Visual Studio 2022 с компонентом
  **MSVC v142 — VS 2019 C++ x64/x86 build tools (v14.29)**.
  Нужен именно toolset v142 (`cl.exe` 19.2x).
- Qt **5.15.x** MSVC2019 x64:
  - **Qt 5.15.2** — последний официальный open-source binary, самый простой
    путь;
  - **Qt 5.15.19-lts-lgpl** — если есть коммерческая лицензия или
    организация сама собрала Qt из исходников. Скрипт принимает любой
    `5.15.x`, для 5.15.19 выводит отдельное сообщение.
- OpenSSL **1.1.1w x64** (`libssl-1_1-x64.dll`, `libcrypto-1_1-x64.dll`),
  если Qt-пакет не содержит совместимых DLL. OpenSSL 3.x для Qt 5.15 не
  подходит.
- Qt Online Installer: `qt-opensource-windows-x86-5.15.2.exe` (архив Qt).

> Важно: Qt 5.15.2 и 5.15.19 — разные по поддержке срезы. Для тестового
> релиза допустим 5.15.2; для production лучше 5.15.19 при наличии
> лицензии. Лицензионные условия LGPL/commercial проверяет организация.

## 2. Подготовка терминала

Откройте **x64 Native Tools Command Prompt for VS 2019** (или
`vcvars64.bat` с toolset v142). Проверьте:

```bat
cl
nmake /?
where qmake
where makensis
```

`cl` должен показать `19.2x`. Если установлен только VS2022, инициализируйте
v142:

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=14.29
```

## 3. Клонирование и сборка Windows 10/11

```bat
git clone https://github.com/Soch0k/lanchat.git
cd lanchat
powershell -NoProfile -ExecutionPolicy Bypass ^
  -File scripts\windows\build-windows10.ps1 ^
  -QtDir C:\Qt\6.8.3\msvc2022_64
```

Результат:

```
dist\windows10\client\LanChat-Setup-Windows10-11-x64.exe
dist\windows10\client\SHA256SUMS.txt
dist\windows10\client\build-info.txt
```

Установщик per-user, без UAC, ставит приложение в
`%LOCALAPPDATA%\LanChat\App`.

## 4. Сборка Windows 7 (локально, опционально)

В CI этот шаг выполняется автоматически. Для локальной сборки:

```bat
powershell -NoProfile -ExecutionPolicy Bypass ^
  -File scripts\windows\build-windows7.ps1 ^
  -QtDir C:\Qt\5.15.2\msvc2019_64 ^
  -OpenSslDir C:\OpenSSL\1.1.1w\x64
```

Если OpenSSL DLL лежат в `C:\Qt\5.15.2\msvc2019_64\bin`, параметр
`-OpenSslDir` можно не указывать. Скрипт проверит:

- Qt 5.15.x, MSVC 2019 v142, x64 PE;
- модули Qt5 Core/Gui/Widgets/Network/WebSockets/Sql/Concurrent;
- OpenSSL x64, app-local CRT/UCRT;
- NSIS и payload.

Результат:

```
dist\windows7\client\LanChat-Setup-Windows7-x64.exe
dist\windows7\client\SHA256SUMS.txt
dist\windows7\client\build-info.txt
```

> `Qt5Concurrent.dll` копируется принудительно: `windeployqt` иногда её
> пропускает, хотя модуль слинкован.

## 5. Smoke-тест перед релизом

### Windows 10/11

1. Чистая Win10 22H2 или Win11 VM без Qt/Visual Studio.
2. Установить `LanChat-Setup-Windows10-11-x64.exe`.
3. Проверить вход, чат, файл, задание, трей, автозапуск, удаление.
4. Проверить 125% и 150% масштабирование — именно там ломался старый
   `QFormLayout` на экране входа.

### Windows 7 SP1 x64

1. VM с SP1 и обновлениями: KB4474419, KB4490628, KB2999226, KB3140245.
2. Установить `LanChat-Setup-Windows7-x64.exe`.
3. Проверить вход, чат, файлы, «Избранное», задания, трей, RDP.
4. Убедиться, что установщик отказывается работать на Windows 10/11, а
   modern-установщик — на Windows 7.

Без этих проверок релиз остаётся тестовым и не подписанным.

## 6. Именование файлов релиза

В следующем релизе используются только явные имена:

| Файл | Платформа |
|---|---|
| `LanChat-Setup-Windows10-11-x64.exe` | Windows 10/11 x64 |
| `LanChat-Setup-Windows7-x64.exe` | Windows 7 SP1 x64 |
| `LanChat-Server-Windows-x64.exe` | Windows 10/11 x64 server |
| `LanChat-Android-10plus-debug.apk` | Android 10+ (debug) |
| `SHA256SUMS.txt` | Все файлы релиза |

Не используйте безликие `LanChat-Setup.exe`, `app-debug.apk` и
`lanchat-server.exe` в публичном релизе: по ним невозможно понять
платформу.

## 7. Сборка комплекта релиза

На Windows из корня репозитория:

```bat
powershell -NoProfile -ExecutionPolicy Bypass ^
  -File scripts\windows\collect-release.ps1 ^
  -Version 0.4.0
```

Скрипт скопирует файлы в `dist\release` под именами из таблицы и создаст
`SHA256SUMS.txt`. Если Windows 7 ещё не собрана, для промежуточного релиза
можно добавить `-AllowMissingWindows7`, но в заметках нужно явно написать,
что Win7-сборки нет.

## 8. Публикация

Через GitHub CLI:

```bat
gh release create v0.4.0 --repo Soch0k/lanchat ^
  --title "LanChat v0.4.0" ^
  --notes-file RELEASE_NOTES_v0.4.0.md ^
  dist\release\*
```

Либо вручную: GitHub → Releases → Draft a new release → прикрепить файлы из
`dist\release`. В описании релиза обязательно указать:

- какие файлы для Windows 10/11;
- какие для Windows 7;
- какой APK для Android;
- что файлы не подписаны и являются тестовыми.

### 8.1 Если релиз уже опубликован, а Win7 собрали позже

Например, v0.4.0 уже опубликован с Win10/Android/server, а Win7 installer
появился после сборки. Добавить только его:

```bat
gh release upload v0.4.0 ^
  dist\windows7\client\LanChat-Setup-Windows7-x64.exe ^
  --repo Soch0k/lanchat
```

Затем обновить `SHA256SUMS.txt` в релизе:

```bat
certutil -hashfile dist\windows7\client\LanChat-Setup-Windows7-x64.exe SHA256
```

Скачайте `SHA256SUMS.txt` из релиза, добавьте строку

```text
<sha256>  LanChat-Setup-Windows7-x64.exe
```

и загрузите файл обратно через GitHub UI или:

```bat
gh release upload v0.4.0 SHA256SUMS.txt --repo Soch0k/lanchat --clobber
```

В release notes замените фразу «Windows 7 installer добавляется после
сборки» на фактическое имя файла и SHA-256.

## 9. Что ещё нужно для production

- Code signing сертификат SHA-256 + RFC3161 timestamp.
- Smoke на реальных Win10/11 и Win7 SP1, а не только в VM.
- Android release signing и проверка на OEM-устройствах.
- Backup/restore drill и проверка обновлений.

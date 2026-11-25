# Упаковка LanChat для Windows 7

Установщик: **`LanChat-Setup-Windows7-x64.exe`**. Только Windows 7 SP1.
Отдельный артефакт от `LanChat-Setup-Windows10-11-x64.exe`; не смешивать файлы,
зависимости и ветки поддержки.

## 1. Формат поставки

- NSIS 3.x, Unicode (`Unicode true`), offline installer.
- **Per-user**: `RequestExecutionLevel user`, `SetShellVarContext current`,
  `InstallDir "$LOCALAPPDATA\LanChatWin7"`. Никаких HKLM, служб и обязательного
  UAC.
- Основной артефакт — x64. x86 собирается **только** при подтверждённом
  наличии таких машин; это отдельная сборка/упаковка, а не «универсальный»
  exe. Имя x86-артефакта должно явно содержать `x86`
  (например, `LanChat-Setup-Windows7-x86.exe`), чтобы его не поставили на x64 по
  ошибке.
- Portable zip может публиковаться для диагностики, но штатный путь —
  установщик с uninstaller'ом и подписью.

## 2. Preflight установщика

До копирования файлов:

1. Проверить Windows 7 SP1 x64 (или x86 для x86-сборки). На Windows 8+ —
   остановить установку и показать: «Используйте LanChat-Setup-Windows10-11-x64.exe».
2. Проверить разрядность: x64-пакет не ставится в 32-битную ОС и наоборот.
3. Проверить/предупредить об обновлениях:
   - KB2999226 — UCRT (если не поставлен app-local UCRT);
   - KB4490628 — servicing stack;
   - KB4474419 — SHA-2 code signing;
   - KB3140245 — TLS 1.2.
   Если проверка KB ненадёжна, показать чек-лист и ссылку на инструкцию,
   но не обещать «всё само заработает».
4. Проверить свободное место и закрыть запущенный `LanChatWin7.exe`
   (например, через `nsProcess` plugin) либо попросить пользователя выйти
   из приложения. Не убивать процесс молча.
5. Не требовать администратора. Если системный VC++ redist всё же нужен,
   это отдельный шаг с elevation; для per-user поставки предпочтителен
   app-local CRT.

## 3. Состав payload

После `windeployqt` и очистки:

```
LanChatWin7.exe
Qt5Core.dll
Qt5Gui.dll
Qt5Widgets.dll
Qt5Network.dll
Qt5WebSockets.dll                     # realtime WS
Qt5Concurrent.dll                     # SHA-256 больших вложений
Qt5Sql.dll                            # только если реально попал в импорт
platforms\qwindows.dll
styles\qwindowsvistastyle.dll          # если есть в сборке Qt
imageformats\*                         # только реально нужные форматы
libssl-*.dll                           # строго из сборки, совместимой с Qt
libcrypto-*.dll
vcruntime140.dll                       # app-local MSVC runtime
vcruntime140_1.dll                     # x64 VC++ 2019 runtime
msvcp140.dll
concrt140.dll                          # если требуется зависимостями
ucrtbase.dll                           # app-local UCRT (альтернатива KB2999226)
api-ms-win-crt-*.dll                   # полный набор UCRT из Windows SDK
```

Сборка Qt 5.15.x должна включать модули Qt WebSockets и Qt Concurrent
(`-skip` их не отключать). Если Qt собирается из исходников, проверить наличие
`Qt5WebSockets.dll`/`Qt5Concurrent.dll` до упаковки.

Обязательные Qt-модули: Widgets, Network, WebSockets, Concurrent. `Sql`
объявлен в `.pro` на будущий локальный кэш, но в текущем UI SQL-запросов нет:
`windeployqt` может не включить `Qt5Sql.dll` — это нормально, не добавлять
вручную «для полноты». Если DLL попала в зависимости, она должна быть из той
же сборки Qt.

Не удалять `platforms\qwindows.dll`: без него Qt-приложение не стартует.
Не тащить отладочные DLL, `.pdb`, `Qt5WebEngine*`, QML и лишние плагины —
legacy-клиент должен оставаться маленьким и предсказуемым. Для RDP отдельный
клиент не нужен: используется системный `mstsc.exe`; RDP-библиотеки и пароли
в поставку не входят.

В поставку включить тексты лицензий LGPLv3 (Qt) и Apache 2.0 (OpenSSL), а
также выполнить обязательства LGPL: динамическая линковка, возможность замены
Qt-библиотек, offer исходников Qt. Статически линковать Qt нельзя.

## 4. OpenSSL

- OpenSSL DLL должны **точно соответствовать** сборке Qt 5.15.x: тот же
  major/ABI, та же архитектура, тот же набор патчей. Смешивание OpenSSL 1.1.1
  и 3.x недопустимо.
- Класть `libssl`/`libcrypto` рядом с exe (app-local), не полагаться на
  системные DLL и не добавлять их в `PATH`.
- OpenSSL 1.1.1 EOL; финальный вариант (пропатченный 1.1.1 или совместимый
  3.x) фиксируется в спайке вместе с лицензией Apache 2.0 и поддержкой.
  Непатченный EOL-OpenSSL в релиз не включать.
- Проверить, что Qt действительно использует OpenSSL-сборку с TLS 1.2+:
  `QSslSocket::supportsSsl()`/`sslLibraryVersionString()` в диагностическом
  логе или отдельном smoke-тесте.

## 5. App-local CRT или KB2999226

Два допустимых варианта; для per-user установки предпочтителен app-local:

1. **App-local UCRT + MSVC runtime.** Скопировать из Windows SDK
   (`Redist\ucrt\DLLs\x64`) `ucrtbase.dll` и полный набор
   `api-ms-win-crt-*.dll`; из VS 2019 redist — `vcruntime140.dll`,
   `vcruntime140_1.dll`, `msvcp140.dll` (и `concrt140.dll`, если нужен).
   Проверить условия лицензии Microsoft на app-local deployment.
2. **Системный prerequisite KB2999226** + VC++ 2015–2019 redist. Это может
   потребовать elevation и ломает полностью per-user установку, поэтому
   использовать только как вынужденный вариант.

Нельзя одновременно рассчитывать на оба варианта «наполовину»: если UCRT
app-local, он должен быть полным; если prerequisite — проверять его наличие
и давать понятную ошибку.

## 6. NSIS: установка и удаление

Минимальный набор:

- `InstallDir "$LOCALAPPDATA\LanChatWin7"`;
- `RequestExecutionLevel user`;
- `SetShellVarContext current`;
- ярлык в меню «Пуск»; ярлык на рабочем столе — опция, по умолчанию выкл.;
- автозапуск — опция, по умолчанию выкл. Значение в
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`:
  `"$INSTDIR\LanChatWin7.exe" --minimized`;
- uninstaller `Uninstall.exe` и запись в
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\LanChatWin7`:
  `DisplayName`, `DisplayVersion`, `Publisher`, `DisplayIcon`,
  `InstallLocation`, `UninstallString`, `NoModify=1`, `NoRepair=1`;
- при удалении: закрыть приложение (с подтверждением), удалить ярлыки,
  запись автозапуска и uninstall-ключ; папку с настройками
  `HKCU\Software\LanChat\LanChat Win7` удалять только по явному согласию
  (пользователь может захотеть сохранить адрес сервера/логин);
- обновление поверх: сохранять `QSettings`, не создавать второй экземпляр,
  проверять версию; rollback — предыдущий подписанный installer.

Установщик не должен запускать приложение от администратора. Запуск после
установки — от текущего пользователя, без elevation.

## 7. Подпись SHA-256

Подписывать оба исполняемых артефакта: `LanChatWin7.exe` и
`LanChat-Setup-Windows7-x64.exe` (желательно также сгенерированный uninstaller).
Использовать сертификат Code Signing с EKU и SHA-256.

```bat
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
    /f cert.pfx /p <password> LanChatWin7.exe
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
    /f cert.pfx /p <password> LanChat-Setup-Windows7-x64.exe
```

- `/tr` — RFC3161 timestamp-сервер компании; пример условный.
- SHA-1 fallback **не делать**. На Win7 без KB4474419+KB4490628 подпись
  SHA-256 может не проверяться — это требование к ОС, а не повод ослаблять
  подпись.
- Проверка: `signtool verify /pa /all /v LanChat-Setup-Windows7-x64.exe`; дополнительно
  `Get-AuthenticodeSignature` в PowerShell на Win7 VM.
- Хранить сертификат/пароль в защищённом CI-хранилище, не в репозитории.

Публиковать SHA-256 установщика отдельным файлом/в release notes:

```bat
certutil -hashfile LanChat-Setup-Windows7-x64.exe SHA256
```

На Linux для проверки артефакта: `sha256sum LanChat-Setup-Windows7-x64.exe`.
Пользователь должен сверять хэш/подпись до запуска.

## 8. Версионирование и feature-freeze

- Версия установщика и приложения совпадают (`0.4.0` в текущем legacy-клиенте).
- Legacy-клиент заморожен по функциям: релизы только для совместимости с
  протоколом и критических security-исправлений.
- Не публиковать legacy-сборку как «новый основной клиент» и не добавлять
  modern-фичи в установщик Win7.
- Автообновления нет: новая версия ставится вручную подписанным installer'ом
  с проверкой SHA-256; на сервере можно публиковать ссылку и checksum.

## 9. Готовый NSIS-скрипт

Скрипт: `packaging/windows/lanchat-win7.nsi`. Он **не компилировался** в этом
окружении (нет `makensis`); проверены структура, секции и переменные.

Сборка payload (Windows, Qt 5.15.x + MSVC2019 x64):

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

`dist-win7\` должен содержать `Qt5Core.dll`, `Qt5Gui.dll`, `Qt5Widgets.dll`,
`Qt5Network.dll`, `Qt5WebSockets.dll`, `Qt5Concurrent.dll`,
`platforms\qwindows.dll`, совместимые `libssl`/`libcrypto`, app-local
`vcruntime140.dll`/`msvcp140.dll` и (предпочтительно) полный app-local UCRT:
`ucrtbase.dll` + `api-ms-win-crt-*.dll`. `Qt5Sql.dll` добавлять только если
она реально попала в зависимости. Удалить `.pdb`, debug-DLL,
`Qt5WebEngine*`, QML и лишние плагины.

Компиляция установщика:

```bat
cd <repo>\legacy-win7
"C:\Program Files (x86)\NSIS\makensis.exe" ^
  /DVERSION=0.4.0 ^
  /DVERSION_QUAD=0.4.0.0 ^
  /DARCH=x64 ^
  /DPAYLOAD_DIR=dist-win7 ^
  packaging\windows\lanchat-win7.nsi

rem x86 — только при наличии реальных 32-битных машин:
"C:\Program Files (x86)\NSIS\makensis.exe" ^
  /DVERSION=0.4.0 /DVERSION_QUAD=0.4.0.0 ^
  /DARCH=x86 ^
  /DOUTFILE=LanChat-Setup-Windows7-x86.exe ^
  /DPAYLOAD_DIR=dist-win7-x86 ^
  packaging\windows\lanchat-win7.nsi
```

Результат: `LanChat-Setup-Windows7-x64.exe` (x64) или
`LanChat-Setup-Windows7-x86.exe`. Установка — `%LOCALAPPDATA%\LanChatWin7`, без
UAC; настройки — `HKCU\Software\LanChat\LanChat Win7`, автозапуск —
`HKCU\...\Run\LanChatWin7`, uninstall-запись — `...\Uninstall\LanChatWin7`.
Каталог `%LOCALAPPDATA%\LanChat` modern-клиента не затрагивается.

Preflight установщика:

- отказ на Windows 8+ («используйте LanChat-Setup-Windows10-11-x64.exe»);
- требует build 7601 (Win7 SP1) и точную разрядность артефакта;
- проверяет наличие пакетов KB2999226 (UCRT), KB4474419 (SHA-2),
  KB4490628 (servicing stack), KB3140245 (TLS 1.2) по ключам
  `Component Based Servicing\Packages`; если пакет не найден, показывает
  список и спрашивает разрешение продолжить (slipstream-образы могут не
  иметь package-ключей, а app-local UCRT/OpenSSL снижают зависимость);
- после копирования проверяет app-local UCRT/VC++ и `libssl`/`libcrypto`,
  предупреждает, но не блокирует установку;
- не убивает запущенный процесс без согласия; автоматическая проверка
  процесса — только при `/DHAVE_NSPROCESS` и установленном plugin `nsProcess`;
- uninstaller сохраняет QSettings по умолчанию, удаляет их только по «Да»;
  Run-ключ и uninstall-запись удаляются всегда.

Подпись (после сборки, не в скрипте):

```bat
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
  /f cert.pfx /p <password> LanChatWin7.exe
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
  /f cert.pfx /p <password> LanChat-Setup-Windows7-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows7-x64.exe
certutil -hashfile LanChat-Setup-Windows7-x64.exe SHA256
```

Feature-freeze: этот установщик — только для совместимости с протоколом и
критических security-фиксов. Не добавлять modern-функции и не публиковать
legacy-сборку как основной клиент. Обновление — вручную новым подписанным
installer'ом с проверкой SHA-256/подписи; автообновления нет.

## 10. Проверка перед публикацией


1. Установка на чистую Win7 SP1 x64 под обычным пользователем, без UAC.
2. Те же проверки на Win7 с app-local CRT и на Win7 с KB2999226.
3. Запуск с путём, содержащим пробелы и кириллицу.
4. Вход, список чатов, закрепление, unread/last, закрытие в трей, второй
   запуск, `--minimized`, автозапуск после перезагрузки, «Не беспокоить»,
   выход.
5. Текст: отправка, приём с второго клиента, прочтение, `client_msg_id` без
   дублей; вложения: загрузка с прогрессом, отмена, скачивание и SHA-256.
6. «Избранное»: предупреждение, сохранение/удаление, отсутствие защиты от
   автоочистки. Задания: создание из сообщения/сотрудника, auto-assignee,
   цвета, срок, просрочка, «Мои»/«Выданные», статусы.
7. WebSocket: входящее сообщение, reconnect после разрыва сети, refresh
   сессии, `4403` → экран входа. TLS: неверный CA/pin отклоняется.
8. RDP: пункт только у `admin`, `rdp_enabled=false` → отказ, включённый →
   `mstsc`, аудит. Пароли Windows нигде не сохраняются.
9. Удаление: приложение закрыто, ярлыки/автозапуск/uninstall-ключ удалены;
   настройки сохраняются согласно выбору пользователя.
10. Проверка подписи и SHA-256 на чистой VM; SmartScreen/AV — ожидаемое
    предупреждение без репутации, но подпись должна быть валидной.
11. Проверить, что в поставке нет `Qt5WebEngine*`, QML и лишних плагинов;
    `Qt5WebSockets.dll`/`Qt5Concurrent.dll` присутствуют, `Qt5Sql.dll` — только
    при реальной зависимости.
12. x86 — только если есть реальные машины и отдельная сборка прошла тот же
    чек-лист.

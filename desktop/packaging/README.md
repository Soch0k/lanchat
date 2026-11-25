# Packaging — modern desktop (Win10/11 + Linux)

Область действия: **только** modern-клиент из `desktop/` (Qt 6.8+, C++17).

- Windows **10/11 x64** → `LanChat-Setup-Windows10-11-x64.exe` (NSIS, per-user).
- Linux **x86_64** → `LanChat-<version>-x86_64.AppImage`.
- **Windows 7 сюда не входит.** Для Win7 — отдельный legacy-клиент
  (`legacy-win7/`), Qt 5.15 и `LanChat-Setup-Windows7-x64.exe`.

Готовые заготовки: `windows/lanchat.nsi`, `linux/build-appimage.sh`,
`linux/lanchat.desktop`, `linux/lanchat.svg`. Иконки `.ico` для Windows пока
нет: NSIS-скрипт не ссылается на несуществующий файл. Добавьте `lanchat.ico`
и `MUI_ICON`/`Icon`, когда появится фирменная иконка.

> **Не проверено в этом окружении:** NSIS-компиляция (нет `makensis`),
> реальная сборка MSVC2022/Qt 6.8 и AppImage (нет Qt/linuxdeploy/AppImage
> toolchain). Проверены только структура и `bash -n`. См. раздел 5.

## 1. Windows 10/11 x64

### 1.1 Сборочная машина

- Windows 10/11 x64;
- Visual Studio 2022, MSVC v143 x64;
- Qt 6.8 LTS или новее, MSVC 2022 64-bit, модули Widgets/Network/
  WebSockets/Sql/Concurrent;
- `qmake.exe`, `nmake`/`jom`, `windeployqt.exe`;
- NSIS 3.x (`makensis.exe`);
- сертификат Code Signing SHA-256 + timestamp для релиза.

### 1.2 Сборка

Из `desktop/` в «x64 Native Tools Command Prompt for VS 2022»:

```bat
C:\Qt\6.8.0\msvc2022_64\bin\qmake.exe lanchat.pro
nmake /NOLOGO release
```

Точный путь к `lanchat.exe` зависит от mkspec (`build\release\` или
`build\`); проверьте `DESTDIR`/`CONFIG`. Не смешивайте Debug/Release DLL.

### 1.3 windeployqt

```bat
rmdir /S /Q dist
mkdir dist
copy build\release\lanchat.exe dist\
C:\Qt\6.8.0\msvc2022_64\bin\windeployqt.exe ^
  --release --no-translations --no-system-d3d-compiler ^
  --no-opengl-sw --compiler-runtime dist\lanchat.exe
```

`--compiler-runtime` кладёт `vcruntime140.dll`/`msvcp140.dll` рядом с exe:
это предпочтительный вариант для per-user установки без администратора.
Если runtime не включён, Windows 10/11 может иметь его в системе, но это не
гарантировано; установщик покажет предупреждение. Проверьте `dist\`:

- `platforms\qwindows.dll` — обязателен;
- QT TLS backend: Schannel (`qschannelbackend.dll`) или OpenSSL
  (`qopensslbackend.dll`) + совместимые `libssl`/`libcrypto`; без него HTTPS
  не работает;
- нужные `imageformats`; лишние плагины/QML/WebEngine не тащить;
- `vcruntime140.dll`, `msvcp140.dll` (app-local);
- при использовании libqrencode — `qrencode` DLL рядом с exe (см. `lanchat.pro`:
  QR опционален, без него клиент показывает payload текстом).

Проверить на «чистой» Win10/11 без установленного Qt и без Visual Studio.

### 1.4 NSIS

```bat
cd /d <repo>\desktop
"C:\Program Files (x86)\NSIS\makensis.exe" ^
  /DVERSION=0.4.0 ^
  /DVERSION_QUAD=0.4.0.0 ^
  /DPAYLOAD_DIR=dist ^
  packaging\windows\lanchat.nsi
```

Результат по умолчанию: `desktop\LanChat-Setup-Windows10-11-x64.exe`
(переопределяется `/DOUTFILE=...`). `PAYLOAD_DIR` можно задать абсолютным
путём; в скрипте нет путей вида `C:\Users\...`.

Что делает установщик (`windows/lanchat.nsi`):

- проверяет Windows 10+ и x64, иначе отправляет на Win7-installer;
- `RequestExecutionLevel user`, `SetShellVarContext current`, установка в
  `%LOCALAPPDATA%\LanChat\App` — без UAC и HKLM;
- копирует `dist\*`, создаёт `Uninstall.exe`, ярлык в меню «Пуск»;
- ярлык на рабочем столе — опция, по умолчанию выключена (если ярлык уже был,
  сохраняется);
- автозапуск — опция, по умолчанию выключена; пишет
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LanChatModern` =
  `"<install>\lanchat.exe" --minimized`, совпадая с ключом приложения;
- при обновлении не трогает `%LOCALAPPDATA%\LanChat\LanChatModern` (кэш,
  refresh-токен) и `HKCU\Software\LanChat\LanChatModern` (QSettings);
- uninstaller удаляет приложение, ярлыки, Run-ключ и uninstall-запись;
  настройки/кэш удаляются только по явному «Да» в диалоге (в silent-режиме
  сохраняются);
- VC++ runtime: после копирования проверяет app-local или системный
  `vcruntime140.dll`/`msvcp140.dll` и предупреждает, если нет.

Особенность автозапуска: установщик пишет тот же Run-ключ, что и приложение,
но не пишет QSettings `ui/autostart`. Поэтому после установки галочка в трее
может отображаться выключенной до первого переключения; автозапуск при этом
работает. Рекомендуется включать/выключать автозапуск в самом приложении,
а опцию установщика использовать только для первичной настройки.

Опциональная проверка запущенного процесса требует plugin `nsProcess`:
скомпилируйте с `/DHAVE_NSPROCESS` и положите `nsProcess.dll` в каталог
plugins NSIS. Без этого установщик не убивает процесс молча — закройте
LanChat вручную перед обновлением/удалением.

### 1.5 Подпись и публикация

```bat
signtool sign /fd SHA256 /td SHA256 /tr http://timestamp.example.local ^
  /f cert.pfx /p <password> LanChat-Setup-Windows10-11-x64.exe
signtool verify /pa /all /v LanChat-Setup-Windows10-11-x64.exe
certutil -hashfile LanChat-Setup-Windows10-11-x64.exe SHA256
```

- Подписывать и установщик, и `lanchat.exe` (и по возможности uninstaller).
- SHA-256 + RFC3161 timestamp; без подписи SmartScreen будет предупреждать.
- Сертификат/пароль — только в CI secret store, не в репозитории и не в
  этом README.
- Рядом с установщиком публиковать SHA-256 и release notes.
- Проверять на чистой VM: вход, неверный пароль, трей, выход, автозапуск,
  single instance, обновление поверх, удаление с сохранением и без.

## 2. Linux x86_64 — AppImage

### 2.1 Требования

- Debian 11/12 (glibc 2.31+) или контейнер с тем же glibc; сборка на более
  новом хосте может дать несовместимый AppImage;
- Qt 6.8 LTS + Widgets/Network/WebSockets/Sql/Concurrent, `qmake6`, `make`, g++;
- `libqrencode-dev` (LGPL-2.1; динамическая линковка);
- `linuxdeploy`, `linuxdeploy-plugin-qt`, `appimagetool` в `PATH`;
- `rsvg-convert` или ImageMagick (скрипт делает PNG 256×256 из
  `linux/lanchat.svg`; можно передать готовый PNG через доработку скрипта);
- системный CA bundle (`ca-certificates`) — скрипт встраивает его для
  OpenSSL; CA самого LanChat-сервера всё равно импортируется/пинится
  приложением.

Установка зависимостей (пример для Debian/Ubuntu, имена пакетов проверяйте
под свою версию):

```bash
sudo apt install build-essential qt6-base-dev qt6-base-dev-tools \
  qt6-websockets-dev qt6-svg-dev libqrencode-dev libgl1-mesa-dev \
  libxkbcommon-dev libssl-dev pkg-config ca-certificates \
  librsvg2-bin
# linuxdeploy, linuxdeploy-plugin-qt, appimagetool — отдельно, в PATH
```

### 2.2 Сборка

```bash
cd desktop
./packaging/linux/build-appimage.sh --version 0.3.0
# результат: desktop/dist/LanChat-0.3.0-x86_64.AppImage
#            desktop/dist/LanChat-0.3.0-x86_64.AppImage.sha256
```

Полезные варианты:

```bash
# другой Qt / уже собранный бинарник
./packaging/linux/build-appimage.sh --qt-prefix /opt/Qt/6.8.0/gcc_64
./packaging/linux/build-appimage.sh --binary build/lanchat --skip-build
# без QR (не для релиза)
./packaging/linux/build-appimage.sh --allow-no-qrencode
# явный CA bundle
CA_BUNDLE=/etc/ssl/certs/ca-certificates.crt ./packaging/linux/build-appimage.sh
```

Скрипт:

1. читает `VERSION` из `lanchat.pro` (или `--version`);
2. проверяет Qt ≥ 6.8 через `qmake6 -query QT_VERSION`;
3. собирает `desktop/build/lanchat` (`qmake6` + `make -j`);
4. требует `libqrencode` (если не указано `--allow-no-qrencode`);
5. запускает `linuxdeploy --plugin qt`, добавляет libqrencode и CA bundle;
6. подкладывает `AppRun`, который выставляет `SSL_CERT_FILE` на встроенный
   bundle и запускает `usr/bin/lanchat`;
7. пакует `appimagetool` (fallback: `linuxdeploy --output appimage`);
8. пишет SHA-256 рядом с AppImage.

Состав AppDir:

```
LanChat.AppDir/
├── AppRun                 # shell wrapper: SSL_CERT_FILE + exec
├── lanchat.desktop
├── lanchat.png            # сгенерирован из lanchat.svg
└── usr/
    ├── bin/lanchat
    ├── lib/               # Qt 6, libqrencode, зависимости
    ├── plugins/           # platforms/libqxcb.so, tls, imageformats
    └── share/lanchat/ca-certificates.crt
```

Требования:

- Qt поставляется динамически (LGPLv3), не статически; сохранить возможность
  замены Qt-библиотек и уведомления/offer исходников Qt;
- не включать системные glibc/GL-библиотеки, ломающие совместимость;
- `platforms/libqxcb.so` обязателен, Wayland-плагин — желателен;
- GNOME без AppIndicator: трей может не появиться, нужен fallback; это
  ограничение среды, а не упаковки;
- автозапуск: приложение пишет `~/.config/autostart/lanchat.desktop` с путём
  `$APPIMAGE`; проверьте `--minimized`;
- проверить AppImage на Debian 11/12, Ubuntu 20.04/22.04, KDE/XFCE/GNOME.

### 2.3 Проверка и публикация

```bash
cd desktop/dist
sha256sum -c LanChat-0.3.0-x86_64.AppImage.sha256
chmod +x LanChat-0.3.0-x86_64.AppImage
./LanChat-0.3.0-x86_64.AppImage
# вход, чат, файл, задания, трей, автозапуск, закрытие/выход
```

Подпись Linux-релиза — отдельная политика (GPG/minisign). SHA-256 без подписи
не защищает от подмены. Публиковать AppImage, `.sha256`, release notes, SBOM
зависимостей; не публиковать `ca.key`, токены, `.pfx`.

## 3. Общие требования к релизу

- Артефакты: `LanChat-Setup-Windows10-11-x64.exe`, AppImage, SHA-256,
  release notes, SBOM; portable zip — опционально.
- Один номер версии в `lanchat.pro` (`VERSION`) и артефактах.
- Подпись Windows: SHA-256 + timestamp; Linux: checksum + подпись релиза,
  если есть.
- Проверка на чистой машине: вход, неверный пароль, трей, «Выход»,
  автозапуск, single instance, обновление поверх, удаление.
- Матрица: Win10 22H2, Win11 24H2/25H2 (125/150% DPI, dark mode),
  Debian 11/12, Ubuntu 20.04/22.04.
- Win7 в этот релиз не входит; для него — `legacy-win7/packaging/`.

## 4. Безопасность и секреты

- Никогда не коммитить сертификаты, `.pfx`, пароли, private keys, bootstrap
  token, `ca.key`, `server.key`.
- Не вшивать приватный ключ подписи в installer/AppImage.
- Подпись и checksum проверять до запуска; канал обновления должен быть
  защищён не меньше, чем сам клиент.
- Qt/OpenSSL/libqrencode лицензии: динамическая линковка, тексты лицензий,
  offer исходников Qt; проверить LGPL-обязательства для закрытого продукта.
- `windeployqt`/linuxdeploy могут подтянуть лишние библиотеки: проверяйте
  состав и лицензии, не тащите debug/WebEngine/QML.

## 5. Что не проверено в этом окружении

- `makensis` отсутствует; NSIS-скрипты не компилировались. Проверены только
  структура/переменные/секции.
- Нет MSVC2022/Qt 6.8, поэтому Windows-сборка, `windeployqt`, VC runtime,
  подпись и SmartScreen не проверялись.
- Нет `linuxdeploy`/`appimagetool`/Qt 6 dev, поэтому AppImage не собран;
  скрипт проверен через `bash -n`.
- Не проверены реальные Win10/Win11, Debian/Ubuntu, GNOME/KDE/XFCE, DPI,
  Wayland, трей и AppIndicator.
- Не проверено обновление поверх и удаление с сохранением QSettings/кэша.
- Иконка приложения в рантайме рисуется кодом; `lanchat.svg` — заготовка для
  ярлыков/AppImage, фирменный `.ico` для Windows ещё нужен.

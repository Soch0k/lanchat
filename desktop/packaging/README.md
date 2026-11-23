# Packaging — modern desktop (Win10/11 + Linux)

Область действия: **только** modern-клиент из `desktop/` (Qt 6.8+, C++17).

- Windows **10/11 x64** → установщик `LanChat-Setup-Win10+.exe`.
- Linux **x86_64** → AppImage (основной формат), позже `.deb`/`.rpm`.
- **Windows 7 сюда не входит.** Для Win7 — отдельный legacy-клиент
  (`legacy-win7/`), Qt 5.15 и отдельный установщик `LanChat-Setup-Win7.exe`.

Сейчас в `desktop/` есть только исходники и qmake-проект; готовых NSIS-скриптов,
AppImage-рецептов и иконок ещё нет. Этот документ фиксирует требования и
порядок работ, а не готовый CI.

## 1. Windows 10/11 x64

### 1.1 Требования к сборочной машине

- Windows 10/11 x64;
- Visual Studio 2022 с toolchain MSVC v143 (x64);
- Qt 6.8 LTS (или новее) MSVC 2022 64-bit, модули Widgets/Network;
- `qmake.exe`, `nmake`/`jom`, `windeployqt.exe`;
- NSIS 3.x для установщика;
- сертификат подписи кода (SHA-256 + timestamp) для релиза.

### 1.2 Сборка

Из `desktop/` в «x64 Native Tools Command Prompt for VS 2022»:

```bat
C:\Qt\6.8.0\msvc2022_64\bin\qmake.exe lanchat.pro
nmake /NOLOGO release
```

Готовый `lanchat.exe` будет в `build\release\` (точный путь зависит от mkspec;
проверьте `DESTDIR`/`CONFIG`). Артефакты промежуточной сборки — в `build\`.

### 1.3 windeployqt

Собрать переносимый каталог:

```bat
mkdir dist
copy build\release\lanchat.exe dist\
C:\Qt\6.8.0\msvc2022_64\bin\windeployqt.exe ^
  --release --no-translations --no-system-d3d-compiler ^
  --no-opengl-sw dist\lanchat.exe
```

Нужны как минимум `platforms\qwindows.dll`, TLS-бэкенд Qt (Schannel/OpenSSL),
необходимые imageformats и Qt-библиотеки. `--no-translations` допустим, потому
что UI русский захардкожен; если подключать `.qm`, добавьте `--translations ru`.
Проверить клиент на «чистой» Win10/11 без установленного Qt.

### 1.4 Установщик NSIS

Требования к `LanChat-Setup-Win10+.exe`:

- per-user установка в `%LOCALAPPDATA%\LanChat` без обязательных прав
  администратора;
- ярлык в меню «Пуск» и опционально на рабочем столе;
- удаление предыдущей версии при обновлении, сохранение `QSettings` и кэша;
- uninstaller и запись в «Программы и компоненты»;
- опция «Запускать при входе» (по умолчанию выключена) соответствует
  автозапуску клиента; при включении используется аргумент `--minimized`;
- проверка/установка VC++ runtime не требуется, если используется MSVC 2022
  runtime, поставляемый с ОС; иначе — отдельный шаг и явное предупреждение;
- подпись SHA-256 с timestamp; без подписи SmartScreen будет предупреждать;
- checksums (SHA-256) и release notes рядом с установщиком.

NSIS-скрипт и иконка установщика — TODO. Иконка приложения сейчас рисуется в
коде (`TrayController`); для ярлыков/установщика нужен отдельный `.ico`,
который следует добавить в `packaging/windows/`.

### 1.5 Ограничения

- Win7 не устанавливается и не поддерживается этим установщиком.
- Windows ARM64 в текущую матрицу не входит.
- Автообновление не реализовано; обновление — запуск нового установщика с
  проверкой SHA-256/подписи.

## 2. Linux x86_64 — AppImage

### 2.1 Требования

- Сборка на Debian 11/12 (glibc 2.31+) или в контейнере с тем же glibc;
- Qt 6.8 LTS + Widgets/Network, `qmake6`, `make`, g++;
- `linuxdeploy` и `linuxdeploy-plugin-qt`;
- `.desktop`-файл и PNG/SVG-иконка для интеграции (TODO: сейчас иконка
  рисуется только в рантайме).

Пример сборки бинарника:

```bash
cd desktop
qmake6 lanchat.pro
make -j2
# результат: build/lanchat
```

### 2.2 Состав AppDir

```
LanChat.AppDir/
├── AppRun
├── lanchat.desktop
├── lanchat.png
└── usr/
    ├── bin/lanchat
    ├── lib/            # Qt и зависимости, собранные linuxdeploy
    └── plugins/        # platforms/libqxcb.so, imageformats, TLS и т.д.
```

Требования:

- иконка `lanchat.png` (256×256 или вектор) и `.desktop` с `Name=LanChat`,
  `Exec=lanchat`, `Categories=Network;InstantMessaging;`, `Icon=lanchat`;
- `AppRun` подставляет пути к библиотекам и запускает `usr/bin/lanchat`;
- Qt-библиотеки поставляются динамически (LGPLv3): не статически, с
  возможностью замены; включить уведомление о лицензии Qt;
- не включать системные glibc/GL-библиотеки, которые ломают совместимость;
- плагин `platforms/libqxcb.so` обязателен, Wayland-плагин — желателен;
- проверить `--minimized` и автозапуск: клиент записывает
  `~/.config/autostart/lanchat.desktop` с путём `$APPIMAGE`.

Пример (после появления `packaging/linux/`):

```bash
mkdir -p AppDir/usr/bin AppDir/usr/share/applications AppDir/usr/share/icons/hicolor/256x256/apps
cp build/lanchat AppDir/usr/bin/
cp packaging/linux/lanchat.desktop AppDir/usr/share/applications/
cp packaging/linux/lanchat.png AppDir/usr/share/icons/hicolor/256x256/apps/
linuxdeploy --appdir AppDir --plugin qt --output appimage
```

Итог: `LanChat-<version>-x86_64.AppImage` + SHA-256. Проверить на Debian 11/12,
Ubuntu 20.04/22.04, KDE/XFCE и GNOME (с расширением AppIndicator либо с
документированным fallback без трея).

### 2.3 Ограничения

- `.deb`/`.rpm` — позже, по потребности.
- Автообновление AppImage не реализовано; замена файла вручную/скриптом с
  проверкой checksum.
- Трей на GNOME зависит от расширения; это ограничение среды, не упаковки.

## 3. Общие требования к релизу

- Артефакты: `LanChat-Setup-Win10+.exe`, AppImage, portable zip (опционально),
  SHA-256, release notes, SBOM зависимостей.
- Подпись: SHA-256 + timestamp для Windows; для Linux — checksum, подпись
  релиза по возможности.
- Один и тот же номер версии в `lanchat.pro` (`VERSION`) и артефактах.
- Проверка на чистой машине: вход, ошибка неверного пароля, закрытие в трей,
  «Выход», автозапуск, single instance.
- Тестовая матрица: Win10 22H2, Win11 24H2/25H2 (125/150% DPI, dark mode),
  Debian 11/12, Ubuntu 20.04/22.04.
- Win7 в этот релиз не входит и тестируется отдельно для legacy-клиента.

## 4. TODO (в порядке работ)

1. Добавить иконки `packaging/windows/lanchat.ico`, `packaging/linux/lanchat.png`.
2. Написать `packaging/windows/lanchat.nsi` (per-user, ярлыки, uninstall,
   автозапуск, подпись).
3. Добавить `packaging/linux/lanchat.desktop` и скрипт сборки AppImage.
4. Настроить CI: Windows runner с Qt/MSVC, Linux container с Qt/linuxdeploy.
5. Добавить проверку SHA-256/подписи при обновлении.

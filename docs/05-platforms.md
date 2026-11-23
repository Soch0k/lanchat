# 05. Платформы, сборка и эксплуатация

## 1. Матрица

| Платформа | Версия | Клиент | Приоритет |
|---|---|---|---|
| Windows | 7 SP1 x64; x86 — только при наличии машин | Qt 5.15.19 Widgets | Обязательно, legacy |
| Windows | 10/11 x64 | Тот же Qt 5.15 (позже Qt 6) | Обязательно |
| Linux desktop | glibc 2.31+ (Debian 11/Ubuntu 20.04+) | Qt 5.15.19 AppImage | Обязательно |
| Linux server | x86_64, systemd | Go-бинарник | Обязательно |
| Android | 10+ (API 29+), target 36 | Kotlin/Compose | Обязательно, вторая волна |

Ориентир по ресурсам: desktop 60–150 МБ RSS, старт < 2 с на SSD; Android 100–200 МБ; сервер 50–200 МБ + файловый кэш. Это нужно перемерить на целевом железе, а не верить таблице.

## 2. Windows 7 SP1

### 2.1 Почему это отдельный проект

Windows 7 — EOL с 14.01.2020, ESU закончились в январе 2023. Это не поддерживаемая безопасная ОС. Мы поддерживаем её только потому, что она есть в парке. Это фиксируется как риск и требует плана миграции.

Ключевые ограничения:

- **Qt 6 не работает** (Windows 10 1809+). Нужен Qt 5.15.
- **Electron 23+, Tauri/WebView2 110+, Flutter desktop, .NET 8, Rust 1.78+** не подходят.
- **TLS 1.2** в WinHTTP/Schannel может быть выключен по умолчанию — нужны KB3140245 и правки реестра. Мы используем OpenSSL внутри Qt, но обновления всё равно нужны.
- **SHA-2 подпись** кода/установщика требует KB4474419 + SSU KB4490628. Без этого установщик может не проверяться.
- **Universal CRT** для MSVC2019-сборки требует KB2999226 (или app-local CRT). Без него клиент может не стартовать на «голой» SP1.
- **OpenSSL 1.1.1 EOL** (с 2023). Нужен поддерживаемый вариант, совместимый с Qt 5.15, или вендоренные патчи; это отдельный риск, а не «просто DLL». Конкретная версия выбирается в спайке; непропатченный 1.1.1 не считается финальным решением. Проверить лицензию/поддержку Qt 5.15.19 до фиксации.
- **Нет WinRT toast**; `QSystemTrayIcon::showMessage` использует balloon tips. На Win10/11 он может попадать в Action Center, но rich toast — отдельная нативная работа.
- **Нет mDNS API**; нужен свой резолвер (QMdnsEngine/минимальный DNS-SD) либо ручной ввод адреса. Ручной путь обязателен.
- **Старые GPU/драйверы**; Qt Widgets не требует OpenGL, поэтому выбран Widgets, а не QML.
- **HDD и 2 ГБ RAM** — реальный сценарий; тестировать на таком железе.
- **Антивирус** может замедлять старт и блокировать установщик; тестировать с корпоративным AV.

### 2.2 Сборка

- Qt **5.15.19-lts-lgpl** из исходников; официальные открытые бинарники фактически заканчиваются на 5.15.2. Собирать в CI и кэшировать артефакт.
- MSVC 2019 (v142), x64 (x86 — если есть машины); `_WIN32_WINNT=0x0601`.
- CMake, `windeployqt`, совместимый OpenSSL, app-local CRT (предпочтительно) или VC++ redist как prerequisite с elevation.
- Динамическая линковка Qt (LGPL), не статическая.
- Установщик NSIS **per-user** в `%LOCALAPPDATA%`; если нужен системный VC++ redist — отдельный шаг с правами админа, иначе установка не будет полностью per-user. Ярлык, автозапуск по желанию, uninstaller.
- Проверить, что Qt 5.15.19-lts-lgpl действительно доступен под LGPL; если это коммерческий LTS-срез — лицензионный план меняется.
- Подпись SHA-256 + timestamp; на Win7 — предупредить про KB4474419. Без подписи SmartScreen будет ругаться.

### 2.3 Поведение

- Закрытие крестиком → скрыть в трей (настройка по умолчанию).
- Первый запуск: подсказка «приложение осталось в трее», иконка в области уведомлений.
- Трей: клик — показать/скрыть; ПКМ — «Открыть», «Не беспокоить», «Автозапуск», «Выход».
- Win7 часто прячет новые иконки в overflow — показать подсказку, как закрепить.
- Автозапуск: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, аргумент `--minimized`; отключение — удалить запись.
- Single instance: `QLocalServer`/named mutex; второй запуск активирует окно.
- Уведомления: `showMessage` + бейдж непрочитанного на иконке (рисуем сами через QPainter); мигание/подсветка; звук отключаемый.
- Задача в трее: отдельный бейдж/иконка; клик открывает «Задания».
- Выход — только явный пункт меню; при выходе закрывать WS и сохранять outbox.
- Высокий DPI: per-monitor awareness; тест 125/150%; Win7 — системный DPI.
- Открытие файлов — `QDesktopServices::openUrl`; не рендерить HTML/SVG inline.

### 2.4 Тестирование

- Win7 SP1 x64 VM с обязательными KB2999226 (UCRT), KB4474419 (SHA-2), KB3140245 (TLS 1.2); x86 — только если есть машины.
- Win7 без обновлений — проверить понятную ошибку/требование KB, не молчаливое падение.
- HDD, 2 ГБ RAM, корпоративный антивирус, RDP-сессия.
- Проверка трея, balloon, автозапуска, single instance, обновления.
- GitHub-hosted runner Win7 не даёт; нужна self-hosted VM или ручной чек-лист.

## 3. Windows 10/11

- Тот же Qt 5.15-клиент; отдельная сборка не обязательна, но можно сделать Qt 6-сборку после вывода Win7.
- Уведомления: `showMessage` + badge; при необходимости — нативный toast через WinRT с AppUserModelID (отдельная задача, не блокирует v1).
- Taskbar: overlay icon с числом непрочитанных; progress bar при загрузке.
- Автозапуск, трей, single instance — как на Win7.
- Focus Assist может подавлять уведомления; показываем badge и in-app.
- Windows Defender/SmartScreen: подпись, репутация; не обещать «без предупреждений» без EV-сертификата.
- Тест: Win10 22H2, Win11 24H2/25H2, разные DPI, dark mode.

## 4. Linux desktop

- Сборка в Debian 11 (glibc 2.31) для совместимости; AppImage через linuxdeploy; Qt 5.15.19 внутри.
- Дополнительно `.deb`/`.rpm` — по потребности; AppImage — основной.
- Трей: KDE/XFCE работают; GNOME требует расширения AppIndicator — предупредить в документации и дать fallback (in-app иконка/уведомления).
- Уведомления: `org.freedesktop.Notifications` через DBus.
- Автозапуск: `~/.config/autostart/*.desktop`.
- Single instance: `QLocalServer`; Wayland/X11 — тестировать.
- Открытие файлов: xdg-open; пути с Unicode/пробелами.
- На сервере и клиенте может быть одна машина; сервер — systemd-сервис, клиент — отдельный процесс.

## 5. Сервер Linux

- Go-бинарник, без внешних зависимостей; SQLite pure Go; файлы на ФС.
- systemd unit, отдельный пользователь `lanchat`, sandbox.
- `/etc/lanchat/config.toml`, `/var/lib/lanchat/`.
- Порт 8443/tcp, mDNS 5353/udp; firewall только LAN.
- systemd `Restart=on-failure`, `StateDirectory`, `ReadWritePaths`, `NoNewPrivileges`, `ProtectSystem=strict`.
- NTP/chrony; если в LAN нет интернета — сервер может быть локальным источником времени для клиентов; UPS; статический IP/DHCP reservation.
- Backup: storage-lock → `sqlite3 .backup` + manifest (`snapshot_seq`, список blobs) → копирование на отдельный диск/NAS → проверка. В backup — БД, blobs, настройки, TLS CA/ключи, `server_epoch`; restore drill обязателен. RPO 24 ч, RTO 1–2 ч (ориентир).
- Мониторинг: `/api/v1/health`, журнал, диск, inode, последняя очистка.
- Обновление: backup → замена бинарника → миграции → health → rollback.
- Docker не обязателен; если использовать — volume для данных, host network для mDNS или явный порт.

## 6. Android 10+

### 6.1 Стек

- Kotlin, Jetpack Compose, minSdk 29, targetSdk 36.
- Room (кэш), OkHttp (HTTP/WS), WorkManager (фолбэк), DataStore, Navigation, ZXing/ML Kit для QR (без Google Play Services — ZXing).
- Подпись APK v2/v3; распространение — сайт/сервер обновлений, MDM; Google Play не нужен.

### 6.2 Фон и уведомления

- **Foreground service**: на API 34+ — `specialUse` + `FOREGROUND_SERVICE_SPECIAL_USE`; на API 29–33 — `dataSync`/совместимый тип (ограничение 6 ч/24 ч касается Android 15+/API 35, где уже используется `specialUse`). Постоянное уведомление «Мессенджер подключён». Нужен `WAKE_LOCK` для удержания соединения; аккуратно с battery. Точную комбинацию manifest/типа проверить на API 29/33/34/35.
- Почему не `dataSync`: на Android 15+ при target 35+ `dataSync` ограничен 6 часами в сутки; `specialUse` подходит для постоянного соединения, но требует обоснования и не проходит Play-review (нам Play не нужен).
- `POST_NOTIFICATIONS` с Android 13; если пользователь отказал — badge/in-app fallback, не «тихий» сбой. `RECEIVE_BOOT_COMPLETED` для автозапуска; на новых Android запуск FGS из boot-приёмника ограничен — проверить и иметь fallback. `INTERNET`, `ACCESS_NETWORK_STATE`, `FOREGROUND_SERVICE`, `WAKE_LOCK`.
- `specialUse` требует обоснования и не проходит Play-review; для sideload/MDM это допустимо, но проверить политику компании.
- `REQUEST_IGNORE_BATTERY_OPTIMIZATIONS` — только после объяснения, не как обязательное условие.
- Doze/OEM: Xiaomi/Huawei/Samsung убивают процессы; FGS + WorkManager-фолбэк + инструкция по автозапуску. Не обещать 100% real-time при убитом приложении.
- Каналы: «Сообщения», «Задания», «Сервис»; срочные задания — high importance, звук/вибрация; DND ОС может подавить.
- Android 17 (API 37) вводит runtime-permission на локальную сеть; target 36 сейчас получает неявный grant (проверить на практике), но в roadmap заложить экран объяснения и permission. Если permission обязателен — без него mDNS/локальный сокет не заработает.

### 6.3 Сеть и TLS

- QR-пейринг: `lanchat://host:port?fp=...`; CA/fingerprint сохраняется, custom TrustManager/pinning.
- Пользовательские CA Android 7+ не доверяются по умолчанию; нельзя полагаться на системный store.
- mDNS через `NsdManager`; если не работает — ручной ввод/QR.
- AP isolation: телефон не увидит сервер, если Wi-Fi изолирует клиентов; это настройка сети, а не приложения.
- WebSocket + heartbeat; reconnect с backoff; WorkManager раз в 15 минут как fallback (не real-time).

### 6.4 Файлы

- Выбор файла — SAF (`ACTION_OPEN_DOCUMENT`), без `MANAGE_EXTERNAL_STORAGE`.
- Скачивание — `MediaStore.Downloads`/SAF; share intent.
- Докачка, прогресс, отмена; большие файлы — потоково, не в память.
- Сохранение в «Избранное»; предупреждение о защите и квоте.
- Обновление APK — `FileProvider` + `REQUEST_INSTALL_PACKAGES`; предупреждение «неизвестный источник».

### 6.5 Тестирование

- Реальные устройства Android 10, 13, 15/16; эмулятор API 29 и 36.
- Разные OEM: Xiaomi, Samsung, Huawei (если есть), Pixel.
- Wi-Fi с AP isolation и без; переключение Wi-Fi/мобильной сети (мобильная сеть не должна использоваться для сервера, но приложение не должно падать).
- Doze, убийство процесса, перезагрузка, низкая батарея; `POST_NOTIFICATIONS` разрешён/запрещён; запуск FGS после boot на API 29/33/34+.
- QR, self-signed TLS, истёкший сертификат, смена IP.
- Загрузка файла 1 ГБ, обрыв, докачка.

## 7. Уведомления, трей, автозапуск

| Платформа | Трей | Уведомления | Автозапуск | Single instance |
|---|---|---|---|---|
| Win7 | QSystemTrayIcon, overflow | Balloon (`showMessage`) | HKCU Run | QLocalServer/mutex |
| Win10/11 | QSystemTrayIcon + badge | Balloon/toast, Action Center | HKCU Run | QLocalServer/mutex |
| Linux | AppIndicator/StatusNotifier, зависит от DE | DBus | XDG autostart | QLocalServer |
| Android | Нет | Notification channels + FGS | BOOT_COMPLETED | Одна Activity/task |

Правило: уведомление всегда дублируется badge/непрочитанным в приложении. Пользователь не должен зависеть от одного канала.

## 8. Сборка и CI

### 8.1 Desktop

- Windows: MSVC 2019 v142, Qt 5.15.19 из кэша, x64 always; x86 — только если есть машины, `windeployqt`, NSIS, подпись.
- Linux: Debian 11 container, Qt 5.15.19, AppImage; тест на Debian 11/12, Ubuntu 20.04/22.04.
- GitHub Actions `windows-2022` с v142; Win7 — self-hosted VM/ручной smoke.
- Артефакты: installer.exe, portable zip, AppImage, checksums, SBOM.

### 8.2 Server

- `go test ./...`, `-race`, интеграционные тесты с temp dir, `golangci-lint` (если принят).
- Кросс-компиляция linux/amd64 (при необходимости arm64), статический бинарник.
- Артефакт: tarball + install.sh + systemd unit + checksums.

### 8.3 Android

- Gradle, JDK 21, unit + instrumented tests на API 29/36.
- Подпись keystore в secrets; `versionCode` из CI; mapping.
- Артефакт: APK (universal/arm64), checksums, release notes.

### 8.4 Протокол

- OpenAPI/AsyncAPI lint, генерация моделей/фикстур, contract tests.
- Любое изменение контракта — версия/совместимость; старые клиенты не должны ломаться без предупреждения.

## 9. Установка и обновления

### 9.1 Windows

- NSIS per-user; ярлык в меню/на рабочем столе (опция); автозапуск (опция).
- Обновление: скачать installer с сервера, проверить SHA-256/подпись, запустить, сохранить настройки/кэш.
- Rollback — предыдущий installer.
- Не обновлять без согласия пользователя/админа; показывать версию и changelog.

### 9.2 Linux

- AppImage: заменить файл, проверить checksum; autostart .desktop.
- Deb/rpm — позже.

### 9.3 Android

- APK с сервера; `FileProvider`; проверка подписи/хэша; `versionCode`; неизвестные источники.
- MDM — опционально; без Play.

### 9.4 Сервер

- `lanchat-server --version`, health, backup, замена бинарника, миграции, restart, smoke.
- Обновления сервера публикуются в локальном каталоге; клиенты получают `min_protocol_version` и ссылку.

## 10. Лицензии

- **Qt 5.15** — LGPLv3/GPLv3. При закрытом продукте: динамическая линковка, уведомления, предоставление исходников Qt/offer, возможность замены Qt-библиотек. Не статически линковать. Избегать GPL-only модулей.
- **OpenSSL** — Apache 2.0; уведомление.
- **Go** — BSD; сторонние библиотеки — проверить.
- **Kotlin/AndroidX** — Apache 2.0.
- **Telegram Desktop, BeeBEEP, Nextcloud** — GPL/AGPL; код не копировать в закрытый продукт. Идеи/UX — можно, код — только с юридической проверкой.
- **Rocket.Chat** — MIT (кроме `ee/`), но интеграция Meteor дорога; код можно переиспользовать с attribution.
- Свой код — решить: proprietary или MIT/Apache. Для внутреннего продукта это не критично, но зависимости и Qt-обязательства — критичны.

## 11. Тестовая матрица

| Что | Минимум |
|---|---|
| Win7 SP1 x64 | Чистая VM с KB, HDD, 2 ГБ RAM, AV |
| Win7 SP1 x86 | Если есть такие машины; иначе не обещать |
| Win10 22H2 | x64, 125% DPI |
| Win11 | 24H2/25H2, 150% DPI, dark mode |
| Linux | Debian 11/12, Ubuntu 20.04/22.04, KDE/XFCE/GNOME |
| Android | 10, 13, 15/16; Pixel + Xiaomi/Samsung |
| Server | Debian/Ubuntu, systemd, power-loss, disk full |
| Network | mDNS on/off, AP isolation, VLAN, смена IP, Wi-Fi drop |
| Load | 200 users, 100 WS, 10k messages, 10GB files |

## 12. Ограничения и миграция

- Win7 не получает security-обновления; поддержка — риск, а не преимущество. Нужен план вывода.
- Qt 5.15 EOL; сборка из LTS-исходников и минимум модулей; бюджет на патчи/миграцию.
- Android без FCM не гарантирует real-time при убитом приложении; FGS — обязательное постоянное уведомление.
- Linux-трей зависит от DE; GNOME требует расширения.
- Нет звонков/видео/E2EE/веб-клиента в v1.
- Если Win7 можно вывести за 6–12 месяцев — пересмотреть стек **до** старта: Qt 6.8 LTS + Kotlin + Go дадут современный TLS, DPI и поддержку.

## 13. Критерии приёмки платформ

1. Win7 SP1 x64 с KB2999226/KB4474419+KB4490628/KB3140245 запускает клиент, входит, шлёт сообщение/файл, закрывается в трей, получает уведомление; «голая» SP1 выдаёт понятное требование KB.
2. Win10/11 и Linux — те же сценарии; трей/уведомления работают или есть fallback.
3. Android 10 и 15 подключаются по QR, получают сообщение/задание, отправляют файл; после перезагрузки FGS восстанавливается, если это разрешено ОС, иначе — при следующем открытии с понятным статусом (без ложного «онлайн»).
4. Установщики/обновления проверяют подпись/хэш; rollback работает.
5. Сервер стартует после power-loss, БД не повреждена, cleanup догоняется.
6. Нет секретов/токенов в логах и crash-репортах.

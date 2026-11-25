# 05. Платформы, сборка и эксплуатация

## 1. Матрица

| Платформа | Версия | Клиент | Приоритет |
|---|---|---|---|
| Windows | 7 SP1 x64; x86 — только при наличии машин | Qt 5.15.x Widgets, отдельный legacy-клиент | Обязательно, legacy |
| Windows | 10/11 x64 | Qt 6.8 LTS Widgets, modern | Обязательно |
| Linux desktop | glibc 2.31+ (Debian 11/Ubuntu 20.04+) | Qt 6.8 LTS AppImage, modern | Обязательно |
| Linux server | x86_64, systemd | Go-бинарник | Обязательно |
| Android | 10+ (API 29+), target 36 | Kotlin/Compose | Обязательно, вторая волна |

Ориентир по ресурсам: desktop 60–150 МБ RSS, старт < 2 с на SSD; Android 100–200 МБ; сервер 50–200 МБ + файловый кэш. Это нужно перемерить на целевом железе, а не верить таблице.

## 2. Windows 7 SP1 (legacy, отдельный клиент)

### 2.1 Почему это отдельный проект

Windows 7 — EOL с 14.01.2020, ESU закончились в январе 2023. Это не поддерживаемая безопасная ОС. Мы поддерживаем её только потому, что она есть в парке. Modern-клиент на Win7 **не устанавливается**; есть отдельный legacy-клиент и отдельный установщик. Это снижает давление Win7 на modern-стек, но добавляет второй клиент.

Ключевые ограничения:

- **Qt 6 не работает** (Windows 10 1809+). Нужен Qt 5.15.
- **Electron 23+, Tauri/WebView2 110+, Flutter desktop, .NET 8, Rust 1.78+** не подходят.
- **TLS 1.2** в WinHTTP/Schannel может быть выключен по умолчанию — нужны KB3140245 и правки реестра. Мы используем OpenSSL внутри Qt, но обновления всё равно нужны.
- **SHA-2 подпись** кода/установщика требует KB4474419 + SSU KB4490628. Без этого установщик может не проверяться.
- **Universal CRT** для MSVC2019-сборки требует KB2999226 (или app-local CRT). Без него клиент может не стартовать на «голой» SP1.
- **OpenSSL 1.1.1 EOL** (с 2023). Нужен поддерживаемый вариант, совместимый с Qt 5.15, или вендоренные патчи; это отдельный риск, а не «просто DLL». Конкретная версия выбирается в спайке; непропатченный 1.1.1 не считается финальным решением. Проверить лицензию/поддержку Qt 5.15.x до фиксации.
- **Нет WinRT toast**; `QSystemTrayIcon::showMessage` использует balloon tips. На Win10/11 он может попадать в Action Center, но rich toast — отдельная нативная работа.
- **Нет mDNS API**; нужен свой резолвер (QMdnsEngine/минимальный DNS-SD) либо ручной ввод адреса. Ручной путь обязателен.
- **Старые GPU/драйверы**; Qt Widgets не требует OpenGL, поэтому выбран Widgets, а не QML.
- **HDD и 2 ГБ RAM** — реальный сценарий; тестировать на таком железе.
- **Антивирус** может замедлять старт и блокировать установщик; тестировать с корпоративным AV.

### 2.2 Сборка legacy

- Qt **5.15.19-lts-lgpl** из исходников; официальные открытые бинарники фактически заканчиваются на 5.15.2. Собирать в CI и кэшировать артефакт.
- MSVC 2019 (v142), x64 (x86 — если есть машины); `_WIN32_WINNT=0x0601`.
- CMake, `windeployqt`, совместимый OpenSSL, app-local CRT (предпочтительно) или VC++ redist как prerequisite с elevation.
- Динамическая линковка Qt (LGPL), не статическая.
- Установщик NSIS **per-user** в `%LOCALAPPDATA%`; если нужен системный VC++ redist — отдельный шаг с правами админа, иначе установка не будет полностью per-user. Ярлык, автозапуск по желанию, uninstaller.
- Проверить, что Qt 5.15.x-lts-lgpl действительно доступен под LGPL; если это коммерческий LTS-срез — лицензионный план меняется.
- Подпись SHA-256 + timestamp; на Win7 — предупредить про KB4474419. Без подписи SmartScreen будет ругаться.

### 2.3 Поведение legacy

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

### 2.4 Тестирование legacy

- Win7 SP1 x64 VM с обязательными KB2999226 (UCRT), KB4474419 (SHA-2), KB3140245 (TLS 1.2); x86 — только если есть машины.
- Win7 без обновлений — проверить понятную ошибку/требование KB, не молчаливое падение.
- HDD, 2 ГБ RAM, корпоративный антивирус, RDP-сессия.
- Проверка трея, balloon, автозапуска, single instance, обновления.
- GitHub-hosted runner Win7 не даёт; нужна self-hosted VM или ручной чек-лист.

## 3. Windows 10/11 (modern)

- **Qt 6.8 LTS Widgets**, C++17/20, MSVC2022. Win7-ограничения не применяются.
- Установщик `LanChat-Setup-Windows10-11-x64.exe`; legacy Win7 — отдельный.
- Уведомления: `QSystemTrayIcon` + badge; при необходимости — нативный toast через WinRT с AppUserModelID.
- Taskbar: overlay icon с числом непрочитанных; progress bar при загрузке.
- Автозапуск, трей, single instance; modern-фичи (закрепление, RDP-запуск, новые превью) в legacy не обязательны.
- RDP-меню: `mstsc /v:<host>:<port>`; пароль не хранится.
- Focus Assist может подавлять уведомления; показываем badge и in-app.

### 3.1 RDP-поддержка

- Только `admin`; в карточке пользователя/устройства пункт «Подключиться RDP».
- `rdp_enabled` — opt-in пользователя; по умолчанию false.
- Windows admin: `mstsc /v:<host>:<port>`; Linux admin: `xfreerdp /v:<host>:<port>` или `remmina`, если установлено.
- Android admin: внешнее RDP-приложение через Intent (опционально), либо функция недоступна.
- Приложение не хранит RDP-пароли, не включает RDP на чужой машине, не проксирует трафик.
- Действие аудируется; RDP-порт должен быть доступен только в LAN.
- Windows Defender/SmartScreen: подпись, репутация; не обещать «без предупреждений» без EV-сертификата.
- Тест: Win10 22H2, Win11 24H2/25H2, разные DPI, dark mode.

## 4. Linux desktop

- Modern-клиент: Qt 6.8 LTS, сборка в Debian 11/12 (glibc 2.31+), AppImage через linuxdeploy.
- Legacy Win7-клиент на Linux не собирается/не нужен.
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
- Подпись APK v2/v3; распространение — GitHub Releases или ссылка на облачный диск; Google Play/MDM не обязательны. SHA-256 и подпись проверяются вручную/в приложении.
- Первичный вход — QR, который сотрудник получает в desktop после ввода пароля; админ не участвует. QR можно сканировать без Wi-Fi; подключение к Wi-Fi — позже.
- Биометрия не используется.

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

- QR-пейринг: сотрудник входит в desktop по паролю → «Подключить Android» → QR с `host:port`, SHA-256 fingerprint сертификата (leaf), одноразовым токеном (TTL 10 мин) и user_id. Пароль в QR не попадает; CA можно скачать по `ca_url`.
- Android сканирует QR без Wi-Fi (камера/локальное сохранение), затем подключается к нужному Wi-Fi/LAN и обменивает токен на сессию; Wi-Fi можно настроить позже.
- Токен одноразовый, отзывается после успеха; устройство видно в сессиях и может быть отозвано. Админ не создаёт Android-сессию.
- CA/fingerprint сохраняется, custom TrustManager/pinning; пользовательские CA Android 7+ не доверяются по умолчанию.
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

- Modern Windows: MSVC2022, Qt 6.8 LTS, x64, `windeployqt`, NSIS, подпись; installer `LanChat-Setup-Windows10-11-x64.exe`.
- Legacy Windows: MSVC2019 v142, Qt 5.15.x, x64 (x86 — если есть машины), отдельный установщик `LanChat-Setup-Windows7-x64.exe`.
- Linux: Debian 11/12 container, Qt 6.8 LTS, AppImage; тест на Debian 11/12, Ubuntu 20.04/22.04.
- GitHub Actions: Windows modern + Linux; legacy — self-hosted Win7 VM/ручной smoke.
- Артефакты: два installer.exe, portable zip, AppImage, checksums, SBOM.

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

- APK с GitHub Releases/облака; `FileProvider`; проверка подписи/SHA-256; `versionCode`; неизвестные источники.
- MDM — опционально; без Play. Обновление можно проверить вручную/по ссылке; серверный mirror — опционально.

### 9.4 Сервер

- `lanchat-server --version`, health, backup, замена бинарника, миграции, restart, smoke.
- Обновления сервера публикуются в локальном каталоге; клиенты получают `min_protocol_version` и ссылку.

### 9.5 Сервер по умолчанию, версия и обновление клиентов

- Modern desktop: default `https://192.168.10.6:8443`; текущий CA зашит в ресурс и копируется в профиль при первом запуске. Экран входа — только логин/пароль; сервер/CA/fingerprint — в скрытых настройках по шестерне.
- Android: основной вход по QR; fallback-логин по умолчанию `https://192.168.10.6:8443`, CA/fingerprint — из QR или вручную.
- Legacy Win7: сервер/CA задаются при первом запуске/в настройках; отдельная сборка.
- Сервер отдаёт `GET /api/v1/client/update?platform=...&version=...` и файлы из `LANCHAT_UPDATE_DIR`. Клиенты показывают баннер/диалог и скачивают обновление; автоматическая установка без подтверждения не обещается.
- Если сервер переезжает, новая версия клиента содержит новый default server/CA; старые версии получают update-предупреждение.
- Временный пароль нового пользователя по умолчанию `11111111`; все клиенты обязаны показать принудительную смену пароля до доступа к чатам.

## 10. Лицензии

- **Qt 6.8 / Qt 5.15** — LGPLv3/GPLv3. При закрытом продукте: динамическая линковка, уведомления, предоставление исходников Qt/offer, возможность замены Qt-библиотек. Не статически линковать. Избегать GPL-only модулей.
- **OpenSSL** — Apache 2.0; уведомление.
- **Go** — BSD; сторонние библиотеки — проверить.
- **Kotlin/AndroidX** — Apache 2.0.
- **Telegram Desktop, BeeBEEP, Nextcloud** — GPL/AGPL; код не копировать в закрытый продукт. Идеи/UX — можно, код — только с юридической проверкой.
- **Rocket.Chat** — MIT (кроме `ee/`), но интеграция Meteor дорога; код можно переиспользовать с attribution.
- Свой код — решить: proprietary или MIT/Apache. Для внутреннего продукта это не критично, но зависимости и Qt-обязательства — критичны.

## 11. Тестовая матрица

| Что | Минимум |
|---|---|
| Win7 SP1 x64 (legacy) | VM с KB, HDD, 2 ГБ RAM, AV; modern installer не ставится |
| Win7 SP1 x86 | Если есть такие машины; иначе не обещать |
| Win10 22H2 | x64, 125% DPI |
| Win11 | 24H2/25H2, 150% DPI, dark mode |
| Linux | Debian 11/12, Ubuntu 20.04/22.04, KDE/XFCE/GNOME |
| Android | 10, 13, 15/16; Pixel + Xiaomi/Samsung |
| Server | Debian/Ubuntu, systemd, power-loss, disk full |
| Network | mDNS on/off, AP isolation, VLAN, смена IP, Wi-Fi drop |
| Load | 200 users, 100 WS, 10k messages, 10GB files |

## 12. Ограничения и миграция

- Win7 не получает security-обновления; поддержка — риск, а не преимущество. Нужен план вывода legacy.
- Qt 5.15 EOL; сборка из LTS-исходников и минимум модулей; бюджет на патчи/миграцию.
- Android без FCM не гарантирует real-time при убитом приложении; FGS — обязательное постоянное уведомление.
- Linux-трей зависит от DE; GNOME требует расширения.
- Нет звонков/видео/E2EE/веб-клиента в v1.
- Modern больше не ограничен Win7; legacy поддерживает только базовый функционал и протокол.

## 13. Критерии приёмки платформ

1. Win7 SP1 x64 с KB2999226/KB4474419+KB4490628/KB3140245 запускает клиент, входит, шлёт сообщение/файл, закрывается в трей, получает уведомление; «голая» SP1 выдаёт понятное требование KB.
2. Win10/11 и Linux — те же сценарии; трей/уведомления работают или есть fallback.
3. Android 10/15: сотрудник входит в desktop, получает QR, сканирует без Wi-Fi, подключает Wi-Fi позже; получает сообщение/задание, отправляет файл; FGS восстанавливается с учётом ограничений ОС.
4. Android APK ставится с GitHub/облака, SHA-256 проверяется; биометрии нет.
5. Modern Win10/11 и Linux используют Qt 6; Win7 — отдельный legacy installer; оба входят и обмениваются сообщениями.
6. RDP-меню admin запускает системный клиент; без `rdp_enabled` — отказ; действие в аудите.
4. Установщики/обновления проверяют подпись/хэш; rollback работает.
5. Сервер стартует после power-loss, БД не повреждена, cleanup догоняется.
6. Нет секретов/токенов в логах и crash-репортах.

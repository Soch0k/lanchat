# 09. Исследование: готовые решения и стек

Дата обзора: **23.11.2026**. Версии/статусы проверялись субагентами по официальным источникам; перед финальным решением их надо перепроверить — проекты быстро меняются.

## 1. Короткий вывод

**Готового open-source решения, закрывающего 80%+ требований, нет.** Чат, файлы и админка есть у нескольких проектов, но комбинация:

- современный desktop + отдельный Windows 7 SP1 legacy;
- глобальная квота Q + дневная надбавка E + автоочистка;
- задачи с приоритетами/сроками/цветами;
- управление пользователями и хранилищем из клиента;
- полностью изолированная LAN,

не покрывается ни одним из них. Ближайшие варианты — 65–70%, и оставшиеся 30–35% — это не галочки, а отдельная разработка.

## 2. Обзор проектов

| Проект | Лицензия | Архитектура | Win7 | Android 10 | Квота + очистка | Задачи | Вывод |
|---|---|---|---:|---:|---|---|---|
| Mattermost | AGPLv3 (bin MIT) | Go + PostgreSQL, web/Electron/mobile | ❌ | ❌ (11+) | ❌ / retention платный | Boards в maintenance | Лучший чат/UX, но не по требованиям |
| Rocket.Chat | MIT (+EE) | Node/Meteor + MongoDB | ❌ | ✅ 7+ | ❌ / retention с багом | ❌ | MIT-вариант для форка, но тяжёлый |
| Element/Matrix | AGPL/Apache | Федерация, E2EE | ❌ | ✅ 7+ | ❌ / media retention | ❌ | Overkill, E2EE мешает серверу |
| Zulip | Apache 2.0 | Django + PostgreSQL | ❌ | ✅ | ❌ / retention | ❌ | Топики/поиск, но не задачи |
| Nextcloud + Talk + Deck | AGPLv3 | PHP, web/desktop/mobile | ❌ desktop; web | ✅ Talk 8+ | ⚠️ per-user/группа, retention по правилам | Deck без priority/мобильного | «Всё в одном», но не messenger-first |
| XMPP (Prosody/Openfire) | MIT/Apache | Сервер + клиенты | ⚠️ Spark 2023 | ✅ | ✅ global quota + expiry (Prosody) | ❌ | Сильный серверный компонент, клиенты/задачи — сами |
| Jami/Briar/SimpleX/qTox/RetroShare | GPL/AGPL | P2P | ❌/⚠️ | ✅ | ❌ | ❌ | Архитектурно не то: нет центра/квот/админа |
| BeeBEEP | GPLv3 | P2P, Qt | ⚠️ 5.8.6 | ✅ | ❌ | ❌ | UX-референс LAN, не основа |
| Telegram Desktop | GPLv3 | Qt5, чужой сервер | ✅ | ✅ | n/a | n/a | Референс UX/кода, но GPL и нет self-host |
| LocalSend/Syncthing | Apache/MPL | P2P transfer/sync | ⚠️/❌ | ✅ | ❌ | ❌ | Discovery/transfer-идеи |
| Vikunja | AGPLv3 | Go/Vue | n/a | web | n/a | ✅ priority 0–5, due, reminders | Модель задач/API |
| Softros/Output/Bopup | Proprietary | P2P/центральный | ✅ | ✅ | ❌/⚠️ | Output — ✅ | Benchmark функций, не код |

### 2.1 Что важно по каждому

- **Mattermost.** Лучший корпоративный UX, Go-сервер, plugin API, tray/favorites. Но retention — Enterprise, глобальной квоты нет, Boards в maintenance, Win7 официально нет, мобильный клиент уже требует Android 11. Форк/интеграция потянут AGPL и тяжёлую инфраструктуру.
- **Rocket.Chat.** MIT — можно переиспользовать код. Есть retention и админка, Android 7+. Но Meteor/Mongo тяжёлые, retention может не удалять физические файлы (issue #25548), задач нет, Win7-клиента нет.
- **Element/Matrix.** Сильное шифрование и протокол, но федерация/E2EE — overkill; серверный поиск/аудит/удаление сложнее; Win7 нет; задач нет; клиентский репозиторий в зоне риска.
- **Zulip.** Отличные топики/поиск/retention, Apache 2.0, но задач нет, Win7 нет, push завязан на внешний bouncer (плохо для LAN).
- **Nextcloud.** На бумаге есть файлы, квоты, retention, Deck, админка. Но квоты per-user/группа, а не глобальный «котёл»; retention по тегам/возрасту, не по остатку; Deck без priority/мобильного; Win7 только через старый браузер; UX — облако, не мессенджер.
- **Prosody.** `mod_http_file_share` даёт глобальную квоту/daily quota/expiry — редкая готовая механика. Но XMPP-клиенты, задачи и админку всё равно писать; Spark 3.0.0 — старый Win7-клиент.
- **P2P (Jami, Briar, SimpleX, qTox, RetroShare, BeeBEEP).** Нет центрального хранения, квот, админа, задач. Для корпоративного контура с управлением — не подходят. BeeBEEP — хороший UX-референс LAN, но GPL и P2P.
- **Telegram Desktop.** Доказывает, что Qt5-клиент под Win7 в 2026 реален; отличный референс списка чатов, ленты, tray, media viewer. Код GPLv3 — в закрытый продукт нельзя.
- **LocalSend/Syncthing.** Discovery и transfer-протоколы; Syncthing уже требует Win10+. Не дают чата/квот.
- **Vikunja.** Лучшая готовая модель задач: priority, due dates, reminders, assignees, REST API. AGPL — держать отдельным сервисом, не копировать код.
- **Proprietary benchmark: Output Messenger** — ближайший функциональный аналог (сервер, Win7, Android, файлы, задачи); полезен как чек-лист, но закрытый и без документированной глобальной квоты.

## 3. Реальные варианты «взять готовое»

### A. Rocket.Chat + свои квоты/задачи/Win7-клиент

Плюсы: MIT, retention/админка/Android 7+, Linux-сервер.
Минусы: Meteor/Mongo, retention-баг, нет задач, Win7-клиент — фактически второй клиент, 9.0 требует Premium для LDAP/SAML.
Вердикт: только если команда готова жить в Meteor и делать два клиента. Для нашего объёма — дороже своего Go-сервера.

### B. Mattermost + платный retention/квоты/задачи/Win7-клиент

Плюсы: лучший UX, Go/Postgres, plugin API, сильная админка.
Минусы: AGPL, retention платный, квоты нет, Boards в maintenance, Android 11, Win7 нет.
Вердикт: нет.

### C. Nextcloud + Talk + Deck + retention

Плюсы: файлы/квоты/retention/задачи/админка уже есть, Linux, Android 10.
Минусы: per-user квоты, retention по правилам, Deck без priority/мобильного, Win7 только браузер, PHP-тяжеловес, не messenger-first.
Вердикт: нет для «лёгкого мессенджера», можно как временный компромисс.

### D. Prosody + свои клиенты

Плюсы: готовая глобальная квота/expiry, MAM, XMPP-стандарты, MIT.
Минусы: свои клиенты, задачи, админка, кастомизация; XMPP-клиенты устарели.
Вердикт: интересный серверный компонент, но клиентская часть всё равно наша.

## 4. Что переиспользовать

Идеи/подходы (не GPL-код):

- **Prosody `mod_http_file_share`** — глобальная квота, daily quota, expiry; логику повторить.
- **Rocket.Chat** — retention-job, admin panel, message model (MIT — можно брать код с attribution).
- **Mattermost** — plugin/event model, UX админки, tray/уведомления (код только AGPL).
- **Nextcloud** — квоты, files_retention, Deck-модель, WebDAV (AGPL).
- **Vikunja** — task-модель, priority, reminders, REST (AGPL — отдельный сервис/идеи).
- **Telegram Desktop** — UX и Qt5-паттерны (GPL — только идеи).
- **LocalSend** — multicast discovery/transfer (Apache 2.0).
- **Syncthing** — versioning/block sync (MPL 2.0).
- **Softros/Output/Bopup** — чек-лист: broadcast, offline, read receipts, AD, auto-update, задачи.
- **Qt 5.15 + Telegram Desktop** — доказательство, что Win7-клиент возможен.

## 5. Стек: матрица

Оценки 1–5, веса — предложение. **Матрица v1 предполагала один клиент для Win7+modern; в v2 Win7 вынесена в отдельный legacy, поэтому modern использует Qt 6.8 LTS.** Точные цифры не догма; важен порядок.

| Критерий (вес) | Qt 5.15 Widgets | Qt 5.15 Quick | WPF 4.8 | Avalonia 11 | Electron 22 | PWA |
|---|---:|---:|---:|---:|---:|---:|
| Win7 x86/x64 (18) | 5 | 4.5 | 5 | 2.5 | 3 | 2 |
| Linux + Android (12) | 4 | 4.5 | 2 | 4 | 3.5 | 4 |
| RAM/старт/трей (14) | 5 | 3.5 | 4 | 3.5 | 1 | 3 |
| WS/SQLite/TLS/файлы (10) | 5 | 4.5 | 4 | 4 | 4 | 2 |
| Скорость разработки (18) | 3 | 4 | 3.5 | 4 | 5 | 5 |
| Поддержка/EOL (16) | 2.5 | 2.5 | 2.5 | 2.5 | 1 | 1 |
| Сборка/CI (12) | 3.5 | 2.5 | 3 | 4 | 3 | 4 |
| **Итого** | **78.8** | **74.2** | **69.8** | **68.4** | **58.4** | **60.0** |

### 5.1 Почему Qt 6.8 Widgets (modern) + Qt 5.15 (legacy Win7)

- **Modern Qt 6.8 LTS Widgets** — Win10/11 x64 + Linux; современный TLS, DPI, поддержка; не ограничен Win7.
- **Legacy Qt 5.15.19 Widgets** — только Win7, отдельный установщик; базовые функции. Win7 EOL, поэтому legacy feature-freeze и минимальная поддержка.
- Widgets не требуют GPU; предсказуемы в RDP/VM; ниже RAM, чем QML/Electron.
- `QWebSocket`, `QSqlDatabase`, `QSystemTrayIcon`, `QLocalServer` — всё есть.
- Telegram Desktop — референс UI; modern можно стилизовать под Telegram.
- Android — Kotlin/Compose; сервер — Go.

Минусы: два desktop-клиента и две сборки; Qt 5.15 EOL; legacy не получает modern-фичи.

### 5.2 Альтернатива для web-команды

Qt 6.8 **Quick/QML** (modern) + Kotlin/Compose + Go; legacy Win7 Qt 5.15 Widgets. QML ближе к web, быстрее UI, но требует GPU/OpenGL, выше RAM. Electron/Tauri для modern допустимы, но тяжелее; для проекта с приоритетом лёгкости — Qt Widgets.

### 5.3 Сервер: Go vs Rust vs Node vs .NET

| | Go | Rust | Node/TS | .NET |
|---|---|---|---|---|
| Статический бинарник | ✅ | ✅ (musl сложнее) | ⚠️ | ✅ |
| RSS (ориентир) | 20–50 МБ | 15–40 МБ | 80–200 МБ | 60–120 МБ |
| WebSocket | coder/websocket | axum/tungstenite | ws | ASP.NET Core |
| SQLite | modernc/mattn | sqlx/rusqlite | better-sqlite3 | Microsoft.Data.Sqlite |
| Скорость разработки | высокая | средняя | очень высокая | высокая |
| Вердикт | **рекомендуем** | если есть Rust-команда | для web-команды | если уже .NET |

Для 2–3 человек Go — лучший баланс: простой деплой, быстрый старт, TLS/HTTP stdlib, низкая память. Rust даст меньше RSS/safety, но замедлит. Node — только если команда TS-only и готова платить RAM. .NET — если уже есть экспертиза.

### 5.4 Android

Kotlin/Compose, minSdk 29, target 36. Qt for Android не берём: старый NDK/API, сложный FGS, хуже permissions/SAF. Цена — вторая реализация протокола; компенсируем контрактными тестами и общими фикстурами.

## 6. Критические факты, которые определяют проект

1. **Win7 отделена.** Modern Qt 6.8 LTS; legacy Win7 Qt 5.15.19/отдельный installer. Modern не ограничен.
2. **Qt 5.15.19-lts-lgpl** — только legacy; проверить лицензию/доступность; динамическая линковка, LGPL.
3. **Win7 TLS/SHA-2** — UCRT KB2999226, SHA-2 KB4474419+KB4490628, TLS KB3140245; OpenSSL/патчи, RSA/SHA-256, свой CA. OpenSSL 1.1.1 EOL — нужен поддерживаемый вариант.
4. **Android без FCM** — foreground service `specialUse` + fallback API, WorkManager, OEM; QR-пейринг после desktop-входа, APK с GitHub/облака. Оценка — 6–9 недель.
5. **E2EE конфликтует** с серверным хранением/квотой/админкой; v1 без E2EE.
6. **Готового OSS на 80% нет** — строим своё, заимствуем идеи.

## 7. Источники (выборочно)

Проверены 23.11.2026; часть версий может измениться.

- Mattermost releases — https://github.com/mattermost/mattermost/releases
- Mattermost editions/retention — https://docs.mattermost.com/product-overview/editions-and-offerings
- Mattermost Boards maintenance — https://support.mattermost.com/hc/en-us/articles/19614000831252
- Rocket.Chat — https://github.com/RocketChat/Rocket.Chat
- Rocket.Chat retention bug — https://github.com/RocketChat/Rocket.Chat/issues/25548
- Element/Matrix — https://github.com/element-hq/synapse
- Zulip — https://github.com/zulip/zulip
- Nextcloud — https://nextcloud.com/
- Nextcloud files_retention — https://apps.nextcloud.com/apps/files_retention
- Prosody mod_http_file_share — https://prosody.im/doc/modules/mod_http_file_share
- BeeBEEP — https://beebeep.net/
- Telegram Desktop — https://github.com/telegramdesktop/tdesktop
- LocalSend — https://localsend.org/
- Syncthing — https://syncthing.net/
- Vikunja — https://vikunja.io/
- Qt 5.15 supported platforms — https://doc.qt.io/qt-5/supported-platforms.html
- Qt 5.15.19-lts-lgpl — https://github.com/qt/qtbase/tree/v5.15.19-lts-lgpl
- Electron 23 dropping Win7 — https://www.electronjs.org/blog/electron-23-0
- WebView2 Win7 EOL — https://blogs.windows.com/msedgedev/2022/12/09/microsoft-edge-and-webview2-ending-support-for-windows-7-and-windows-8-8-1/
- Flutter supported platforms — https://docs.flutter.dev/reference/supported-platforms
- .NET Framework requirements — https://learn.microsoft.com/en-us/dotnet/framework/get-started/system-requirements
- Avalonia supported platforms — https://docs.avaloniaui.net/docs/supported-platforms
- Rust 1.78 minimum Windows — https://blog.rust-lang.org/2024/05/02/Rust-1.78.0/
- Android FGS types — https://developer.android.com/develop/background-work/services/fgs/service-types
- Android 15 dataSync limit — https://developer.android.com/about/versions/15/behavior-changes-15
- Android local network permission — https://developer.android.com/privacy-and-security/local-network-permission
- Win7 lifecycle — https://learn.microsoft.com/en-us/lifecycle/products/windows-7
- TLS 1.2 Win7 — https://support.microsoft.com/en-us/topic/update-to-enable-tls-1-1-and-tls-1-2-as-default-secure-protocols-in-winhttp-in-windows-c4bd73d2-31d7-761e-0178-11268bb10392
- SHA-2 code signing — https://support.microsoft.com/en-us/servicing/os/windows/2020/09/2019-sha-2-code-signing-support-requirement-for-windows-and-wsus
- OWASP password storage — https://cheatsheetseries.owasp.org/cheatsheets/Password_Storage_Cheat_Sheet.html

## 8. Что проверить перед фиксацией стека

- Актуальность Qt 5.15.19/LGPL и наличие Windows 7 в поддерживаемых платформах.
- Собирается ли Qt 5.15.19 MSVC2019 x86/x64 на вашей Windows-машине/VM.
- Работает ли OpenSSL/TLS на чистой Win7 SP1.
- Актуальность Android target/permissions (меняется ежегодно).
- Лицензии зависимостей (Qt LGPL, OpenSSL, библиотеки QR/SQLite).
- Не появился ли OSS-проект, закрывающий 80% (обзор раз в 6–12 месяцев).

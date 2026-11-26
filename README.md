# LAN Messenger / «Месенджер»

**Релизы:** [v0.5.0](https://github.com/Soch0k/lanchat/releases/tag/v0.5.0) · **CI:** [Windows 10/11](https://github.com/Soch0k/lanchat/actions/workflows/windows.yml) · [Windows 7](https://github.com/Soch0k/lanchat/actions/workflows/windows7.yml) · **Windows build guide:** [docs/14-windows-local-build-and-release.md](docs/14-windows-local-build-and-release.md)

**Статус:** функциональный MVP + второй раунд правок. Работают TLS/CA, чат/WS/sync/pins, файлы + Q+E/очистка, задания, RDP, админка, Android (чат/файлы/задания/QR/refresh/force-change), legacy Win7; ежегодная чистка истории; обновления клиентов. Windows server и оба клиентских установщика (Windows 10/11 и Windows 7) собраны в GitHub Actions.

## Что это

Корпоративный мессенджер, который работает **только в локальной сети** и не требует интернета:

- центральный сервер на Linux (текущий компьютер);
- клиенты: Windows 10/11 и Linux (современный Qt 6), отдельный legacy-клиент Windows 7 (Qt 5.15), Android 10+;
- переписка 1:1 и групповые чаты, закрепление чатов сверху;
- файлы хранятся на сервере, а не на устройствах;
- квота + дополнительная дневная квота (по умолчанию 3 ГБ), чтобы файлы доживали до конца дня; очистка в 00:00 и при переполнении;
- «Избранное» — личный чат для пересылки файлов телефон↔компьютер, **без защиты от автоочистки**; файлы заданий тоже не защищены;
- задачи/поручения: исполнитель подставляется автоматически по нажатому пользователю/сообщению, можно назначить offline-сотруднику;
- 1 января в каждом чате остаются 10 последних сообщений; старые удаляются;
- временный пароль нового пользователя `11111111` с принудительной сменой;
- администратор управляет пользователями, ролями, хранилищем, может удалить учётную запись (история сохраняется) и запустить RDP-подключение к компьютеру сотрудника;
- в «Новом чате» можно создать личный чат или группу с несколькими сотрудниками;
- Windows-клиент закрывается в трей, умеет автозапуск и уведомления;
- Android подключается по QR из desktop **или самостоятельно**: адрес сервера + отпечаток CA + логин/пароль; личный компьютер не нужен.
- Android умеет отправлять и скачивать файлы, работать с заданиями и «Избранным»; APK — с GitHub/облака.

## Скачать (v0.5.0)

| Файл | Платформа |
|---|---|
| [LanChat-Setup-Windows10-11-x64.exe](https://github.com/Soch0k/lanchat/releases/download/v0.5.0/LanChat-Setup-Windows10-11-x64.exe) | Windows 10/11 x64, per-user NSIS, без UAC |
| [LanChat-Setup-Windows7-x64.exe](https://github.com/Soch0k/lanchat/releases/download/v0.5.0/LanChat-Setup-Windows7-x64.exe) | Windows 7 SP1 x64, legacy Qt 5.15 |
| [LanChat-Server-Windows-x64.exe](https://github.com/Soch0k/lanchat/releases/download/v0.5.0/LanChat-Server-Windows-x64.exe) | Windows 10/11 x64 server |
| [LanChat-Android-10plus-debug.apk](https://github.com/Soch0k/lanchat/releases/download/v0.5.0/LanChat-Android-10plus-debug.apk) | Android 10+ (debug) |
| [SHA256SUMS.txt](https://github.com/Soch0k/lanchat/releases/download/v0.5.0/SHA256SUMS.txt) | Контрольные суммы |

Оба Windows-установщика собраны в GitHub Actions. Локальная сборка Win7 (если понадобится) описана в [docs/14-windows-local-build-and-release.md](docs/14-windows-local-build-and-release.md). Все Windows-файлы **не подписаны** — это тестовый MVP, SmartScreen может показать предупреждение.

## Ключевые решения

| Решение | Выбор | Почему |
|---|---|---|
| Топология | Центральный сервер, не P2P | Нужны общая история, квоты, управление пользователями и задачи |
| Desktop modern | Qt 6.8 LTS Widgets, C++ | Win10/11 + Linux без ограничений Win7; лёгкий, быстрый, трей |
| Desktop legacy | Qt 5.15.x Widgets, C++ | Отдельный установщик Win7; feature-limited, не тянет modern вниз |
| Android | Kotlin + Jetpack Compose, minSdk 29 | Нативный фон, foreground service и уведомления; QR-пейринг |
| Сервер | Go + SQLite (WAL) + файлы на ФС | Один бинарник, простой деплой, достаточно для 100–300 пользователей |
| Транспорт | HTTPS + WSS, JSON, OpenAPI/AsyncAPI | Простота отладки, кодогенерация моделей, нормальная авторизация |
| Синхронизация | Единый журнал событий с `seq`, идемпотентность | Надёжный reconnect, offline-очередь, отсутствие дублей |
| Обнаружение | mDNS + ручной IP + QR | mDNS часто заблокирован; ручной путь обязателен |
| TLS | Собственный CA, pinning, RSA/SHA-256, TLS 1.2+ | Нет интернета; публичные CA не годятся |
| Хранение | Q + дневная надбавка E + очистка 00:00 + принудительная очистка | Файлы доживают до конца дня; диск не переполняется |
| «Избранное» | Без защиты, только пересылка | Требование заказчика; предупреждение в UI |
| Задачи | normal/deadline/urgent; auto-assignee; offline можно | Меньше полей, меньше ошибок; руководитель не ищет пользователя |
| RDP | Запуск системного RDP-клиента, без паролей | Техподдержка без встраивания RDP и хранения credentials |
| Админ | В клиенте; bootstrap через токен | Нет дефолтного пароля; аудит действий |
| Язык | Только русский | Требование заказчика |
| Биометрия Android | Не нужна | Упрощение |

## Почему не берём готовое

По обзору open-source (ноябрь 2026) **нет решения, закрывающего 80%+ требований**. Ближе всего:

- **Rocket.Chat** (~70%): MIT, retention и админка, но нет глобальной квоты, задач и Win7-клиента; retention может не удалять физические файлы.
- **Mattermost** (~65%): лучший чат/UX, но retention платный, глобальной квоты нет, Boards в maintenance, Win7 и Android 10 выпадают.
- **Nextcloud + Talk + Deck** (~70% на бумаге): файлы, квоты, retention, задачи, но квоты не глобальные, Deck слабее, Win7 только через старый браузер, UX не мессенджерный.
- **Prosody/XMPP** даёт готовую глобальную квоту файлов, но клиенты, задачи и админку всё равно писать самим.

Итог: пишем своё, но заимствуем проверенные идеи — event log и tray/UX у Telegram Desktop/Mattermost, retention-job у Rocket.Chat, модель задач у Vikunja, глобальную квоту у Prosody, LAN-discovery у LocalSend. Код под GPL/AGPL (Telegram Desktop, BeeBEEP, Nextcloud) в закрытый продукт не копируем.

## Документы

| Файл | Содержание |
|---|---|
| [docs/01-product-scope.md](docs/01-product-scope.md) | Цели, роли, сценарии, требования, MVP и non-goals |
| [docs/02-architecture.md](docs/02-architecture.md) | Компоненты, стек, протокол, модель данных, безопасность, деплой |
| [docs/03-storage-and-retention.md](docs/03-storage-and-retention.md) | Квоты, загрузка файлов, очистка, «Избранное», edge cases |
| [docs/04-tasks.md](docs/04-tasks.md) | Задания, приоритеты, цвета, права, уведомления, API |
| [docs/05-platforms.md](docs/05-platforms.md) | Windows 7/10/11, Linux, Android, сборка, установка, обновления |
| [docs/06-roadmap.md](docs/06-roadmap.md) | Этапы, сроки, вехи, MVP, пилот |
| [docs/07-workstreams-and-subagents.md](docs/07-workstreams-and-subagents.md) | Разделение работ и план параллельных субагентов |
| [docs/08-risks-and-pitfalls.md](docs/08-risks-and-pitfalls.md) | Реестр рисков и подводные камни |
| [docs/09-research-oss-and-stack.md](docs/09-research-oss-and-stack.md) | Обзор OSS и обоснование стека |
| [docs/10-open-questions.md](docs/10-open-questions.md) | Вопросы, на которые нужны ответы до старта кода |
| [docs/11-v2-changes.md](docs/11-v2-changes.md) | Ревизия v2: RDP, Win7 legacy, QR, квоты, закрепление |
| [docs/12-implementation-status.md](docs/12-implementation-status.md) | Что уже реализовано и что дальше |
| [docs/13-windows-builds.md](docs/13-windows-builds.md) | Windows-сборки, артефакты, подпись |
| [docs/14-windows-local-build-and-release.md](docs/14-windows-local-build-and-release.md) | Пошаговая сборка Win10/11 и Win7 на Windows, упаковка релиза |
| [docs/decisions.md](docs/decisions.md) | Журнал принятых решений |
| [deploy/README.md](deploy/README.md) | Установка сервера, backup/restore, обновление |
| [desktop/packaging/README.md](desktop/packaging/README.md) | NSIS/AppImage упаковка |
| [legacy-win7/packaging/README.md](legacy-win7/packaging/README.md) | Отдельный Win7 installer |
| [protocol/README.md](protocol/README.md) | Черновик REST/WebSocket-контракта |

## Быстрый старт (dev)

Готовые скрипты для текущей Linux-машины. Сервер запускается в фоне, поэтому
закрытие консоли его **не** останавливает:

```bash
./start-server.sh      # сборка при необходимости + запуск в фоне + health-check
./start-app.sh         # desktop-клиент; сервер запустит сам, если нужно
./stop-app.sh          # закрыть клиент, включая копию в трее
./stop-server.sh       # корректно остановить сервер (SIGTERM, затем SIGKILL)
```

Или одной командой:

```bash
./start-lanchat.sh     # сервер в фоне + клиент
./stop-lanchat.sh      # клиент + сервер
```

Сервер использует `runtime/server` (БД, файлы, TLS), пишет PID в
`runtime/server/server.pid`, лог в `runtime/server/server.log`. Скрипт сам
собирает сервер и desktop-клиент, если бинарник отсутствует или исходники
новее. Настройки можно переопределить переменными:

```bash
LANCHAT_DATA_DIR=/path/to/data \
LANCHAT_HTTP_ADDR=127.0.0.1:8080 \
LANCHAT_HTTPS_ADDR=0.0.0.0:8443 \
LANCHAT_PUBLIC_HOST=192.168.10.6 \
LANCHAT_TLS=on \
./start-server.sh
```

`start-server.sh` печатает HTTPS-адрес, путь к CA, **CA fingerprint** и leaf
fingerprint. Для Android используйте именно **CA fingerprint** (он не меняется
при перевыпуске сертификата) либо кнопку «Получить отпечаток CA с сервера» в
приложении. Leaf fingerprint — только для диагностики. `LANCHAT_PUBLIC_HOST`
должен быть LAN-IP сервера, а не `127.0.0.1`. Android: `android/README.md`;
legacy Win7: `legacy-win7/README.md`. Протокол: `protocol/openapi.yaml`,
`protocol/asyncapi.yaml`.

Ручной запуск для разработки:

```bash
cd server
LANCHAT_DATA_DIR=/tmp/lanchat-dev \
LANCHAT_HTTP_ADDR=127.0.0.1:8080 \
LANCHAT_HTTPS_ADDR=127.0.0.1:8443 \
LANCHAT_PUBLIC_HOST=127.0.0.1 \
go run ./cmd/lanchat-server

cd ../desktop
qmake6 lanchat.pro && make -j2
./build/lanchat
```

**Windows artifacts:** оба установщика собираются в GitHub Actions:
`LanChat-Setup-Windows10-11-x64.exe` (Qt 6.8.3/MSVC2022) и
`LanChat-Setup-Windows7-x64.exe` (Qt 5.15.2/MSVC2019 v142). Сервер —
`dist/windows10/server/lanchat-server.exe`. Инструкции:
`docs/14-windows-local-build-and-release.md`.

**Важно:** это функциональный MVP. Rate limit/lockout, bootstrap TTL, TLS-only API, audit retention, WS revoke и deploy/backup есть. Но Windows installer'ы не подписаны и не прошли smoke на чистых Win10/11 и Win7, Android проверен не на всех OEM, backup drill и часть security P2 не закрыты — до этого в общую LAN не выпускать.

## Ближайшие шаги

1. Финальная сверка OpenAPI/AsyncAPI с реализацией.
2. Rate limit/lockout, bootstrap TTL, audit retention, backup/restore drill.
3. Smoke установщиков Win10/11 и Win7 на чистых VM; AppImage; code signing.
4. Реальные проверки Win7 Qt5/MSVC2019, Android 10/13/15/16 и OEM.
5. Пилот на 10–20 сотрудниках, затем раскатка.

## Главное предупреждение

Windows 7 больше **не ограничивает** современный клиент: для неё будет отдельный Qt 5.15-клиент и отдельный установщик. Это снижает риск для Win10/11/Linux, но добавляет второй desktop-клиент и protocol-compatibility. Legacy-клиент получает только базовые функции и критические фиксы; modern — все новые.

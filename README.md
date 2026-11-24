# LAN Messenger / «Месенджер»

**Статус:** план v2 согласован, идёт реализация. Уже работают: server foundation, текстовый чат, WebSocket, sync, pins, modern desktop с SQLite-кэшем, Android Room/sync. Windows 7 вынесена в отдельный legacy-клиент.

## Что это

Корпоративный мессенджер, который работает **только в локальной сети** и не требует интернета:

- центральный сервер на Linux (текущий компьютер);
- клиенты: Windows 10/11 и Linux (современный Qt 6), отдельный legacy-клиент Windows 7 (Qt 5.15), Android 10+;
- переписка 1:1 и групповые чаты, закрепление чатов сверху;
- файлы хранятся на сервере, а не на устройствах;
- квота + дополнительная дневная квота (по умолчанию 3 ГБ), чтобы файлы доживали до конца дня; очистка в 00:00 и при переполнении;
- «Избранное» — личный чат для пересылки файлов телефон↔компьютер, **без защиты от автоочистки**; пользователь предупреждён;
- задачи/поручения: исполнитель подставляется автоматически по нажатому пользователю/сообщению, можно назначить offline-сотруднику;
- администратор управляет пользователями, ролями, хранилищем, а также может запустить RDP-подключение к компьютеру сотрудника системным клиентом;
- Windows-клиент закрывается в трей, умеет автозапуск и уведомления;
- Android подключается самим сотрудником по QR после входа в desktop, APK — с GitHub/облака.

## Ключевые решения

| Решение | Выбор | Почему |
|---|---|---|
| Топология | Центральный сервер, не P2P | Нужны общая история, квоты, управление пользователями и задачи |
| Desktop modern | Qt 6.8 LTS Widgets, C++ | Win10/11 + Linux без ограничений Win7; лёгкий, быстрый, трей |
| Desktop legacy | Qt 5.15.19 Widgets, C++ | Отдельный установщик Win7; feature-limited, не тянет modern вниз |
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
| [docs/decisions.md](docs/decisions.md) | Журнал принятых решений |
| [protocol/README.md](protocol/README.md) | Черновик REST/WebSocket-контракта |

## Быстрый старт (dev)

Сервер (HTTP only, TLS ещё не реализован):

```bash
cd server
LANCHAT_DATA_DIR=/tmp/lanchat-dev LANCHAT_HTTP_ADDR=127.0.0.1:8080 go run ./cmd/lanchat-server
# в stdout будет one-time bootstrap token
```

Modern desktop (Qt 6.8+):

```bash
cd desktop
qmake6 lanchat.pro && make -j2
./build/lanchat
# сервер: http://127.0.0.1:8080, логин/пароль созданного admin
```

Android: `android/README.md`; legacy Win7: `legacy-win7/README.md` (сборка на Windows/MSVC2019, здесь не проверялась). Протокол: `protocol/openapi.yaml`, `protocol/asyncapi.yaml`.

**Важно:** текстовый чат/WS/sync уже работают, но сервер пока без TLS, файлов, заданий и RDP. В общую LAN в таком виде не выпускать; следующий этап — TLS/CA.

## Ближайшие шаги

1. Ответить на оставшиеся детали в `docs/11-v2-changes.md` §5 (RDP opt-in, TTL QR, end-of-support Win7).
2. Собрать фундамент: Go-сервер, SQLite-схема, bootstrap/login, OpenAPI.
3. Параллельно: Qt 6 modern skeleton, Qt 5 Win7 legacy skeleton, Android skeleton.
4. Затем файлы/квота, задания, закрепление чатов, RDP, Android QR.
5. Пилот на 10–20 сотрудниках, затем раскатка.

## Главное предупреждение

Windows 7 больше **не ограничивает** современный клиент: для неё будет отдельный Qt 5.15-клиент и отдельный установщик. Это снижает риск для Win10/11/Linux, но добавляет второй desktop-клиент и protocol-compatibility. Legacy-клиент получает только базовые функции и критические фиксы; modern — все новые.

# LanChat Server

Сервер LAN-мессенджера: конфигурация, SQLite-схема, bootstrap первого
администратора, аутентификация, административные пользователи, настройки
хранилища (Q/E/C), аудит, health/info endpoints, текстовые чаты 1:1/группы,
«Избранное», сообщения, прочтения, персональные закрепления, журнал событий
`/sync`, snapshot и realtime WebSocket.

Текущий этап **не реализует** файлы/загрузки/вложения, задания, RDP-запуск,
pairing Android, очистку по расписанию, TLS и mDNS. Схема для этих сущностей
уже создана, чтобы следующие этапы не ломали БД.

## Требования

- Go 1.27.
- Linux (SQLite-файл и `statfs` для статистики диска).
- Зависимости: `modernc.org/sqlite` (pure Go, без CGO),
  `golang.org/x/crypto/argon2` и `github.com/coder/websocket`.

## Быстрый старт

```bash
cd server
go mod download
go test ./...
go build -o bin/lanchat-server ./cmd/lanchat-server
```

Запуск с настройками по умолчанию:

```bash
./bin/lanchat-server
# HTTP: :8080, данные: ./data
```

Пример с явными настройками:

```bash
LANCHAT_HTTP_ADDR=:8080 \
LANCHAT_DATA_DIR=/var/lib/lanchat \
LANCHAT_SERVER_NAME="Офис" \
LANCHAT_TIMEZONE=Europe/Moscow \
./bin/lanchat-server
```

При первом запуске (в БД ещё нет администратора) сервер печатает в stdout
одноразовый bootstrap-токен:

```
============================================================
 LANCHAT FIRST-RUN BOOTSTRAP TOKEN (one-time use)
 <token>
 POST /api/v1/setup/bootstrap with token, username, password
============================================================
```

Токен живёт только в памяти процесса, действует до создания первого админа и
инвалидируется после успешного bootstrap. Если задан
`LANCHAT_BOOTSTRAP_TOKEN`, используется он (значение не печатается). После
создания администратора bootstrap автоматически отключается; повторный запрос
возвращает `409 CONFLICT`.

## Переменные окружения

| Переменная | По умолчанию | Назначение |
|---|---|---|
| `LANCHAT_HTTP_ADDR` | `:8080` | Адрес HTTP-сервера |
| `LANCHAT_DATA_DIR` | `./data` | Каталог БД и будущих файлов |
| `LANCHAT_SERVER_NAME` | `LanChat` | Имя сервера в `/server/info` и login |
| `LANCHAT_BOOTSTRAP_TOKEN` | — | Одноразовый токен первого админа; если не задан, генерируется |
| `LANCHAT_TIMEZONE` | `Local` | IANA-зона (`Europe/Moscow`, `UTC`, …) |

TLS, прокси и mDNS пока не настраиваются. Не выставляйте сервер в интернет:
это HTTP без TLS, рассчитанный на доверенную LAN (до этапа TLS/CA).

## Первый администратор

```bash
curl -sS -X POST http://127.0.0.1:8080/api/v1/setup/bootstrap \
  -H 'Content-Type: application/json' \
  -d '{
    "token": "<токен из stdout>",
    "username": "admin",
    "password": "admin-password-123",
    "full_name": "Администратор Системы"
  }'
```

Пароль — минимум 10 символов (проверяется до создания пользователя). Пароли
хранятся только как Argon2id-хеш.

## Вход и сессии

Access-токен — 15 минут, refresh-токен — 30 дней; оба непрозрачные, в БД
лежат только их SHA-256 хеши. Refresh ротируется при каждом обновлении.

```bash
LOGIN=$(curl -sS -X POST http://127.0.0.1:8080/api/v1/auth/login \
  -H 'Content-Type: application/json' \
  -d '{
    "username": "admin",
    "password": "admin-password-123",
    "device_name": "Admin-PC",
    "platform": "linux",
    "app_version": "0.1.0"
  }')

ACCESS=$(printf '%s' "$LOGIN" | jq -r .access_token)
REFRESH=$(printf '%s' "$LOGIN" | jq -r .refresh_token)

curl -sS http://127.0.0.1:8080/api/v1/me \
  -H "Authorization: Bearer $ACCESS"

curl -sS -X POST http://127.0.0.1:8080/api/v1/auth/refresh \
  -H 'Content-Type: application/json' \
  -d "{\"refresh_token\":\"$REFRESH\"}"

curl -sS -i -X POST http://127.0.0.1:8080/api/v1/auth/logout \
  -H "Authorization: Bearer $ACCESS"
# 204 No Content
```

Временный пароль (`must_change_password=true`) разрешает только `GET /me`,
`POST /me/password` и выход; остальные endpoint'ы отвечают
`403 PASSWORD_CHANGE_REQUIRED`.

```bash
curl -sS -i -X POST http://127.0.0.1:8080/api/v1/me/password \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"current_password":"<временный>","new_password":"<новый пароль>"}'
```

## Пользователи

```bash
# Краткий справочник активных сотрудников (любой авторизованный)
curl -sS 'http://127.0.0.1:8080/api/v1/users?query=Иван' \
  -H "Authorization: Bearer $ACCESS"

# Список для админа (включая отключённых)
curl -sS 'http://127.0.0.1:8080/api/v1/admin/users?limit=100&offset=0' \
  -H "Authorization: Bearer $ACCESS"

# Создание сотрудника. Если temporary_password не передан, сервер сгенерирует
# его и вернёт один раз в ответе.
curl -sS -X POST http://127.0.0.1:8080/api/v1/admin/users \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{
    "username": "petrov",
    "full_name": "Петров Пётр",
    "position": "Инженер",
    "workplace": "Офис",
    "department": "ИТ",
    "role": "employee"
  }'

# Роль, отключение, RDP-поля (RDP использует клиент; сервер только хранит).
USER_ID=...
curl -sS -X PATCH "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{
    "role": "manager",
    "status": "active",
    "rdp_host": "192.168.1.50",
    "rdp_port": 3389,
    "rdp_enabled": false
  }'
```

Отключение пользователя (`status: "disabled"`) отзывает все его сессии.
Нельзя отключить или понизить последнего активного администратора, а также
снять роль/отключить самого себя.

## Чаты и сообщения

Типы чатов: `direct` (ровно один собеседник), `group` (название и участники)
и `saved` (личный чат пользователя, создаётся автоматически при первом
`GET /chats`). Direct-чат идемпотентен: канонический ключ пары хранится в
`chats.direct_key`, повторный запрос возвращает существующий чат с `200`.

```bash
# 1:1. Повторный запрос вернёт тот же чат (200 вместо 201).
curl -sS -X POST http://127.0.0.1:8080/api/v1/chats \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"type":"direct","member_ids":["<USER_ID>"]}'

# Группа: title обязателен, member_ids — от 1 до 100 участников.
curl -sS -X POST http://127.0.0.1:8080/api/v1/chats \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"type":"group","title":"Проект","member_ids":["<USER_ID_1>","<USER_ID_2>"]}'

# Список: закреплённые первыми, затем по последнему сообщению.
# Каждый элемент содержит last_message, unread_count, last_read_seq,
# pinned/pinned_at и участников с краткими профилями.
curl -sS 'http://127.0.0.1:8080/api/v1/chats?limit=50' \
  -H "Authorization: Bearer $ACCESS"

curl -sS "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID" \
  -H "Authorization: Bearer $ACCESS"

# История: новые сообщения первыми. before и before_id — взаимозаменяемые
# курсоры; limit 1..100. Tombstone возвращается с deleted_at и text=null.
curl -sS "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/messages?limit=50" \
  -H "Authorization: Bearer $ACCESS"
curl -sS "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/messages?limit=50&before=$MESSAGE_ID" \
  -H "Authorization: Bearer $ACCESS"

# Отправка. client_msg_id обязателен (UUID). Повтор с тем же client_msg_id и
# тем же текстом вернёт существующее сообщение с 200; другое содержимое —
# 409 IDEMPOTENCY_MISMATCH.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/messages" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{
    "client_msg_id":"9f0f1d9e-6a8a-4c1e-9d6f-0d5f47d0c111",
    "text":"Привет",
    "reply_to_id":null
  }'

# Редактирование и удаление (tombstone) — только автор; владелец группы может
# удалить чужое сообщение. Admin не удаляет чужие сообщения через этот API.
curl -sS -X PATCH "http://127.0.0.1:8080/api/v1/messages/$MESSAGE_ID" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"text":"Привет (ред.)"}'

curl -sS -i -X DELETE "http://127.0.0.1:8080/api/v1/messages/$MESSAGE_ID" \
  -H "Authorization: Bearer $ACCESS"
# 204 No Content

# Прочтение: по чату (до seq) или по конкретному сообщению.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/read" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"last_read_seq":42}'

curl -sS -X POST "http://127.0.0.1:8080/api/v1/messages/$MESSAGE_ID/read" \
  -H "Authorization: Bearer $ACCESS"
```

`last_read_seq` монотонно растёт и ограничивается максимальным `seq` чата.
`unread_count` считает чужие непрочитанные сообщения с `seq > last_read_seq`.
Доступ проверяется на каждой операции: чужой существующий чат/сообщение даёт
`403 FORBIDDEN`, несуществующий — `404 NOT_FOUND`.

### Закреплённые чаты

Закрепление персональное и синхронизируется между устройствами пользователя.
Максимум 20; повторный `POST` идемпотентен, `DELETE` идемпотентен (`204`).
Сортировка v1 — последнее закрепление сверху (`position: 1` у нового пина).

```bash
curl -sS -X POST "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/pin" \
  -H "Authorization: Bearer $ACCESS"
# 409 PIN_LIMIT_REACHED после 20 закреплений

curl -sS -i -X DELETE "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/pin" \
  -H "Authorization: Bearer $ACCESS"
# 204 No Content
```

## Синхронизация и WebSocket

Все изменения чата/сообщения/пина/прочтения пишутся в `events` в той же
транзакции, что и сама операция. `GET /sync` отдаёт только события, доступные
пользователю: события чата — его участникам, `chat.pinned`/`chat.unpinned`/
`read.updated` — только владельцу пина/прочтения.

```bash
# since_seq обязателен. limit 1..500. server_epoch опционален: несовпадение
# (как и слишком старый/будущий since_seq) даёт 409 SNAPSHOT_REQUIRED.
curl -sS 'http://127.0.0.1:8080/api/v1/sync?since_seq=0&limit=500' \
  -H "Authorization: Bearer $ACCESS"

# Полный снапшот: snapshot_seq, server_epoch, чаты, участники, последние
# сообщения и пустой tasks (этап заданий ещё не реализован).
curl -sS 'http://127.0.0.1:8080/api/v1/snapshot?message_limit_per_chat=20' \
  -H "Authorization: Bearer $ACCESS"
```

`/sync` возвращает `events` (возрастание `seq`), `next_seq`, `has_more`,
`server_epoch`, `server_time`; `snapshot_seq` в `/sync` пока всегда `null`.
Клиент сохраняет `snapshot_seq` из `/snapshot`, затем догоняет через
`/sync?since_seq=<snapshot_seq>`. Если `next_seq > since_seq`, следующий запрос
делается с новым `next_seq` даже при пустом `events`.

WebSocket: `GET /api/v1/ws` с заголовком `Authorization: Bearer <access>`.
Токен в query не передаётся. Один пользователь может иметь несколько
соединений (устройств).

```bash
websocat -H "Authorization: Bearer $ACCESS" \
  ws://127.0.0.1:8080/api/v1/ws
```

Первым кадром сервер всегда присылает `hello`:

```json
{"type":"hello","seq":123,"server_epoch":"…","server_time":"2026-11-24T10:00:00.000000Z","protocol":2,"heartbeat_seconds":30,"pong_timeout_seconds":90,"resume_supported":true,"max_frame_bytes":1048576,"user_id":"…","session_id":"…"}
```

Далее — события (поле `type` занято значением `event`, тип события лежит в
`event_type`):

```json
{"type":"event","seq":124,"event_type":"message.created","ts":"2026-11-24T10:00:01.000000Z","data":{"message":{…}}}
```

Клиент может отправить `{"type":"subscribe","since_seq":123}`; сервер ответит
`{"type":"subscribed","from_seq":123,"current_seq":…}` и дошлёт доступные
события. Опционально `?since_seq=` можно передать при подключении. `ping`
клиента получает `pong` с эхом `ts` и `server_time`; сервер также шлёт
protocol-level ping каждые 30 секунд. При истечении access-токена соединение
закрывается кодом `4401`, при отзыве сессии/отключении пользователя — `4403`.
Медленный потребитель отключается; клиент догоняет через `/sync`.

Без TLS WebSocket использует `ws://`; в контракте для боевого контура указан
`wss://` после этапа TLS.

## Хранилище и квота

Модель v2: `Q = quota_bytes`, `E = daily_extra_quota_bytes`,
`C = cleanup_bytes`. В течение дня доступно `Q + E`; ежедневная очистка и
загрузка файлов появятся позже. Валидация:

- `Q > 0`;
- `E >= 0`, не больше 10 ГиБ;
- `C > 0`, `C <= Q`;
- `Q + E` не переполняет int64 и не превышает 80% объёма диска.

```bash
curl -sS http://127.0.0.1:8080/api/v1/admin/storage \
  -H "Authorization: Bearer $ACCESS"

curl -sS -X PUT http://127.0.0.1:8080/api/v1/admin/storage \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{
    "quota_bytes": 10737418240,
    "daily_extra_quota_bytes": 3221225472,
    "cleanup_bytes": 1073741824
  }'

curl -sS http://127.0.0.1:8080/api/v1/admin/storage/usage \
  -H "Authorization: Bearer $ACCESS"
```

`usage` возвращает `used_bytes`, `reserved_bytes`, `protected_bytes`,
`effective_used`, `disk_free`, `disk_total`, `disk_reserve` и текущие Q/E/C.
Пока нет загрузок, used/reserved/protected равны нулю. Таблица `saved_items`
не содержит `protected`: «Избранное» не защищено от очистки (требование v2).

## Аудит

```bash
curl -sS 'http://127.0.0.1:8080/api/v1/admin/audit?limit=100' \
  -H "Authorization: Bearer $ACCESS"

# Фильтры: action, actor_id, limit, offset
curl -sS 'http://127.0.0.1:8080/api/v1/admin/audit?action=admin.storage_updated' \
  -H "Authorization: Bearer $ACCESS"
```

Пишутся: `bootstrap.completed`, `auth.login`, `auth.login_failed`,
`auth.logout`, `auth.password_changed`, `admin.user_created`,
`admin.user_updated`, `admin.storage_updated`. Пароли, временные пароли и
токены в аудит и логи не попадают.

## Публичные endpoint'ы

```bash
curl -sS http://127.0.0.1:8080/api/v1/health
curl -sS http://127.0.0.1:8080/api/v1/server/info
```

`/health` не отдаёт данных. `/server/info` содержит `name`, `version`,
`protocol`, `server_epoch`, `timezone` и `quota`
(`quota_bytes`, `daily_extra_quota_bytes`, `cleanup_bytes`,
`quota_effective_today`).

## API

| Метод | Путь | Доступ |
|---|---|---|
| GET | `/api/v1/health` | публичный |
| GET | `/api/v1/server/info` | публичный |
| POST | `/api/v1/setup/bootstrap` | одноразовый токен |
| POST | `/api/v1/auth/login` | публичный |
| POST | `/api/v1/auth/refresh` | refresh-токен |
| POST | `/api/v1/auth/logout` | Bearer или refresh-токен |
| GET | `/api/v1/me` | Bearer |
| POST | `/api/v1/me/password` | Bearer |
| GET | `/api/v1/users` | Bearer |
| GET | `/api/v1/chats` | Bearer |
| POST | `/api/v1/chats` | Bearer |
| GET | `/api/v1/chats/{id}` | Bearer (участник) |
| GET | `/api/v1/chats/{id}/messages` | Bearer (участник) |
| POST | `/api/v1/chats/{id}/messages` | Bearer (участник) |
| POST | `/api/v1/chats/{id}/read` | Bearer (участник) |
| POST | `/api/v1/chats/{id}/pin` | Bearer (участник) |
| DELETE | `/api/v1/chats/{id}/pin` | Bearer (участник) |
| PATCH | `/api/v1/messages/{id}` | автор |
| DELETE | `/api/v1/messages/{id}` | автор / владелец группы |
| POST | `/api/v1/messages/{id}/read` | Bearer (участник) |
| GET | `/api/v1/sync` | Bearer |
| GET | `/api/v1/snapshot` | Bearer |
| GET | `/api/v1/ws` | Bearer (WebSocket) |
| GET | `/api/v1/admin/users` | admin |
| POST | `/api/v1/admin/users` | admin |
| PATCH | `/api/v1/admin/users/{id}` | admin |
| GET | `/api/v1/admin/storage` | admin |
| PUT | `/api/v1/admin/storage` | admin |
| GET | `/api/v1/admin/storage/usage` | admin |
| GET | `/api/v1/admin/audit` | admin |

Ошибки имеют единый вид:

```json
{
  "code": "VALIDATION",
  "message": "Ошибка валидации",
  "details": {"fields": {"quota_bytes": "Q должна быть больше 0"}},
  "request_id": "…"
}
```

`X-Request-ID` можно передать свой; сервер проверит формат и вернёт его в
заголовке и в теле ошибки. Ответы JSON, `Content-Type: application/json`.
Коды: `AUTH_INVALID`, `AUTH_EXPIRED`, `FORBIDDEN`, `NOT_FOUND`, `VALIDATION`,
`CONFLICT`, `IDEMPOTENCY_MISMATCH`, `PIN_LIMIT_REACHED`, `SNAPSHOT_REQUIRED`,
`PASSWORD_CHANGE_REQUIRED`, `METHOD_NOT_ALLOWED`, `PAYLOAD_TOO_LARGE`,
`INTERNAL`. Добавлены security headers
(`X-Content-Type-Options`, `X-Frame-Options`, CSP, `Cache-Control: no-store`).
CORS не включён.

## Данные и миграции

```
<LANCHAT_DATA_DIR>/
└── lanchat.db          # SQLite, WAL, synchronous=FULL, busy_timeout=5000,
                        # foreign_keys=ON
```

Схема создаётся встроенными миграциями при старте (текущая версия — 2):
`schema_migrations`, `users`, `sessions`, `devices`, `pairing_tokens`,
`settings`, `audit_log`, `chats`, `chat_members`, `messages`, `events`,
`blobs`, `attachments`, `attachment_refs`, `saved_items`, `chat_pins`,
`tasks`, `task_events`, `upload_sessions`, `cleanup_runs`.

Миграция `0002_chat_ws.sql` добавляет `chats.direct_key` (частичный UNIQUE-
индекс для канонического ключа пары), `events.chat_id` с индексами
`(seq)`/`(chat_id, seq)`, `messages.seq` (seq события `message.created`) и
`messages.deleted_by` с индексами `(chat_id, seq)`/`(chat_id, deleted_at)`.
`chat_pins` и `messages` созданы ещё в v1.

У `users` уже есть `rdp_host`, `rdp_port`, `rdp_enabled`, `hostname`,
`last_ip`. У `settings` — Q/E/C и `server_epoch`. `saved_items` намеренно не
имеет признака `protected`; «Избранное» не защищено от автоочистки. Таблицы
`blobs`, `attachments`, `tasks`, `upload_sessions` пока не используются API.

Сервер рассчитан на один процесс (SQLite — один писатель). Не запускайте две
копии на одном файле БД. Для backup нужен `sqlite3 .backup` и копирование
blob'ов — это следующий этап.

## Тесты

```bash
cd server
go test ./...
```

Покрыты: миграции/прагмы/обязательные таблицы и поля v2, конфиг, Argon2id,
health, server info, bootstrap (включая сгенерированный токен и повтор 409),
login, me, refresh-ротация, logout, must_change_password, создание/список/патч
пользователей, валидация Q/E/C, usage, аудит и JSON-ошибки 404/405. Для чатов:
идемпотентность direct (включая обратный порядок участников), видимость чата
двумя участниками, IDOR (403 на чужой чат/сообщение/пин), send/list/sync,
идемпотентность `client_msg_id`, edit/delete tombstone, unread/read, пагинация,
лимит 20 пинов и персональность пинов, `/snapshot`, WebSocket `hello` и
broadcast `message.created` через `websocket.Dial` + `httptest`.

## systemd

Пример unit — `deploy/lanchat.service`. Установка:

```bash
sudo useradd --system --home /var/lib/lanchat --shell /usr/sbin/nologin lanchat
sudo install -d -o lanchat -g lanchat -m 0700 /var/lib/lanchat /etc/lanchat
sudo install -m 0755 bin/lanchat-server /usr/local/bin/lanchat-server
sudo install -m 0644 deploy/lanchat.service /etc/systemd/system/lanchat.service
sudo systemctl daemon-reload
sudo systemctl enable --now lanchat
sudo journalctl -u lanchat -f
```

## Ограничения текущего этапа

- Нет TLS/CA, mDNS, QR-пейринга и fingerprint. Только HTTP в доверенной LAN.
- На томе меньше ~17 ГиБ значения Q/E по умолчанию (10+3 ГиБ) не пройдут
  проверку `Q + E ≤ 80%`: уменьшите квоту через `PUT /admin/storage`.
- Нет файлов/загрузок/вложений и задач: сообщения только `text`,
  `attachments` всегда `[]`, блок `tasks` в snapshot пустой.
- Нет управления участниками группы (`POST/DELETE /chats/{id}/members`),
  переименования чата, поиска и forward/save.
- Нет admin-override удаления чужих сообщений через API.
- Закрепления не имеют ручной сортировки: положение вычисляется как
  newest-first (`position: 1` у последнего пина).
- Журнал `events` не чистится и не сжимается; `SNAPSHOT_REQUIRED` по возрасту
  появится вместе с retention.
- WebSocket hub хранится в памяти процесса: при рестарте соединения рвутся,
  клиенты переподключаются и догоняют через `/sync`. Несколько экземпляров
  сервера на одной БД не поддерживаются.
- Нет rate limit на отправку сообщений и `/sync`.
- Нет планировщика очистки 00:00, форсированной очистки при загрузке и
  контроля свободного места при загрузке.
- Нет смены/сброса пароля администратором, `revoke-sessions`, списка сессий и
  устройств, пейринга Android.
- Нет rate limit/lockout логина и очистки просроченных сессий; для LAN-пилота
  это нужно добавить до эксплуатации.
- Нет Idempotency-Key, ограничения одновременных загрузок и резервирования.
- `server_epoch` создаётся один раз; процедура restore/инкремента epoch ещё не
  реализована.
- Приложение не поддерживает прокси и `X-Forwarded-For`: IP берётся из
  `RemoteAddr`.
- TLS, backup, шифрование диска и мониторинг — зона эксплуатации.

## Безопасность

- Argon2id: 19 MiB, t=2, p=1, соль 16 байт, ключ 32 байта (OWASP baseline).
- Opaque access/refresh токены: 256/384 бит энтропии, в БД только SHA-256.
- Access — 15 минут, refresh — 30 дней с ротацией; logout/disable отзывают
  сессии.
- Пароль минимум 10 символов; временные пароли генерируются без неоднозначных
  символов и требуют смены.
- SQL только через параметры; JSON-лимит 1 МиБ; security headers; request id.
- Bootstrap-токен печатается в stdout один раз — это осознанное исключение,
  необходимое для первичной настройки. Не сохраняйте вывод в общий лог.

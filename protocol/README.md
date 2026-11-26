# Protocol v2.1 (DRAFT, synced with server)

**Статус:** DRAFT v2.1, синхронизирован с текущей реализацией `server/` (2026-11-24). Не финальный контракт. Владелец — поток W1. Любое изменение API/схемы/события — через review W2/W7/W8 и интегратора.

## 0. Машинночитаемые контракты

- [`openapi.yaml`](openapi.yaml) — OpenAPI 3.1: REST `/api/v1`, auth/pairing, users/admin, storage Q/E/C, chats/messages/saved, uploads/files, tasks, sync/snapshot, server info/health/CA, TLS, client update. Явно описаны коды ошибок, идемпотентность (только `POST /tasks` + `client_msg_id`), правило Q+E, «Избранное» и task/task_source как не-protected, admin RDP. Операции, которых ещё нет в сервере, помечены `x-implemented: false`.
- [`asyncapi.yaml`](asyncapi.yaml) — AsyncAPI 3.0: WSS `/api/v1/ws`, `hello`, `event`, `ping`/`pong`, каталог событий `message.*`, `file.deleted`/`attachment.deleted`, `chat.*`, `task.*` (включая `task.reopened` и карточку задания), `read.updated`, `history.pruned`, ephemeral `presence.changed`/`typing`.
- [`fixtures/`](fixtures/) — общие JSON-примеры для contract-тестов и кодогенерации: `login-response.json`, `chat.json`, `message.json`, `task-card.json`, `task-deadline.json`, `task-urgent.json`, `task-reopened-event.json`, `storage.json`, `pairing.json`, `event.json`. В `storage.json` и `pairing.json` по два объекта; `event.json` и `task-reopened-event.json` — `EventEnvelope` для REST `/sync` (WS-обёртка описана в `asyncapi.yaml`).

При расхождении YAML с прозой этого README приоритет у YAML для машинных полей; продуктовые правила уточняются в `docs/11-v2-changes.md` и на review. Тяжёлые валидаторы/зависимости не добавлены; синтаксис YAML проверяется `python3 -c "import yaml; yaml.safe_load(open('protocol/openapi.yaml'))"` (аналогично для `asyncapi.yaml`), локальные `$ref` и уникальность `operationId` — скриптом в CI/review.

### 0.1 Что нового в v2.1

- **Обновления клиентов:** публичные `GET /client/update?platform=...&version=...` (ответ `ClientUpdate`, `204` без манифеста, `422` для неизвестной платформы) и `GET|HEAD /client/update/file/{platform}` (`application/octet-stream`, `Range`/`206`, `X-Checksum-Sha256`, `404` без файла). Манифест `manifest.json` — операторский файл в `LANCHAT_UPDATE_DIR`, вне БД.
- **Ежегодная очистка истории:** 1 января 00:00 по локальному времени сервера (с catch-up при старте) в каждом чате остаются 10 последних сообщений; в `/sync` и WS приходит `history.pruned` с `{chat_id, count, year}` — по событию на затронутый чат. Строки заданий и `task_events` сохраняются, но старые карточки-сообщения могут быть удалены. Повторный запуск за тот же год идемпотентен (`settings.history_pruned_year`).
- **`task`/`task_source` не protected:** эти refs дают только ACL-доступ к файлам задания; `Attachment.protected` всегда `false`, `StorageUsage.protected_bytes`/`protected` всегда `0`. Автоочистка может удалить файл задания.
- **`POST /admin/users`:** без `temporary_password` используется `11111111`, `must_change_password=true` всегда. Минимум для временного пароля — 8 символов.

## 1. База

- База: `https://<host>:8443/api/v1`
- WebSocket: `wss://<host>:8443/api/v1/ws`
- Формат: JSON UTF-8, `Content-Type: application/json`.
- Время: UTC ISO-8601 (`2026-11-23T12:00:00Z`); даты заданий — `YYYY-MM-DD` в часовом поясе компании.
- ID: UUIDv7/UUIDv4 строки; серверный `seq` — целое.
- Версия API в пути; заголовки `X-Client-Version`, `X-Protocol-Version`.
- TLS 1.2+; клиент pin'ит CA/fingerprint, полученный при пейринге (QR/ручной ввод).
- Никаких внешних вызовов, CDN, телеметрии.

## 2. Аутентификация

### 2.1 Вход

`POST /auth/login`

```json
{
  "username": "ivanov",
  "password": "…",
  "device_name": "Win7-PC-01",
  "platform": "windows",
  "app_version": "0.1.0"
}
```

Ответ:

```json
{
  "user": { "id": "...", "username": "ivanov", "full_name": "Иванов Иван", "role": "employee" },
  "access_token": "...",
  "refresh_token": "...",
  "access_expires_in": 900,
  "refresh_expires_in": 2592000,
  "must_change_password": false,
  "server": {
    "name": "Office",
    "version": "2.0.0",
    "protocol": 2,
    "server_epoch": "4f2c…",
    "epoch": "4f2c…",
    "tls": {
      "enabled": true,
      "fingerprint_sha256": "…leaf 64 hex…",
      "ca_fingerprint_sha256": "…CA 64 hex…",
      "https_port": 8443,
      "ca_url": "https://host:8443/api/v1/server/ca"
    },
    "fingerprint": "…",
    "tls_fingerprint": "…"
  }
}
```

- Access-токен — Bearer, короткий (15 мин).
- Refresh-токен — 30 дней, хранится в защищённом хранилище ОС, ротируется.
- `POST /auth/refresh` — новый access; `POST /auth/logout` — отзыв.
- WS: `Authorization: Bearer <access_token>` в заголовке (не в query, чтобы не логировать).
- Пароль временный → `must_change_password=true`, все остальные endpoints, кроме смены пароля/логаута, возвращают `403 PASSWORD_CHANGE_REQUIRED`.

### 2.2 Bootstrap

`POST /setup/bootstrap` с одноразовым токеном из консоли сервера:

```json
{ "token": "...", "username": "admin", "password": "...", "full_name": "..." }
```

Создаёт первого `admin`; токен инвалидируется. Возвращает пользователя и `bootstrap_completed`; клиент затем выполняет обычный `/auth/login`. Повтор — `409`.

### 2.3 Android QR-пейринг (сотрудник сам)

`POST /auth/pairing/start` (desktop, authenticated):

```json
{ "device_name": "Pixel 7", "ttl_seconds": 600 }
```

Ответ: `{ pairing_id, pairing_token, expires_at, qr_payload, user_id, server_fingerprint, ca_fingerprint }`, где `qr_payload = lanchat://host:port?fp=<leaf SHA-256>&cafp=<CA SHA-256>&pair=<token>&v=2&uid=<user_id>`. Пароль в QR не входит. `fp`/`server_fingerprint` — leaf SHA-256, `cafp`/`ca_fingerprint` — стабильный SHA-256 CA. Новые клиенты пиннят CA; `fp` нужен старым клиентам. Админ не участвует; CA можно скачать по `ca_url` из `/server/info`. TTL — 10 минут (60–600 с), default 600. Pairing работает только по HTTPS; на HTTP-порту или при `LANCHAT_TLS=off` — `409 TLS_DISABLED`.

Android сканирует QR (можно без Wi-Fi), хранит конфиг. Позже, при подключении к Wi-Fi/LAN:

`POST /auth/pairing/redeem`:

```json
{ "pairing_token": "...", "device_name": "Pixel 7", "platform": "android" }
```

Ответ: `user`, `access_token`, `refresh_token`, device id. Токен одноразовый, TTL 10 мин, после успеха инвалидируется. Устройство можно отозвать в `/me/sessions`. Если Wi-Fi ещё нет — приложение показывает «подключитесь к Wi-Fi» и повторяет redeem.

## 3. Ошибки

```json
{
  "code": "QUOTA_EXCEEDED",
  "message": "Недостаточно места в хранилище",
  "details": { "used": 10737418240, "quota": 10737418240, "daily_extra": 3221225472, "effective": 13958643712 },
  "request_id": "..."
}
```

Коды: `AUTH_INVALID`, `AUTH_EXPIRED`, `FORBIDDEN`, `NOT_FOUND`, `METHOD_NOT_ALLOWED`, `VALIDATION`, `CONFLICT`, `QUOTA_EXCEEDED`, `DISK_FULL`, `UPLOAD_INCOMPLETE`, `CLEANUP_IN_PROGRESS`, `SNAPSHOT_REQUIRED`, `RATE_LIMITED`, `VERSION_UNSUPPORTED`, `PASSWORD_CHANGE_REQUIRED`, `TLS_DISABLED`, `PAYLOAD_TOO_LARGE`, `GONE`, `INTERNAL`; task/RDP-коды — `TASK_ASSIGNEE_DISABLED`, `TASK_ASSIGNEE_CONTEXT_MISMATCH`, `TASK_PRIORITY_DATE_CONFLICT`, `TASK_DUE_DATE_IN_PAST`, `TASK_INVALID_TRANSITION`, `PIN_LIMIT_REACHED`, `RDP_DISABLED`, `RDP_NOT_CONFIGURED`, `RDP_TARGET_MISMATCH`.

HTTP: 200/201/204, 400, 401, 403, 404, 409, 410, 413, 422, 429, 503, 507, 500. `410` — объект удалён/больше недоступен (tombstone); `503` — временно (очистка/перегрузка); `426` — версия клиента.

## 4. Идемпотентность и лимиты

- `client_msg_id` (UUID) уникален в рамках отправителя; повтор `POST /messages` возвращает существующее сообщение, не создаёт дубль.
- `Idempotency-Key` для критичных операций: создание пользователя, смена квоты, создание задания, начало/завершение upload. Повтор с тем же ключом возвращает тот же результат.
- `PUT /uploads/{id}` идемпотентен по offset; повтор чанка — `204`; запись за `declared_size` отклоняется.
- Лимиты: логин 5/мин/IP; сообщения 30/мин/пользователь; загрузки 3 одновременно; админ-операции 60/мин. Превышение — `429` + `Retry-After`.
- Пагинация: `?before=<message_id>&limit=50` (max 100); sync `?since_seq=&limit=500`.
- Размер JSON — до 1 МБ; файлы — чанками.

## 5. Синхронизация

`GET /sync?since_seq=123&limit=500`

```json
{
  "events": [
    { "seq": 124, "type": "message.created", "ts": "...", "data": { ... } }
  ],
  "next_seq": 124,
  "has_more": false,
  "server_epoch": "4f2c…",
  "snapshot_seq": null,
  "server_time": "..."
}
```

- `seq` монотонный, глобальный; клиент хранит `last_seq`.
- События фильтруются по правам: только чаты пользователя; задания — creator/assignee/admin или участник чата карточки.
- `next_seq` — максимальный **просмотренный** seq, даже если доступных событий не было. Клиент сдвигает курсор; иначе он застрянет на «пустых» страницах.
- Если `since_seq` слишком старый/события вычищены, `since_seq > current_seq` или `server_epoch` не совпал — `409 SNAPSHOT_REQUIRED`; клиент делает полную синхронизацию на границе `snapshot_seq`.
- `server_epoch` в `/server/info`, `/sync` и `hello`: при restore/пересоздании сервера epoch меняется; клиент с другим epoch сбрасывает кэш и делает snapshot.
- WS после подключения присылает `hello` с текущим `seq`/epoch; клиент может догнать через `/sync`, затем слушать WS.
- Событие и изменение в БД — в одной транзакции. Клиент применяет идемпотентно (по `seq`/ID).

Снапшот: `GET /snapshot?message_limit_per_chat=20` (параметр `since_seq` в текущей реализации не используется) возвращает `snapshot_seq`, `server_epoch`, чаты/задания и страницы истории на этой границе. Клиент сохраняет `snapshot_seq` и догоняет `/sync?since_seq=snapshot_seq`. Это единственный корректный путь после `SNAPSHOT_REQUIRED`, restore или смены epoch. `sync.snapshot_seq` пока всегда `null`; граница берётся из `/snapshot`.

### 5.1 Типы событий

| Тип | Данные |
|---|---|
| `message.created` | message |
| `message.updated` | message (edit) |
| `message.deleted` | message_id, chat_id |
| `file.deleted` / `attachment.deleted` | attachment_id, message_id, reason |
| `chat.created` | chat, members |
| `chat.member_added/removed` | chat_id, user_id |
| `read.updated` | chat_id, user_id, last_read_seq |
| `history.pruned` | chat_id, count, year (v2.1; по событию на чат после годовой очистки) |
| `task.created` | task, message |
| `task.updated` | task |
| `task.status_changed` | task_id, status, actor_id |
| `task.cancelled` | task_id, actor_id |
| `task.reopened` | task, task_id, previous_status, status, actor_id, comment |
| `chat.pinned` / `chat.unpinned` | chat_id, user_id, pinned_at |
| `presence.changed` | user_id, online, last_seen (ephemeral, не в БД) |
| `typing` | chat_id, user_id (ephemeral, не в БД) |

Ephemeral-события не попадают в `/sync`; после reconnect presence/typing восстанавливаются.

## 6. Пользователи и админка

| Метод | Путь | Кто |
|---|---|---|
| GET | `/me` | все |
| PATCH | `/me` | свой профиль (ограниченные поля) |
| POST | `/me/password` | смена пароля |
| GET | `/users?query=` | справочник (краткие поля) |
| GET | `/users/{id}` | профиль (краткий) |
| GET | `/admin/users?query=&status=` | admin |
| POST | `/admin/users` | admin |
| PATCH | `/admin/users/{id}` | admin |
| POST | `/admin/users/{id}/reset-password` | admin; `temporary_password`, `must_change_password`, `user` |
| POST | `/admin/users/{id}/revoke-sessions` | admin; `204` |
| POST | `/admin/users/{id}/disable` | admin; `200 {user}` + revoke сессий |
| POST | `/admin/users/{id}/enable` | admin; `200 {user}` |
| GET | `/admin/users/{id}/sessions` | admin; `{user_id, items}` включая отозванные |
| DELETE | `/admin/users/{id}/sessions/{sessionId}` | admin; `204` (чужая — `404`) |
| GET | `/admin/status` | admin; сводка db/storage/disk/counts/cleanup/tls |
| GET/PUT | `/admin/storage` | admin; `quota_bytes`, `daily_extra_quota_bytes`, `cleanup_bytes` |
| GET | `/admin/storage/usage` | admin; used, reserved, protected (всегда 0), Q+E, disk |
| POST | `/admin/storage/cleanup` | admin |
| GET | `/admin/users/{id}/support` | admin; RDP host/port/enabled, hostname, last_ip |
| POST | `/admin/users/{id}/rdp-audit` | admin; `204`; target host/port должен совпадать с support |
| GET | `/admin/audit` | admin |
| POST | `/admin/protected/{attachment_id}/remove` | admin; запланировано (`x-implemented: false`); в v2.1 защищённых вложений нет |

**Текущая реализация:** `/admin/protected/{id}/remove` не реализован (`x-implemented: false`). В v2.1 `task`/`task_source` не защищают файлы: `protected` всегда `false`, `protected_bytes` всегда `0`. «Избранное» также не protected и удаляется штатной очисткой/`DELETE /saved/{id}`.

Создание пользователя:

```json
{
  "username": "petrov",
  "full_name": "Петров Пётр",
  "position": "Инженер",
  "workplace": "Офис, 3 этаж",
  "department": "ИТ",
  "role": "employee",
  "manager_id": "...",
  "temporary_password": "..." // необязательно; иначе 11111111
}
```

Пароль показывается один раз; `must_change_password=true` всегда. Сервер не хранит plaintext. Временный пароль — минимум 8 символов; без `temporary_password` используется `11111111`. `workplace`/`department` — строки (не UUID-объекты), `server_generated` не поддерживается.

## 7. Чаты и сообщения

| Метод | Путь | Назначение |
|---|---|---|
| GET | `/chats` | список чатов, last message, unread |
| POST | `/chats` | создать direct/group |
| GET | `/chats/{id}` | детали, участники |
| PATCH | `/chats/{id}` | название/участники (владелец) |
| GET | `/chats/{id}/messages?before=&limit=` | история |
| GET | `/chats/{id}/search?q=` | поиск по чату (v1) |
| POST/DELETE | `/chats/{id}/pin` | закрепить/открепить (персонально) |
| POST | `/chats/{id}/messages` | отправить |
| PATCH | `/messages/{id}` | редактировать |
| DELETE | `/messages/{id}` | удалить (tombstone) |
| POST | `/messages/{id}/read` | отметка прочтения |
| POST | `/messages/{id}/forward` | переслать |

**Текущая реализация:** `PATCH /chats/{id}`, `/members` (add/remove), `/search`, `/messages/{id}/forward` ещё не реализованы; в OpenAPI они помечены `x-implemented: false`. Пересылка на текущем этапе — `save` + новое сообщение с `attachment_ids`.

Отправка:

```json
{
  "client_msg_id": "018f...",
  "text": "Привет",
  "reply_to_id": null,
  "attachment_ids": ["..."]
}
```

Ограничения: текст ≤ 10 000; вложения ≤ 10; проверка членства; нельзя отправлять в `saved` другого пользователя. Каждый `attachment_id` должен быть: загружен этим пользователем, в статусе complete, ещё не привязан к другому сообщению; иначе `403/409`. После привязки резерв квоты переходит в `used`, `attachment.linked_at` заполняется. Редактирование — только автор; удаление — автор или владелец группового чата (модерация). **Admin не редактирует/удаляет чужие сообщения через API** — только через эксплуатационный доступ к серверу, вне UI. Для `save`/`forward` проверяется доступ к исходному сообщению и целевому чату; сохранять можно только то, что пользователь видит. `forward` принимает `client_msg_id`/`Idempotency-Key`, чтобы retry не создавал дубль.

## 8. Файлы

| Метод | Путь | Назначение |
|---|---|---|
| POST | `/uploads` | начать, резерв; лимит Q+E, force cleanup |
| PUT | `/uploads/{id}` | чанк (Content-Range) |
| HEAD | `/uploads/{id}` | прогресс/докачка |
| POST | `/uploads/{id}/complete` | SHA-256, завершить |
| DELETE | `/uploads/{id}` | отменить |
| GET | `/files/{id}` | скачать (Range) |
| GET | `/files/{id}/thumbnail` | превью |
| GET | `/saved` | список «Избранного» (сообщения и файлы) |
| POST | `/messages/{id}/save` | в «Избранное» (идемпотентно; текст и/или вложение; не protected) |
| DELETE | `/saved/{id}` | убрать из «Избранного» (не protected) |

Начало:

```json
{
  "filename": "report.pdf",
  "size": 104857600,
  "sha256": "…",
  "mime": "application/pdf"
}
```

Ответ:

```json
{
  "upload_id": "...",
  "chunk_size": 4194304,
  "expires_at": "...",
  "reserved_bytes": 104857600
}
```

`507` — `QUOTA_EXCEEDED`/`DISK_FULL`; `413` — слишком большой; `422` — неверный hash/MIME; `503 CLEANUP_IN_PROGRESS` + `Retry-After` — идёт очистка. При `used + size > Q + E` сервер сначала удаляет самые старые blob'ы; защищённых типов вложений нет, поэтому «Избранное» и файлы заданий (`task`/`task_source`) могут быть удалены. Запись за `declared_size` отклоняется; filename санитизируется для `Content-Disposition` (CR/LF/кавычки/Unicode).

Скачивание: `Range`, `ETag` (sha256), `Content-Disposition` с RFC 5987; `410` для tombstone. **ID файла — `attachment_id`; `blob_id`/путь не публикуются.** ACL — объединение активных `attachment_refs`: пользователь имеет доступ, если состоит в чате сообщения, владеет `saved`-ссылкой или участвует в задании (`task`/`task_source`). ACL проверяется на attachment, не на blob; один blob может иметь несколько refs с разными правами. `save`/`forward` не расширяют права: нельзя сохранить/переслать то, чего не видишь.

`task`/`task_source` refs — только ACL: они **не защищают** blob от очистки. В v2.1 `Attachment.protected` всегда `false`, а `StorageUsage.protected_bytes`/`protected` всегда `0`; годовая очистка истории также отзывает message-refs, после чего вложения становятся кандидатами на удаление (если их не удерживает другая ссылка).

## 9. Задания

| Метод | Путь | Кто |
|---|---|---|
| GET | `/tasks?role=assignee\|creator\|all&status=&priority=&overdue=` | доступные; `all` — только admin |
| POST | `/tasks` | manager/admin |
| GET | `/tasks/{id}` | участник/исполнитель/admin |
| PATCH | `/tasks/{id}` | creator/admin |
| POST | `/tasks/{id}/status` | assignee/creator/admin |
| POST | `/tasks/{id}/cancel` | creator/admin |
| POST | `/tasks/{id}/reopen` | creator/admin |

Создание:

```json
{
  "chat_id": "...",
  "source_message_id": "...",
  "assignee_id": "...",
  "title": "Подготовить отчёт",
  "description": "...",
  "priority": "deadline",
  "due_date": "2026-11-30",
  "attachment_ids": []
}
```

`chat_id` обязателен: карточка задания должна где-то жить. При создании из профиля/кнопки «+» клиент сначала открывает/создаёт direct-чат с исполнителем (идемпотентно), затем отправляет задание. Сервер проверяет, что creator — участник `chat_id`.

Валидация:

- `priority=normal` → `due_date=null`;
- `deadline` → дата обязательна, не в прошлом;
- `urgent` → `due_date=null`;
- assignee берётся из контекста (нажатый пользователь/автор сообщения), не выбирается в форме; в direct допустим собеседник или сам создатель, в группе — автор `source_message_id`, в `saved` — сам создатель; может быть offline; disabled — нельзя;
- создатель manager/admin;
- title не пуст.

Ответ: `{ task, message, seq }`. Ошибки: `403`, `422`, `409`.

## 10. WebSocket

`GET /api/v1/ws` (Upgrade), заголовок `Authorization: Bearer ...`.

Server → client:

```json
{ "type": "hello", "seq": 12345, "server_epoch": "4f2c…", "server_time": "...", "protocol": 2 }
{ "type": "event", "seq": 12346, "event_type": "message.created", "data": { ... } }
{ "type": "pong", "ts": "..." }
```

Client → server:

```json
{ "type": "ping", "ts": "..." }
{ "type": "subscribe", "since_seq": 12345 }
```

- Heartbeat 30 с; нет pong 90 с — reconnect с backoff (1, 2, 5, 10, 30 с).
- После reconnect — `/sync` с `last_seq`, затем WS.
- Один пользователь — несколько устройств; события во все; read state общий.
- Backpressure: если клиент не читает, сервер закрывает соединение; клиент догоняет через sync.
- При истечении access-токена сервер закрывает WS с `4401`; клиент обновляет токен и переподключается.
- При `revoke-sessions`/disable/смене пароля все WS пользователя закрываются (`4403`), refresh-токены отзываются. Отозванный токен не должен получать события «до истечения».

## 11. Права

Проверка на сервере для каждого запроса:

- пользователь активен, сессия не отозвана;
- чат: членство; `saved`: только владелец;
- сообщение/файл: доступ через чат или «Избранное»;
- задание: creator/assignee/admin или участник чата, где опубликована карточка (v1);
- админ-эндпоинты: `role=admin`;
- создание задания: `manager|admin`;
- изменение чужого задания: `admin` или creator;
- смена статуса: assignee/creator/admin; manager — только если он creator/assignee;
- админское удаление вложения через legacy endpoint `/admin/protected/{id}/remove` (запланировано); в v2.1 защищённых классов нет, аудит — через `admin.*`/`file.deleted`;
- admin видит задание целиком, но цитата/вложения исходного сообщения из чужого чата не раскрываются: только task-вложения и метаданные; иначе admin обходит запрет на чтение чужих чатов.

Никаких «UI скрыл — значит нельзя». Тесты на IDOR обязательны.

## 12. Discovery и TLS

- mDNS: `_lanchat._tcp.local`, TXT: `v=1`, `name`, `port`, `fp=<sha256>`, `path=/api/v1`.
- Ручной: `host:port` + fingerprint (показывается на сервере/админе).
- QR: `lanchat://host:port?fp=<fingerprint>&pair=<one-time-token>&v=2`; пароль не входит, TTL 10 мин.
- Сертификат: RSA-2048/SHA-256, SAN: DNS-имя, все IP, mDNS-имя; TLS 1.2+.
- Пейринг: QR pin'ит **leaf SHA-256**; CA доступен по `ca_url` для импорта/долгосрочного доверия. Pin leaf ломается при ротации сертификата — нужен re-pair или переход на CA-pin. Для mDNS fingerprint нужно подтвердить вручную/QR, иначе TOFU-MITM.
- Ротация сертификата: перекрытие, новый fingerprint в QR; старые клиенты — re-pair. При компрометации CA — новый CA и re-pair всех.
- Bootstrap-токен: TTL 15–30 мин, одноразовый, привязан к первому успешному запросу; после создания админа инвалидируется. Пароль — минимум 10–12 символов, rate limit, lockout; MFA — вне v1.

## 13. Совместимость

- `protocol` integer; сервер поддерживает N и N-1 минорные версии.
- Старый клиент при несовместимости получает `426 VERSION_UNSUPPORTED`; обновление — `GET /client/update?platform=&version=` (ответ `ClientUpdate`; `204` — манифеста нет; `422` — неизвестная платформа). Файл — `GET|HEAD /client/update/file/{platform}` (`application/octet-stream`, `Range`, `X-Checksum-Sha256`, `404` если файла нет). Endpoint публичный.
- Ежегодная очистка текстовой истории: 1 января 00:00 локального времени сервера в каждом чате остаются 10 последних сообщений. Клиент получает `history.pruned` (`chat_id`, `count`, `year`) в `/sync`/WS и перезапрашивает историю; строки заданий и `task_events` сохраняются, старые карточки-сообщения могут быть удалены. Пропуск года идемпотентен.
- Новые поля — аддитивно; клиент игнорирует неизвестные.
- Ломающие изменения — только с новой версией пути/заголовком и миграцией.
- `GET /snapshot?message_limit_per_chat=` — граница полной синхронизации; события после `snapshot_seq` догоняются через `/sync`.
- Тестовые векторы/фикстуры — в `tests/fixtures/`, общие для desktop/Android/server.

## 14. Открытые вопросы контракта

- Формат текста: plain text или ограниченный Markdown? (рекомендуется plain + ссылки, без HTML)
- Реакции/треды — вне v1.
- Presence: кто видит (все/контакты/чаты)?
- История группы для нового участника: видна или с момента входа?
- Несколько исполнителей задания — v2.
- Ответ на сообщение: цитата или отдельный thread? (v1 — цитата)
- Пагинация по `seq` или `created_at`? (рекомендуется `seq` для sync, `before_id` для истории)
- Формат ошибок валидации: список полей.

Всё выше — предмет review W1 до реализации.

## 15. Текущее состояние реализации

- **Реализовано в server:** `/health`, `/server/info`, `/server/ca`, `GET /client/update` и `GET|HEAD /client/update/file/{platform}`, bootstrap/login/refresh/logout, QR-pairing, `/me` (RDP opt-in), `/me/sessions`, `/users`, admin users (create/patch/reset/revoke/disable/enable/sessions/support/status), admin storage Q/E/C + usage + cleanup + audit, chats (list/create/get), messages (history/send/edit/delete/read), personal pins, saved items/files, uploads/files (chunked, Range/ETag, cleanup Q+E), tasks (create/list/get/update/status/cancel/reopen, card), annual history prune + `history.pruned`, `/sync`, `/snapshot`, `/ws`.
- **Пока не реализовано (`x-implemented: false`):** `PATCH /chats/{id}`, `/chats/{id}/members` (add/remove), `/chats/{id}/search`, `/messages/{id}/forward`, `GET /users/{id}`, `GET /admin/users/{id}`, `/admin/protected/{id}/remove`; presence/typing события.
- **Расхождение статусов:** `POST /admin/users/{id}/disable` и `/enable` фактически отвечают `200 {user}` (не `204`); `revoke-sessions` — `204`, `rdp-audit` — `204`.

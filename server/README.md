# LanChat Server

Фундамент сервера LAN-мессенджера: конфигурация, SQLite-схема v1, bootstrap
первого администратора, аутентификация, административные пользователи,
настройки хранилища (Q/E/C), аудит и health/info endpoints.

Текущий этап **не реализует** чат, сообщения, файлы, задания, WebSocket,
очистку по расписанию и TLS. Таблицы этих сущностей уже созданы миграцией,
чтобы следующие этапы не ломали схему.

## Требования

- Go 1.27.
- Linux (SQLite-файл и `statfs` для статистики диска).
- Зависимости: `modernc.org/sqlite` (pure Go, без CGO) и
  `golang.org/x/crypto/argon2`.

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
`CONFLICT`, `PASSWORD_CHANGE_REQUIRED`, `METHOD_NOT_ALLOWED`,
`PAYLOAD_TOO_LARGE`, `INTERNAL`. Добавлены security headers
(`X-Content-Type-Options`, `X-Frame-Options`, CSP, `Cache-Control: no-store`).
CORS не включён.

## Данные и миграции

```
<LANCHAT_DATA_DIR>/
└── lanchat.db          # SQLite, WAL, synchronous=FULL, busy_timeout=5000,
                        # foreign_keys=ON
```

Схема v1 создаётся встроенными миграциями при старте:
`schema_migrations`, `users`, `sessions`, `devices`, `pairing_tokens`,
`settings`, `audit_log`, `chats`, `chat_members`, `messages`, `events`,
`blobs`, `attachments`, `attachment_refs`, `saved_items`, `chat_pins`,
`tasks`, `task_events`, `upload_sessions`, `cleanup_runs`.

У `users` уже есть `rdp_host`, `rdp_port`, `rdp_enabled`, `hostname`,
`last_ip`. У `settings` — Q/E/C и `server_epoch`. `saved_items` намеренно не
имеет признака `protected`; `chat_pins` и `pairing_tokens` созданы для
следующих этапов.

Сервер рассчитан на один процесс (SQLite — один писатель). Не запускайте две
копии на одном файле БД. Для backup нужен `sqlite3 .backup` и копирование
blob'ов — это следующий этап.

## Тесты

```bash
cd server
go test ./...
```

Покрыты: миграции/прагмы/обязательные таблицы, конфиг, Argon2id, health,
server info, bootstrap (включая сгенерированный токен и повтор 409), login,
me, refresh-ротация, logout, must_change_password, создание/список/патч
пользователей, валидация Q/E/C, usage, аудит и JSON-ошибки 404/405.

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
- Нет чатов, сообщений, событий `/sync`, WebSocket, файлов/загрузок, заданий,
  закреплений, «Избранного» и RDP-запуска (схема готова, API — позже).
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

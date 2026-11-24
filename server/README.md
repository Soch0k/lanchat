# LanChat Server

Сервер LAN-мессенджера: конфигурация, SQLite-схема, bootstrap первого
администратора, аутентификация, административные пользователи, настройки
хранилища (Q/E/C), аудит, health/info endpoints, текстовые чаты 1:1/группы,
«Избранное», сообщения, прочтения, персональные закрепления, задания
(поручения) с карточкой в чате, RDP support/audit, журнал событий `/sync`,
snapshot и realtime WebSocket, локальный TLS CA с HTTPS и QR-пейринг Android,
файлы (chunked upload, скачивание с Range/ETag, «Избранное»), публичная
раздача обновлений клиентов, retention-очистка Q+E/00:00/disk pressure и
ежегодная очистка текстовой истории (10 последних сообщений на чат).

Текущий этап **не реализует** mDNS, запуск RDP-клиента на сервере (сервер
только хранит opt-in и пишет аудит), планировщик уведомлений о сроках задач и
генерацию превью (thumbnail endpoint отвечает `404`, пока превью нет).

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
# HTTP:  :8080 (dev)
# HTTPS: :8443 (TLS auto, локальный CA)
# данные: ./data, сертификаты: ./data/tls
```

Пример с явными настройками:

```bash
LANCHAT_HTTP_ADDR=:8080 \
LANCHAT_HTTPS_ADDR=:8443 \
LANCHAT_TLS=on \
LANCHAT_PUBLIC_HOST=lanchat.office.local \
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
инвалидируется после успешного bootstrap. Дополнительно он истекает через
`LANCHAT_BOOTSTRAP_TTL` (по умолчанию **30 минут**) с момента старта: после TTL
запрос с правильным токеном возвращает `401 BOOTSTRAP_EXPIRED`, а неправильный
— по-прежнему `401 AUTH_INVALID`. После истечения токена для получения нового
нужен перезапуск сервера (пока администратора нет). `LANCHAT_BOOTSTRAP_TTL=0`
отключает истечение (не рекомендуется в эксплуатации). Если задан
`LANCHAT_BOOTSTRAP_TOKEN`,
используется он (значение не печатается). После создания администратора
bootstrap автоматически отключается; повторный запрос возвращает `409 CONFLICT`.

## Переменные окружения

| Переменная | По умолчанию | Назначение |
|---|---|---|
| `LANCHAT_HTTP_ADDR` | `:8080` | Адрес HTTP-сервера (dev; работает одновременно с HTTPS) |
| `LANCHAT_HTTPS_ADDR` | `:8443` | Адрес HTTPS-сервера |
| `LANCHAT_TLS` | `auto` | `auto` — включить TLS, при ошибке продолжить по HTTP; `on` — TLS обязателен; `off` — только HTTP |
| `LANCHAT_TLS_DIR` | `<data>/tls` | Каталог `ca.crt`, `ca.key`, `server.crt`, `server.key` |
| `LANCHAT_PUBLIC_HOST` | — | Хост для QR/`ca_url` (например, `lanchat.office.local`); иначе берётся Host запроса |
| `LANCHAT_TLS_HOSTS` | — | Дополнительные DNS/IP через запятую для SAN сертификата |
| `LANCHAT_PAIRING_TTL` | `10m` | TTL pairing-токена (60s–600s) |
| `LANCHAT_DATA_DIR` | `./data` | Каталог БД, TLS, blob'ов и временных загрузок |
| `LANCHAT_UPDATE_DIR` | `<data>/updates` | `manifest.json` и файлы обновлений клиентов для публичного `/api/v1/client/update` |
| `LANCHAT_SERVER_NAME` | `LanChat` | Имя сервера в `/server/info` и login |
| `LANCHAT_BOOTSTRAP_TOKEN` | — | Одноразовый токен первого админа; если не задан, генерируется |
| `LANCHAT_BOOTSTRAP_TTL` | `30m` | Срок жизни bootstrap-токена; `0` — без истечения |
| `LANCHAT_LOGIN_RATE_LIMIT` | `10` | Неудачных входов на IP/логин за минуту до lockout; `0` — выключено |
| `LANCHAT_LOGIN_LOCKOUT` | `15m` | Длительность login-lockout; `0` — блокировка только на окно 1 минута |
| `LANCHAT_MESSAGE_RATE_LIMIT` | `30` | Сообщений в минуту на пользователя; `0` — выключено |
| `LANCHAT_UPLOAD_RATE_LIMIT` | `10` | Новых загрузок в минуту на пользователя; `0` — выключено |
| `LANCHAT_ADMIN_RATE_LIMIT` | `60` | Admin-запросов в минуту на администратора; `0` — выключено |
| `LANCHAT_AUDIT_RETENTION_DAYS` | `365` | Хранить audit_log, дней; `0` — не удалять |
| `LANCHAT_TIMEZONE` | `Local` | IANA-зона (`Europe/Moscow`, `UTC`, …) |

HTTP-порт оставлен для разработки и диагностики. В эксплуатации закрывайте его
firewall'ом или слушайте только на loopback (`LANCHAT_HTTP_ADDR=127.0.0.1:8080`):
пароли, токены и pairing по HTTP не защищены. Прокси и `X-Forwarded-*` не
поддерживаются — HTTPS должен терминироваться самим сервером, иначе pairing
вернёт `409 TLS_DISABLED`.

## TLS и локальный CA

При `LANCHAT_TLS=auto` (по умолчанию) сервер при старте создаёт локальный CA и
подписанный им TLS-сертификат; при `on` ошибка генерации/занятый порт останавливает
запуск, при `off` HTTPS не поднимается.

В `<LANCHAT_TLS_DIR>` лежат:

```
ca.crt       # самоподписанный CA, PEM, 10 лет
ca.key       # ключ CA, 0600, не передавайте его клиентам
server.crt   # TLS-сертификат, PEM, 1 год, TLS 1.2+
server.key   # ключ сервера, 0600
```

CA — RSA-2048/SHA-256, сертификат — RSA-2048/SHA-256. SAN сертификата:
`localhost`, hostname машины, все IP интерфейсов, `lanchat.local`,
`LANCHAT_PUBLIC_HOST` и `LANCHAT_TLS_HOSTS`. При следующем запуске сертификаты
переиспользуются, если CA валиден, а сертификат сервера подписан этим CA, не
истёк и покрывает весь текущий набор хостов; иначе серверный сертификат (а при
повреждении CA — и CA) перегенерируется. Если изменился IP/hostname и появился
новый SAN, сертификат перевыпускается, поэтому fingerprint листового
сертификата может измениться.

Проверка через `curl` (CA можно взять из `<LANCHAT_TLS_DIR>/ca.crt` или скачать
один раз с `-k`, сверив fingerprint с логом/экраном сервера):

```bash
curl -k https://192.168.1.5:8443/api/v1/server/ca -o lanchat-ca.crt
curl --cacert lanchat-ca.crt https://192.168.1.5:8443/api/v1/server/info

# SHA-256 fingerprint листового сертификата (hex)
curl -k -sS https://192.168.1.5:8443/api/v1/server/info | jq -r .tls.fingerprint_sha256
```

`/api/v1/server/info` и блок `server` в ответе login содержат:

```json
{
  "tls": {
    "enabled": true,
    "fingerprint_sha256": "…64 hex…",
    "https_port": 8443,
    "ca_url": "https://192.168.1.5:8443/api/v1/server/ca"
  },
  "fingerprint": "…",
  "tls_fingerprint": "…"
}
```

`fingerprint` и `tls_fingerprint` — совместимые алиасы `tls.fingerprint_sha256`
(оба равны SHA-256 листового сертификата, не CA). `ca_url` строится из
`LANCHAT_PUBLIC_HOST` или Host текущего запроса и всегда использует HTTPS-порт.

### Импорт CA в desktop

- Linux (системное хранилище):
  `sudo cp lanchat-ca.crt /usr/local/share/ca-certificates/lanchat-ca.crt && sudo update-ca-certificates`.
- Windows (текущий пользователь):
  `certutil -addstore -user Root lanchat-ca.crt`.
- Android: `Settings → Security → Encryption & credentials → Install a certificate → CA certificate`
  либо доверять сертификату только внутри приложения через network security config.
- Приложение может не импортировать CA глобально, а запинить
  `fingerprint_sha256` из `/server/info`/QR на время пейринга, затем скачать
  `ca.crt` по `ca_url` и доверять уже CA.

Не добавляйте `ca.key` в клиентские сборки и резервные копии, доступные
пользователям.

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
    "app_version": "0.3.0"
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

### Защита входа от перебора

Неудачные попытки входа считаются in-memory отдельно по IP и по
нормализованному логину: `LANCHAT_LOGIN_RATE_LIMIT` (по умолчанию 10) за
скользящее окно 1 минута. Достигший лимита ключ блокируется на
`LANCHAT_LOGIN_LOCKOUT` (по умолчанию 15 минут). Успешный вход сбрасывает оба
ключа. Пока ключ заблокирован, сервер отвечает:

```json
{
  "code": "RATE_LIMITED",
  "message": "Слишком много неудачных попыток входа. Повторите позже",
  "request_id": "…"
}
```

с `429 Too Many Requests` и заголовком `Retry-After` в секундах. Проверка
выполняется до поиска пользователя; известный, неизвестный и отключённый логин
дают одинаковые `401 AUTH_INVALID` / `429 RATE_LIMITED` без раскрытия
существования и статуса учётной записи. Неудачные попытки по-прежнему пишутся в
аудит как `auth.login_failed`. Лимитер хранится в памяти процесса (сбрасывается
при рестарте) и использует `RemoteAddr`: `X-Forwarded-For` не учитывается, так
как прокси не поддерживаются. Старые записи limiter'а периодически вычищаются,
число ключей ограничено.

### Лимиты запросов

Помимо входа, действуют простые per-user token bucket лимиты с непрерывным
пополнением: отправка сообщений — `LANCHAT_MESSAGE_RATE_LIMIT` (30/мин),
старт загрузок — `LANCHAT_UPLOAD_RATE_LIMIT` (10/мин), вызовы
`/api/v1/admin/*` — `LANCHAT_ADMIN_RATE_LIMIT` (60/мин). При превышении —
`429 RATE_LIMITED` и `Retry-After`. Лимит сообщений применяется к каждому
`POST /chats/{id}/messages` (включая идемпотентный повтор), лимит загрузок — к
`POST /uploads` (чанки и `complete` не лимитируются). Лимиты не меняют
функциональность чатов/файлов, только частоту новых запросов; `0` отключает
соответствующий лимит.

Временный пароль (`must_change_password=true`) разрешает только `GET /me`,
`POST /me/password` и выход; остальные endpoint'ы отвечают
`403 PASSWORD_CHANGE_REQUIRED`.

```bash
curl -sS -i -X POST http://127.0.0.1:8080/api/v1/me/password \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"current_password":"<временный>","new_password":"<новый пароль>"}'
```

## QR-пейринг Android

Сценарий: сотрудник вошёл в desktop, открыл «Подключить Android», сервер выдал
одноразовый токен и QR. Пароль в QR не попадает. Android обменивает токен на
обычную сессию (access + refresh) и появляется в списке устройств. Пейринг
доступен **только по HTTPS**: при `LANCHAT_TLS=off` или запросе на HTTP-порт
`/auth/pairing/start` и `/auth/pairing/redeem` отвечают `409 TLS_DISABLED`.

```bash
# 1. Desktop: начать пейринг (Bearer access-токен сотрудника).
PAIRING=$(curl -sS -X POST https://192.168.1.5:8443/api/v1/auth/pairing/start \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{
    "device_name": "Pixel 8",
    "ttl_seconds": 600,
    "server_url": "https://192.168.1.5:8443"
  }')

PAIR_TOKEN=$(printf '%s' "$PAIRING" | jq -r .pairing_token)
printf '%s' "$PAIRING" | jq -r .qr_payload
```

Ответ `201` (`PairingStart`):

```json
{
  "pairing_id": "…",
  "pairing_token": "…",
  "expires_at": "2026-11-24T10:10:00.000000Z",
  "qr_payload": "lanchat://192.168.1.5:8443?fp=<leaf sha256>&pair=<token>&v=2&uid=<user_id>",
  "user_id": "…",
  "server_fingerprint": "<leaf sha256>"
}
```

`ttl_seconds` опционален: 60–600, по умолчанию `LANCHAT_PAIRING_TTL` (10 минут).
`server_url` опционален: его хост попадает в QR; иначе используется
`LANCHAT_PUBLIC_HOST`, иначе Host запроса без порта. QR всегда указывает
HTTPS-порт. В БД хранится только SHA-256 pairing-токена.

```bash
# 2. Android: обменять токен на сессию (публичный endpoint).
curl -sS -X POST https://192.168.1.5:8443/api/v1/auth/pairing/redeem \
  -H 'Content-Type: application/json' \
  -d "{
    \"pairing_token\":\"$PAIR_TOKEN\",
    \"device_name\":\"Pixel 8\",
    \"platform\":\"android\",
    \"app_version\":\"0.3.0\"
  }" > android-login.json

ANDROID_ACCESS=$(jq -r .access_token android-login.json)
curl -sS https://192.168.1.5:8443/api/v1/me \
  -H "Authorization: Bearer $ANDROID_ACCESS"
```

Ответ `200` содержит поля `LoginResponse` (`user`, `server`, `access_token`,
`refresh_token`, `token_type`, `access_expires_in`, `refresh_expires_in`,
`must_change_password`) плюс `device_id` и объект `session`. Токен одноразовый:
повтор — `409 PAIRING_ALREADY_REDEEMED`, истёкший — `410 PAIRING_EXPIRED`,
неизвестный — `400 PAIRING_INVALID`, отключённый пользователь —
`401 AUTH_INVALID`. Успешный redeem создаёт `devices`/`sessions` в одной транзакции
с пометкой `used_at`; audit: `auth.pairing_started`, `auth.pairing_redeemed`.

```bash
# 3. Список устройств/сессий и отзыв (Bearer).
curl -sS https://192.168.1.5:8443/api/v1/me/sessions \
  -H "Authorization: Bearer $ACCESS"

curl -sS -i -X DELETE https://192.168.1.5:8443/api/v1/me/sessions/$SESSION_ID \
  -H "Authorization: Bearer $ACCESS"
# 204 No Content; идемпотентно, отозванный access/refresh больше не работают
```

`items` содержит `id`, `user_id`, `device_id`, `device_name`, `platform`,
`app_version`, `ip_address`, `hostname` (пока `null`), `created_at`,
`last_seen_at`, `expires_at` (срок refresh), `revoked_at`, `revoked_reason` и
`current` для сессии текущего запроса. Чужая/несуществующая сессия при
`DELETE` даёт `404` (не раскрываем существование чужих сессий). Текущую сессию
тоже можно отозвать. Audit отзыва: `auth.session_revoked`.

## Пользователи

```bash
# Краткий справочник активных сотрудников (любой авторизованный)
curl -sS 'http://127.0.0.1:8080/api/v1/users?query=Иван' \
  -H "Authorization: Bearer $ACCESS"

# Список для админа (включая отключённых)
curl -sS 'http://127.0.0.1:8080/api/v1/admin/users?limit=100&offset=0' \
  -H "Authorization: Bearer $ACCESS"

# Создание сотрудника. Если temporary_password не передан, используется
# временный пароль 11111111 (must_change_password=true), который возвращается
# в ответе и требует смены при первом входе.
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

### Сброс пароля, сессии и статус (admin)

Семантические admin-endpoints дополняют `PATCH /admin/users/{id}`:

```bash
# Сброс пароля. temporary_password можно не передавать — сервер сгенерирует
# 16 символов. Пароль возвращается один раз, хранится только Argon2id-хэш.
# Устанавливается must_change_password=1, password_changed_at, отзываются все
# сессии пользователя. 404 — нет пользователя, 409 — попытка сбросить свой
# пароль через админский endpoint, 422 — временный пароль короче 8 символов.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/reset-password" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"temporary_password":"new-temporary-pass"}'
# {"temporary_password":"...","must_change_password":true,"user":{...}};
# audit: admin.password_reset

# Разлогинить везде (идемпотентно, 204). Audit: admin.sessions_revoked.
curl -sS -i -X POST "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/revoke-sessions" \
  -H "Authorization: Bearer $ACCESS"

# Отключить/включить. disable всегда отзывает сессии; повтор идемпотентен.
# Audit: admin.user_disabled / admin.user_enabled.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/disable" \
  -H "Authorization: Bearer $ACCESS"
curl -sS -X POST "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/enable" \
  -H "Authorization: Bearer $ACCESS"

# Сессии/устройства пользователя, включая отозванные (история).
curl -sS "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/sessions" \
  -H "Authorization: Bearer $ACCESS"

# Отозвать одну сессию. Чужая сессия в path другого пользователя даёт 404,
# чтобы нельзя было перебирать чужие session id (IDOR).
curl -sS -i -X DELETE \
  "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/sessions/$SESSION_ID" \
  -H "Authorization: Bearer $ACCESS"
# 204; audit: admin.session_revoked

# Сводка состояния для админ-панели: version, protocol, server_epoch,
# uptime_seconds, started_at, time, db/storage, disk, counts
# users/chats/messages/active_sessions, cleanup last/next/running, TLS
# enabled/fingerprint. Секретов и ключей нет.
curl -sS http://127.0.0.1:8080/api/v1/admin/status \
  -H "Authorization: Bearer $ACCESS"
```

`reset-password` отзывает и текущую сессию администратора, если он попытается
сбросить пароль самому себе, поэтому такой запрос запрещён (`409`); для себя
используйте `POST /me/password`. Отключённый пользователь не может войти и
получает `401` на уже выданные токены.

## RDP support (opt-in)

Сервер не встраивает RDP и не хранит пароли Windows: `admin`-клиент запускает
системный `mstsc`/`xfreerdp`/`remmina`, а сервер хранит адрес и фиксирует
запуск. `rdp_enabled` — пользовательский opt-in (по умолчанию `false`).
Пользователь меняет только `rdp_host`, `rdp_port`, `rdp_enabled`, `hostname`
через `PATCH /me`; роль и статус этим endpoint'ом изменить нельзя.

```bash
# Пользователь разрешает RDP и указывает адрес своей машины.
curl -sS -X PATCH http://127.0.0.1:8080/api/v1/me \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{
    "rdp_host": "192.168.1.50",
    "rdp_port": 3389,
    "rdp_enabled": true,
    "hostname": "DESKTOP-01"
  }'
# Audit: user.rdp_updated. rdp_enabled=true требует непустой rdp_host.

# Admin смотрит support-карточку: host/port/enabled/hostname/last_ip,
# available = rdp_enabled && rdp_host != "". Пароли не возвращаются.
curl -sS "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/support" \
  -H "Authorization: Bearer $ACCESS"

# Admin фиксирует запуск RDP (204). target_host/target_port должны совпадать
# с настройками пользователя; при opt-out — 409 RDP_DISABLED, без хоста —
# 409 RDP_NOT_CONFIGURED, при расхождении — 422 RDP_TARGET_MISMATCH.
curl -sS -i -X POST "http://127.0.0.1:8080/api/v1/admin/users/$USER_ID/rdp-audit" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"action":"launch","target_host":"192.168.1.50","target_port":3389}'
# Audit: support.rdp_launched (actor, target user, host, port, client).
```

`PATCH /admin/users/{id}` по-прежнему принимает RDP-поля для совместимости и
пишет `admin.user_updated` с блоком `rdp` (old/new). RDP-трафик идёт напрямую
по LAN, не через сервер.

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

## Задания (поручения)

Создавать задания могут только `manager`/`admin`; `employee` получает `403`.
Исполнитель подставляется по контексту: в direct-чате — собеседник, в группе
— автор `source_message_id` (для группы источник обязателен). Offline-исполнитель
допустим, `disabled` — `422 TASK_ASSIGNEE_DISABLED`; несовпадение контекста —
`422 TASK_ASSIGNEE_CONTEXT_MISMATCH`. Создатель обязан быть участником
`chat_id`.

```bash
# normal/urgent запрещают due_date; deadline требует дату не в прошлом.
# company TZ берётся из settings.timezone.
curl -sS -X POST http://127.0.0.1:8080/api/v1/tasks \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -H "Idempotency-Key: task-$(date +%s)-report" \
  -d '{
    "chat_id": "<CHAT_ID>",
    "source_message_id": "<MESSAGE_ID>",
    "assignee_id": "<USER_ID>",
    "title": "Подготовить отчёт",
    "description": "Квартальный отчёт",
    "priority": "deadline",
    "due_date": "2026-12-01",
    "attachment_ids": ["<ATTACHMENT_ID>"]
  }'
# 201 {task, message, seq}; повтор с тем же Idempotency-Key — 200 без дубля.
# В одной транзакции: tasks, task_events(created), карточка messages(kind=task,
# task_id), событие task.created (message.seq = seq карточки/события).
```

Списки: `GET /tasks?role=assignee|creator|all&status=&priority=&overdue=&due_before=&q=&limit=&cursor=`.
`role=assignee` — по умолчанию; `all` — только admin. Сортировка: срочные →
просроченные → ближайший срок → новые. `overdue` вычисляется сервером по
компанийной дате (`due_date < today && status IN (new,in_progress)`).

```bash
curl -sS 'http://127.0.0.1:8080/api/v1/tasks?role=assignee&status=new&overdue=true' \
  -H "Authorization: Bearer $ACCESS"

curl -sS "http://127.0.0.1:8080/api/v1/tasks/$TASK_ID" \
  -H "Authorization: Bearer $ACCESS"
# Доступ: creator/assignee/admin или участник чата карточки. Иначе 403.

# PATCH: title/description/priority/due_date — creator (manager) или admin;
# assignee_id — только admin. Все изменения идут в task_events.
curl -sS -X PATCH "http://127.0.0.1:8080/api/v1/tasks/$TASK_ID" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"title":"Отчёт v2","priority":"urgent","due_date":null}'

# Исполнитель/создатель/admin: new→in_progress, new→done, in_progress→done.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/tasks/$TASK_ID/status" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"status":"in_progress","comment":"начал"}'

# Отмена — creator/admin (done→cancelled запрещён); повтор идемпотентен.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/tasks/$TASK_ID/cancel" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' -d '{"reason":"неактуально"}'

# Переоткрытие done→in_progress — creator/admin.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/tasks/$TASK_ID/reopen" \
  -H "Authorization: Bearer $ACCESS"
```

События `task.created`, `task.updated`, `task.status_changed`, `task.cancelled`,
`task.reopened` пишутся в `events` в той же транзакции и рассылаются через WS
участникам задания, участникам чата и admin; offline-пользователи получают их
через `/sync`, snapshot содержит задачи пользователя (admin — все).

Вложения задания — это вложения карточки (`attachment_ids` при создании, до
10). Они получают `task` ref, а вложения исходного сообщения — `task_source`
ref; эти refs нужны только для ACL (участники задания могут скачать файл) и
**не защищают** blob от retention-очистки. Любое вложение, включая карточку
активного задания и «Избранное», является кандидатом автоочистки. При
`done`/`cancelled` task refs отзываются, при `reopen` — создаются снова.
Редактирование набора вложений через PATCH в v1 не поддерживается.

## Файлы: загрузка, скачивание, «Избранное»

Файл загружается чанками, а квота резервируется на старте. Лимиты по умолчанию:
максимальный файл — **2 ГиБ** (не больше Q), рекомендательный чанк — **4 МиБ**,
TTL сессии — **24 часа**, до **10 вложений** в сообщении. В квоте учитываются
оригиналы; после `complete` резерв остаётся до привязки к сообщению.

```bash
# 1. Начать загрузку. sha256 — 64 hex-символа.
SIZE=$(stat -c%s report.pdf)
SHA=$(sha256sum report.pdf | cut -d' ' -f1)
SESSION=$(curl -sS -X POST http://127.0.0.1:8080/api/v1/uploads \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d "{\"filename\":\"report.pdf\",\"size\":$SIZE,\"sha256\":\"$SHA\",\"mime\":\"application/pdf\"}")
UPLOAD_ID=$(printf '%s' "$SESSION" | jq -r .id)
CHUNK=$(printf '%s' "$SESSION" | jq -r .chunk_size)

# 2. Чанк (для маленького файла — один). Offset должен совпадать с
# X-Upload-Received; повтор уже принятого чанка идемпотентен (204).
curl -sS -i -X PUT "http://127.0.0.1:8080/api/v1/uploads/$UPLOAD_ID" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/octet-stream' \
  -H "Content-Range: bytes 0-$((SIZE-1))/$SIZE" \
  --data-binary @report.pdf

# Прогресс/срок жизни сессии.
curl -sS -I "http://127.0.0.1:8080/api/v1/uploads/$UPLOAD_ID" \
  -H "Authorization: Bearer $ACCESS"
# X-Upload-Received / X-Upload-Size / X-Upload-Status / X-Upload-Expires-At

# 3. Завершение: проверяются размер, SHA-256 и атомарно создаётся blob.
COMPLETE=$(curl -sS -X POST "http://127.0.0.1:8080/api/v1/uploads/$UPLOAD_ID/complete" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d "{\"sha256\":\"$SHA\"}")
ATTACHMENT_ID=$(printf '%s' "$COMPLETE" | jq -r .attachment.id)
RESERVED_UNTIL=$(printf '%s' "$COMPLETE" | jq -r .reservation_retained_until)

# 4. Привязать к сообщению (можно без text, только attachment_ids).
# Резерв переходит в used; чужое/уже привязанное вложение — 422.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/chats/$CHAT_ID/messages" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d "{\"client_msg_id\":\"$(uuidgen)\",\"attachment_ids\":[\"$ATTACHMENT_ID\"]}"

# Отмена незавершённой/непривязанной загрузки: удаляет temp и резерв.
curl -sS -i -X DELETE "http://127.0.0.1:8080/api/v1/uploads/$UPLOAD_ID" \
  -H "Authorization: Bearer $ACCESS"
# 204
```

`POST /uploads` проверяет `used + reserved + size > Q + E` и при необходимости
удаляет самые старые незащищённые blob'ы. Если места всё равно нет —
`507 QUOTA_EXCEEDED`; если не хватает диска с учётом резерва
`max(1 ГиБ, 10% тома)` и активных резервов — `507 DISK_FULL`; файл больше
лимита — `413 FILE_TOO_LARGE`. Резервы просроченных сессий освобождаются
каждые 15 минут и при старте.

Скачивание идёт по `attachment_id`, не по blob ID. Доступ проверяется по
активным ссылкам: участник чата, владелец `saved`-ссылки, creator/assignee
активного задания (`task`/`task_source`). Удалённый файл отвечает `410`.

```bash
curl -sS -D headers.txt \
  -H "Authorization: Bearer $ACCESS" \
  "http://127.0.0.1:8080/api/v1/files/$ATTACHMENT_ID" -o report.pdf

# Range: 206, Content-Range, ETag = SHA-256.
curl -sS -i -H "Authorization: Bearer $ACCESS" \
  -H 'Range: bytes=0-1023' \
  "http://127.0.0.1:8080/api/v1/files/$ATTACHMENT_ID" -o part.bin

# Превью: если его нет — 404. HTML/SVG/JS всегда отдаются как attachment.
curl -sS -i -H "Authorization: Bearer $ACCESS" \
  "http://127.0.0.1:8080/api/v1/files/$ATTACHMENT_ID/thumbnail"

# «Избранное»: сохранить сообщение или файл. Это НЕ архив: saved-ссылка
# входит в used, но не в protected и может быть удалена автоочисткой.
curl -sS -X POST "http://127.0.0.1:8080/api/v1/messages/$MESSAGE_ID/save" \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d "{\"attachment_ids\":[\"$ATTACHMENT_ID\"]}"

curl -sS -X POST "http://127.0.0.1:8080/api/v1/files/$ATTACHMENT_ID/save" \
  -H "Authorization: Bearer $ACCESS"

curl -sS "http://127.0.0.1:8080/api/v1/saved?limit=50" \
  -H "Authorization: Bearer $ACCESS"
# В ответе retention_notice и protected=false у каждого элемента.

curl -sS -i -X DELETE "http://127.0.0.1:8080/api/v1/saved/$SAVED_ID" \
  -H "Authorization: Bearer $ACCESS"
# 204; saved ref отзывается, blob удаляется, если других активных refs нет.
```

## Синхронизация и WebSocket

Все изменения чата/сообщения/пина/прочтения/задания пишутся в `events` в той же
транзакции, что и сама операция. `GET /sync` отдаёт только события, доступные
пользователю: события чата — его участникам, события задания — участникам
задания/чата и admin, `chat.pinned`/`chat.unpinned`/`read.updated` — только
владельцу пина/прочтения. Служебное событие `history.pruned` (ежегодная
очистка текста) доставляется участникам соответствующего чата.

```bash
# since_seq обязателен. limit 1..500. server_epoch опционален: несовпадение
# (как и слишком старый/будущий since_seq) даёт 409 SNAPSHOT_REQUIRED.
curl -sS 'http://127.0.0.1:8080/api/v1/sync?since_seq=0&limit=500' \
  -H "Authorization: Bearer $ACCESS"

# Полный снапшот: snapshot_seq, server_epoch, чаты, участники, последние
# сообщения и задачи пользователя (admin — все задачи).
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
# HTTPS/WSS (основной режим)
websocat --tls-domain 192.168.1.5 \
  -H "Authorization: Bearer $ACCESS" \
  wss://192.168.1.5:8443/api/v1/ws

# HTTP/WS только для dev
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
закрывается кодом `4401`. При отзыве сессии через `DELETE /me/sessions/{id}`,
admin-revoke одной сессии, `revoke-sessions`, `disable`, сбросе пароля или
logout сервер **сразу** закрывает соответствующие WebSocket-соединения кодом
`4403` (не ожидая следующего heartbeat); при смене собственного пароля текущая
сессия остаётся, остальные закрываются. Медленный потребитель отключается;
клиент догоняет через `/sync`.

С включённым TLS используйте `wss://`; `ws://` на HTTP-порту остаётся только
для dev.

## Хранилище, квота и очистка

Модель v2: `Q = quota_bytes`, `E = daily_extra_quota_bytes`,
`C = cleanup_bytes`. В течение дня загрузки допускаются до `Q + E`;
`quota_effective_today = Q + E`. В **00:00** по IANA-зоне сервера дневная
надбавка сгорает: занятость возвращается к Q, при этом освобождается минимум C,
если used был больше Q. Пропущенная полночь догоняется при старте; повторного
запуска за тот же день нет. `reserved` — незавершённые и ещё не привязанные
загрузки; в плановой очистке он не участвует.

Что удаляется: самые старые **blob'ы** с активными refs и
`protected_ref_count = 0`. Защищённых вложений больше нет:
`protected_ref_count` всегда равен 0, task/task_source refs нужны только для
ACL. «Избранное» (`saved`), вложения карточек активных заданий и вложения
исходных сообщений заданий — обычные кандидаты очистки.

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

# Реальные used/reserved/protected/saved и диск; cleanup_running, last/next.
curl -sS http://127.0.0.1:8080/api/v1/admin/storage/usage \
  -H "Authorization: Bearer $ACCESS"

# Ручная очистка (тот же алгоритм, trigger=manual). 202 + CleanupRun.
curl -sS -X POST http://127.0.0.1:8080/api/v1/admin/storage/cleanup \
  -H "Authorization: Bearer $ACCESS" \
  -H 'Content-Type: application/json' \
  -d '{"reason":"плановая проверка"}'
```

`used_bytes = SUM(blobs.size) WHERE deleted_at IS NULL AND ref_count > 0`;
`saved_bytes` входит в used. `protected_bytes` всегда 0 (поле сохранено для
совместимости API). `reserved_bytes` — сумма `reserved_bytes` сессий
`open`/`complete`; после `complete` резерв сохраняется до привязки вложения
(не более 24 часов). `disk_reserve = max(1 ГиБ, 10% тома)`.

При каждой загрузке проверяется `disk_free - size - disk_reserve - reserved`.
Если свободного места меньше резерва, новые загрузки запрещены. В 00:00 и при
ручном запуске дополнительно выполняется disk-pressure очистка старейших
незащищённых blob'ов. Очистка пишет `cleanup_runs`, отзывает все refs,
tombstone'ит вложения и пишет события `attachment.deleted`/`file.deleted`;
физический файл удаляется, текущие скачивания могут дочитать открытый fd.

Валидация настроек:

- `Q > 0`;
- `E >= 0`, не больше 10 ГиБ;
- `C > 0`, `C <= Q`;
- `Q + E` не переполняет int64 и не превышает 80% объёма диска.

Фоновые задачи запускаются вместе с сервером и останавливаются по SIGTERM:
проверка просроченных сессий каждые 15 минут, catch-up и планировщик 00:00,
retention `audit_log` при старте и раз в 24 часа, ежегодная очистка текстовой
истории 1 января 00:00 (с catch-up при старте).
`max_file_bytes` пока фиксирован (2 ГиБ, дополнительно ограничен Q);
`max_reserved_bytes_per_user`/лимит одновременных загрузок не применяются —
это ограничение текущего этапа.

## Ежегодная очистка текстовой истории

1 января в 00:00 по IANA-зоне сервера (`LANCHAT_TIMEZONE`) в каждом чате
(`direct`, `group`, `saved`) остаются только **10 последних сообщений**;
более старые удаляются из `messages`. Если в чате 10 сообщений или меньше,
ничего не удаляется. Пропущенный запуск догоняется при старте, если за текущий
год очистка ещё не выполнялась.

Запуск идемпотентен: год хранится в `settings.history_pruned_year`, поэтому
повторный старт/планировщик не удаляет сообщения дважды. Перед удалением
отзываются `attachment_refs` удаляемых сообщений, и их blob'ы становятся
кандидатами retention-очистки. Карточки старых заданий удаляются вместе с
сообщениями, но сами `tasks`/`task_events` сохраняются. На каждый затронутый
чат пишется событие `history.pruned` (`data.chat_id`, `data.count`, `data.year`)
и строка в лог сервера.

## Аудит

```bash
curl -sS 'http://127.0.0.1:8080/api/v1/admin/audit?limit=100' \
  -H "Authorization: Bearer $ACCESS"

# Фильтры: action, actor_id, limit, offset
curl -sS 'http://127.0.0.1:8080/api/v1/admin/audit?action=admin.storage_updated' \
  -H "Authorization: Bearer $ACCESS"
```

Пишутся: `bootstrap.completed`, `auth.login`, `auth.login_failed`,
`auth.logout`, `auth.password_changed`, `auth.pairing_started`,
`auth.pairing_redeemed`, `auth.session_revoked`, `admin.user_created`,
`admin.user_updated`, `admin.user_disabled`, `admin.user_enabled`,
`admin.password_reset`, `admin.sessions_revoked`, `admin.session_revoked`,
`admin.storage_updated`, `admin.storage_cleanup`,
`user.rdp_updated`, `support.rdp_launched`. Действия с заданиями пишутся в
`task_events` (created/assigned/reassigned/updated/status_changed/cancelled/
reopened) и в общий `events` для sync.
Пароли, временные пароли, pairing-токены и bearer/refresh-токены в аудит и
логи не попадают.

Retention аудита: фоновый job при старте и далее раз в 24 часа удаляет записи
`audit_log` старше `LANCHAT_AUDIT_RETENTION_DAYS` (по умолчанию 365 дней).
Удаляются все действия старше порога, включая security-события; более свежие
записи не трогаются. `LANCHAT_AUDIT_RETENTION_DAYS=0` отключает очистку
(журнал растёт без ограничения).

## Обновления клиентов

Публичный endpoint не требует Bearer-токена:

```bash
curl -sS 'http://127.0.0.1:8080/api/v1/client/update?platform=windows10&version=0.2.0'
# 200 {"update_available":true,"latest_version":"0.3.0",
#      "download_url":"/api/v1/client/update/file/windows10",
#      "sha256":"…","mandatory":false,"notes":"…"}
# 204 No Content — manifest.json ещё не настроен
```

`platform` — только `windows10`, `windows7`, `linux`, `android`; неизвестная
платформа — `422 VALIDATION`. `version` — текущая версия клиента (необязательна).
`mandatory=true`, если версия ниже `minimum.<platform>`. `download_url` —
относительный путь; файл скачивается без авторизации:

```bash
curl -sS -OJ 'http://127.0.0.1:8080/api/v1/client/update/file/windows10'
```

Файлы и `manifest.json` лежат в `LANCHAT_UPDATE_DIR` (по умолчанию
`<LANCHAT_DATA_DIR>/updates`). Формат:

```json
{
  "latest": {
    "windows10": {"version": "0.3.0", "file": "lanchat-win10.exe", "sha256": "…"},
    "windows7":  {"version": "0.3.0", "file": "lanchat-win7.exe", "sha256": "…"},
    "linux":     {"version": "0.3.0", "file": "lanchat-linux.tar.gz", "sha256": "…"},
    "android":   {"version": "0.3.0", "file": "lanchat.apk", "sha256": "…"}
  },
  "minimum": {"windows10": "0.2.5", "android": {"version": "0.2.0"}},
  "notes": "Критичные исправления"
}
```

`file` — только имя файла в каталоге обновлений: пути, `..` и подкаталоги
отклоняются, сам `manifest.json` через file-endpoint не отдаётся. SHA-256
передаётся в JSON и заголовке `X-Checksum-Sha256`; проверка подписи/хэша —
на клиенте.

## Публичные endpoint'ы

```bash
curl -sS http://127.0.0.1:8080/api/v1/health
curl -sS http://127.0.0.1:8080/api/v1/server/info
curl -sS 'http://127.0.0.1:8080/api/v1/client/update?platform=linux&version=0.2.0'
curl -sS --cacert lanchat-ca.crt https://192.168.1.5:8443/api/v1/server/ca -o ca.crt
```

`/health` не отдаёт данных. `/server/info` содержит `name`, `version`,
`protocol`, `server_epoch`, `timezone`, `quota`
(`quota_bytes`, `daily_extra_quota_bytes`, `cleanup_bytes`,
`quota_effective_today`) и блок `tls` (`enabled`, `fingerprint_sha256`,
`https_port`, `ca_url`) плюс алиасы `fingerprint`/`tls_fingerprint`.
`/server/ca` отдаёт CA в PEM (`application/x-pem-file`) для импорта в desktop;
при `TLS=off` — `409 TLS_DISABLED`.

## API

| Метод | Путь | Доступ |
|---|---|---|
| GET | `/api/v1/health` | публичный |
| GET | `/api/v1/server/info` | публичный |
| GET | `/api/v1/server/ca` | публичный (PEM; HTTPS) |
| GET | `/api/v1/client/update` | публичный (manifest) |
| GET/HEAD | `/api/v1/client/update/file/{platform}` | публичный (файл обновления) |
| POST | `/api/v1/setup/bootstrap` | одноразовый токен |
| POST | `/api/v1/auth/login` | публичный |
| POST | `/api/v1/auth/refresh` | refresh-токен |
| POST | `/api/v1/auth/logout` | Bearer или refresh-токен |
| POST | `/api/v1/auth/pairing/start` | Bearer + HTTPS |
| POST | `/api/v1/auth/pairing/redeem` | публичный + HTTPS |
| GET | `/api/v1/me` | Bearer |
| PATCH | `/api/v1/me` | Bearer (RDP opt-in + hostname) |
| GET | `/api/v1/me/sessions` | Bearer |
| DELETE | `/api/v1/me/sessions/{id}` | Bearer |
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
| POST | `/api/v1/messages/{id}/save` | Bearer (участник) |
| GET | `/api/v1/tasks` | Bearer (свои; `all` — admin) |
| POST | `/api/v1/tasks` | manager/admin |
| GET | `/api/v1/tasks/{id}` | creator/assignee/admin/участник чата |
| PATCH | `/api/v1/tasks/{id}` | creator/admin; reassign — admin |
| POST | `/api/v1/tasks/{id}/status` | assignee/creator/admin |
| POST | `/api/v1/tasks/{id}/cancel` | creator/admin |
| POST | `/api/v1/tasks/{id}/reopen` | creator/admin |
| GET | `/api/v1/saved` | Bearer |
| DELETE | `/api/v1/saved/{id}` | владелец saved |
| POST | `/api/v1/uploads` | Bearer |
| PUT | `/api/v1/uploads/{id}` | владелец сессии |
| HEAD | `/api/v1/uploads/{id}` | владелец сессии |
| DELETE | `/api/v1/uploads/{id}` | владелец сессии |
| POST | `/api/v1/uploads/{id}/complete` | владелец сессии |
| GET/HEAD | `/api/v1/files/{id}` | участник чата / saved owner / task participant |
| GET | `/api/v1/files/{id}/thumbnail` | тот же ACL; 404 без превью |
| POST | `/api/v1/files/{id}/save` | доступ к файлу |
| GET | `/api/v1/sync` | Bearer |
| GET | `/api/v1/snapshot` | Bearer |
| GET | `/api/v1/ws` | Bearer (WebSocket) |
| GET | `/api/v1/admin/users` | admin |
| POST | `/api/v1/admin/users` | admin |
| PATCH | `/api/v1/admin/users/{id}` | admin |
| POST | `/api/v1/admin/users/{id}/reset-password` | admin |
| POST | `/api/v1/admin/users/{id}/revoke-sessions` | admin |
| POST | `/api/v1/admin/users/{id}/disable` | admin |
| POST | `/api/v1/admin/users/{id}/enable` | admin |
| GET | `/api/v1/admin/users/{id}/sessions` | admin |
| DELETE | `/api/v1/admin/users/{id}/sessions/{sessionId}` | admin |
| GET | `/api/v1/admin/status` | admin |
| GET | `/api/v1/admin/users/{id}/support` | admin |
| POST | `/api/v1/admin/users/{id}/rdp-audit` | admin |
| GET | `/api/v1/admin/storage` | admin |
| PUT | `/api/v1/admin/storage` | admin |
| GET | `/api/v1/admin/storage/usage` | admin |
| POST | `/api/v1/admin/storage/cleanup` | admin |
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
Коды: `AUTH_INVALID`, `AUTH_EXPIRED`, `BOOTSTRAP_EXPIRED`, `RATE_LIMITED`,
`FORBIDDEN`, `NOT_FOUND`, `VALIDATION`, `CONFLICT`,
`IDEMPOTENCY_MISMATCH`, `PIN_LIMIT_REACHED`, `SNAPSHOT_REQUIRED`,
`PASSWORD_CHANGE_REQUIRED`, `TLS_DISABLED`, `PAIRING_INVALID`,
`PAIRING_ALREADY_REDEEMED`, `PAIRING_EXPIRED`, `METHOD_NOT_ALLOWED`,
`PAYLOAD_TOO_LARGE`, `FILE_TOO_LARGE`, `CHUNK_TOO_LARGE`, `OFFSET_MISMATCH`,
`UPLOAD_INCOMPLETE`, `UPLOAD_EXPIRED`, `QUOTA_EXCEEDED`, `DISK_FULL`,
`CLEANUP_IN_PROGRESS`, `GONE`, `INTERNAL`, `TASK_ASSIGNEE_DISABLED`,
`TASK_ASSIGNEE_CONTEXT_MISMATCH`, `TASK_PRIORITY_DATE_CONFLICT`,
`TASK_DUE_DATE_IN_PAST`, `TASK_INVALID_TRANSITION`, `RDP_DISABLED`,
`RDP_NOT_CONFIGURED`, `RDP_TARGET_MISMATCH`. Добавлены security headers
(`X-Content-Type-Options`, `X-Frame-Options`, CSP, `Cache-Control: no-store`).
CORS не включён.

## Данные и миграции

```
<LANCHAT_DATA_DIR>/
├── lanchat.db          # SQLite, WAL, synchronous=FULL, busy_timeout=5000,
│                       # foreign_keys=ON
├── blobs/ab/cd/<id>    # оригиналы; путь строится из blob ID, не из имени
├── tmp/uploads/<id>.part # незавершённые загрузки; чистятся по TTL
├── updates/            # manifest.json и файлы обновлений (LANCHAT_UPDATE_DIR)
│                       # по умолчанию; каталог можно вынести наружу
└── tls/                # если LANCHAT_TLS_DIR не переопределён
    ├── ca.crt
    ├── ca.key          # 0600
    ├── server.crt
    └── server.key      # 0600
```

Схема создаётся встроенными миграциями при старте (текущая версия — 5):
`schema_migrations`, `users`, `sessions`, `devices`, `pairing_tokens`,
`settings`, `audit_log`, `chats`, `chat_members`, `messages`, `events`,
`blobs`, `attachments`, `attachment_refs`, `saved_items`, `chat_pins`,
`tasks`, `task_events`, `upload_sessions`, `cleanup_runs`.

Миграция `0002_chat_ws.sql` добавляет `chats.direct_key` (частичный UNIQUE-
индекс для канонического ключа пары), `events.chat_id` с индексами
`(seq)`/`(chat_id, seq)`, `messages.seq` (seq события `message.created`) и
`messages.deleted_by` с индексами `(chat_id, seq)`/`(chat_id, deleted_at)`.
`chat_pins` и `messages` созданы ещё в v1.

Миграция `0003_storage_files.sql` добавляет `upload_sessions.attachment_id`
(связь завершённой загрузки с вложением для освобождения резерва ровно один
раз) и индексы для unlinked-вложений и `saved_items`.

Миграция `0004_tasks_rdp.sql` добавляет `messages.task_id` (карточка задания),
`tasks.cancelled_at`, `idempotency_key` (UNIQUE в рамках creator),
`last_event_seq`/`create_event_seq` и индексы сортировки задач. Существующие
CHECK-инварианты `tasks` (priority ↔ due_date) сохранены. RDP-поля уже были в
`users`; новых секретов/таблиц для RDP нет.

Миграция `0005_unprotected_history_prune.sql` обнуляет legacy
`blobs.protected_ref_count` (защиты вложений больше нет) и добавляет
`settings.history_pruned_year` для идемпотентной ежегодной очистки истории.
Поля `protect_active_tasks`/`task_grace_days`/`task_protection_max_days`
остаются в legacy-схеме и `store.Settings` как deprecated no-op: они не влияют
на retention-очистку.

У `users` уже есть `rdp_host`, `rdp_port`, `rdp_enabled`, `hostname`,
`last_ip`. У `settings` — Q/E/C, `server_epoch` и `history_pruned_year`.
`saved_items` намеренно не имеет признака `protected`; «Избранное» не защищено
от автоочистки. `pairing_tokens` используется pairing API: хранится только
SHA-256 токена, TTL и `used_at`. `blobs`, `attachments`, `attachment_refs`,
`upload_sessions` и `cleanup_runs` обслуживаются storage-сервисом;
`tasks`/`task_events` обслуживаются task API. Refs `task`/`task_source`
создаются для ACL и никогда не увеличивают `protected_ref_count`.

Сервер рассчитан на один процесс (SQLite — один писатель). Не запускайте две
копии на одном файле БД. Для backup нужен `sqlite3 .backup` и копирование
blob'ов — это следующий этап.

## Тесты

```bash
cd server
go test ./...
go vet ./...
go test -race ./...
```

Покрыты: миграции/прагмы/обязательные таблицы и поля v2, конфиг (включая
TLS/host/PAIRING_TTL), Argon2id, health, server info, bootstrap (включая
сгенерированный токен и повтор 409), login, me, refresh-ротация, logout,
must_change_password, создание/список/патч пользователей (включая временный
пароль по умолчанию `11111111`), admin reset-password
(старый/новый пароль, `must_change_password`, отзыв сессий и audit),
revoke-sessions, disable/enable, список/отзыв admin-сессий и IDOR,
`GET /admin/status`, валидация Q/E/C,
usage, аудит и JSON-ошибки 404/405. Для TLS: генерация CA/сертификата,
fingerprint, SAN, переиспользование и перевыпуск, HTTPS-хендшейк через
`tls.Listener` с доверием локальному CA и отказ TLS < 1.2. Для pairing:
start с Bearer, QR payload/host/server_url, redeem, working access/refresh,
повтор 409, истёкший токен 410, неверный токен 400, отключённый пользователь,
`TLS_DISABLED` без HTTPS, список/отзыв сессий и отсутствие секретов в аудите.
Для чатов: идемпотентность direct (включая обратный порядок участников),
видимость чата двумя участниками, IDOR (403 на чужой чат/сообщение/пин),
send/list/sync, идемпотентность `client_msg_id`, edit/delete tombstone,
unread/read, пагинация, лимит 20 пинов и персональность пинов, `/snapshot`,
WebSocket `hello` и broadcast `message.created` через `websocket.Dial` +
`httptest`. Для файлов: чанки/resume/размер, HEAD, hash mismatch и incomplete,
413/507 (файл, диск, квота), pressure-cleanup с удалением «Избранного»,
00:00 cleanup на fake clock, `cleanup_runs`, manual cleanup + аудит,
идемпотентность привязки вложения и save, Range/ETag, ACL и tombstone (410),
освобождение TTL-сессий. Для заданий: создание manager/admin, запрет employee,
контекст исполнителя (direct/группа/source), offline/disabled, priority/due
инварианты и компанийная дата, роли и фильтры списка, сортировка,
overdue, карточка в чате, отсутствие защиты вложений `task`/`task_source`
(ACL-only refs), статусы,
идемпотентность, cancel/reopen, reassign только admin, IDOR, sync-события и
snapshot. Для ежегодной истории: 31.12/01.01, catch-up при старте, пустой чат,
ровно 10 сообщений, все типы чатов, отзыв attachment refs и `history.pruned`.
Для обновлений клиентов: manifest/ответ с mandatory, отсутствие manifest,
неизвестная платформа, безопасное имя файла и скачивание с checksum-заголовком.
Для RDP: opt-in через `PATCH /me`, support-карточка admin,
`user.rdp_updated`, `support.rdp_launched`, проверка target host/port и
`RDP_DISABLED`. `go test -race ./...` также проходит.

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

Откройте в firewall TCP 8443 (или ваш `LANCHAT_HTTPS_ADDR`); TLS-файлы
создаются автоматически в `/var/lib/lanchat/tls`, если `LANCHAT_TLS_DIR` не
задан. Ключи `ca.key`/`server.key` пишутся с правами `0600`; сертификаты
публичные, клиентам CA выдаётся через `/api/v1/server/ca` или копируется
вручную.

## Ограничения текущего этапа

- Нет mDNS/discovery: адрес сервера и `ca_url` берутся из конфига/запроса.
- HTTP-порт (`:8080`) продолжает работать одновременно с HTTPS и не шифрует
  трафик; в эксплуатации закройте его firewall'ом или слушайте на loopback.
- Pairing требует прямого HTTPS до этого процесса: reverse proxy с
  терминированием TLS не поддерживается (`r.TLS` пустой → `TLS_DISABLED`).
- Нет rate limit для pairing start/redeem, ограничения числа Android-устройств
  (в OpenAPI упоминается default 5) и очистки просроченных `pairing_tokens`.
- Fingerprint в info/QR — листовой сертификат. При смене IP/hostname или
  ежегодном перевыпуске он меняется; для долгого доверия импортируйте CA.
- На томе меньше ~17 ГиБ значения Q/E по умолчанию (10+3 ГиБ) не пройдут
  проверку `Q + E ≤ 80%`: уменьшите квоту через `PUT /admin/storage`.
- Задания: один исполнитель, нет комментариев/треда, чек-листов, повторяющихся
  задач и планировщика уведомлений «скоро срок»/«просрочено». Набор вложений
  задания нельзя изменить после создания. Вложения заданий не защищены от
  автоочистки (ACL-only refs). RDP-запуск выполняет клиент; сервер
  не проксирует трафик и не хранит пароли.
- Нет управления участниками группы (`POST/DELETE /chats/{id}/members`),
  переименования чата, поиска и forward.
- Нет admin-override удаления чужих сообщений через API.
- Закрепления не имеют ручной сортировки: положение вычисляется как
  newest-first (`position: 1` у последнего пина).
- Журнал `events` не чистится и не сжимается; `SNAPSHOT_REQUIRED` по возрасту
  появится вместе с retention.
- WebSocket hub хранится в памяти процесса: при рестарте соединения рвутся,
  клиенты переподключаются и догоняют через `/sync`. Несколько экземпляров
  сервера на одной БД не поддерживаются.
- Нет rate limit на отправку сообщений, `/sync`, upload и download.
- Нет rate limit/lockout логина и очистки просроченных сессий; для LAN-пилота
  это нужно добавить до эксплуатации.
- Нет Idempotency-Key для старта загрузки/`complete`/save; идемпотентность
  гарантируется для повторного чанка, `client_msg_id`, save и `complete` по
  состоянию сессии.
- `max_file_bytes` фиксирован (2 ГиБ, не больше Q); нет admin-настройки
  лимита файла, `max_reserved_bytes_per_user` и лимита 3 одновременных
  загрузок. `POST /admin/storage/cleanup` не поддерживает `dry_run`.
- Превью не генерируются: `/files/{id}/thumbnail` всегда `404` (после ACL).
- «Избранное» может быть удалено автоочисткой; `GET /saved` возвращает
  `retention_notice`, `protected=false` и tombstone вложения.
- `server_epoch` создаётся один раз; процедура restore/инкремента epoch ещё не
  реализована.
- Приложение не поддерживает прокси и `X-Forwarded-For`: IP берётся из
  `RemoteAddr`.
- Нет автоматической ротации/перевыпуска сертификата по расписанию: сервер
  проверяет и перевыпускает его при старте.
- Backup, шифрование диска, мониторинг и защита `ca.key` — зона эксплуатации;
  backup должен копировать `blobs/` вместе с БД.

## Безопасность

- Argon2id: 19 MiB, t=2, p=1, соль 16 байт, ключ 32 байта (OWASP baseline).
- Opaque access/refresh токены: 256/384 бит энтропии, в БД только SHA-256.
- Access — 15 минут, refresh — 30 дней с ротацией; logout/disable отзывают
  сессии.
- Пароль минимум 10 символов; временные пароли администратора — минимум 8
  (по умолчанию `11111111`) и всегда требуют смены; сгенерированные reset-пароли
  содержат 16 символов без неоднозначных символов.
- Pairing-токен: 256 бит энтропии, в БД только SHA-256, TTL 60–600 секунд,
  одноразовый, создаётся только по Bearer и передаётся только по HTTPS. В QR
  нет пароля и refresh-токена.
- TLS 1.2+ (TLS 1.3 при поддержке клиента), RSA-2048/SHA-256; ключи `ca.key` и
  `server.key` — `0600`. Компрометация `ca.key` позволяет выпускать
  доверенные сертификаты — храните его как секрет.
- SQL только через параметры; JSON-лимит 1 МиБ; security headers; request id.
- Файлы: имя санитизируется (CR/LF/NUL/пути запрещены), путь и blob ID не
  отдаются клиенту, `Content-Disposition: attachment`, HTML/SVG/JS отдаются
  как `application/octet-stream`. ACL проверяется по активным refs; правила
  «свой загрузил» недостаточно для чужого сообщения.
- Bootstrap-токен печатается в stdout один раз — это осознанное исключение,
  необходимое для первичной настройки. Не сохраняйте вывод в общий лог.

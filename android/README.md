# LanChat Android (W8)

Android-клиент LanChat: Kotlin + Jetpack Compose, minSdk 29 (Android 10), targetSdk 36,
JDK 21. Без Google Play Services, Firebase и FCM. UI только на русском, биометрии нет.

**Статус:** поверх скелета добавлены Room-кэш, синхронизация `/snapshot` + `/sync`,
offline-outbox, реальный список чатов, лента сообщений, отправка/прочтение, новый
direct-чат из справочника, персональные закрепления, refresh-токены с single-flight
обновлением, файлы/вложения через SAF (загрузка чанками, скачивание, share,
«Избранное»), задания (списки, фильтры, создание из чата/сотрудника, карточки,
статусы/отмена/переоткрытие, кэш и уведомления), обязательная смена временного
пароля и проверка обновлений APK. Проверены `:app:testDebugUnitTest` и
`:app:assembleDebug` на временном JDK 21 + Android SDK 36. Проверок на реальном
устройстве/эмуляторе, release-подписи и CI по-прежнему нет. Debug APK:
`app/build/outputs/apk/debug/app-debug.apk` (в репозиторий не входит,
`app/build/` в `.gitignore`).

## 1. Что реализовано

- Gradle Kotlin DSL: `settings.gradle.kts`, корневой `build.gradle.kts`,
  `gradle.properties`, `app/build.gradle.kts`, wrapper Gradle 8.11.1, Room KSP.
- Зависимости: Compose BOM, Material 3, Activity Compose, OkHttp, Room (runtime,
  ktx, compiler через KSP), DataStore, WorkManager, ZXing embedded (без GMS).
- `PairingScreen`: инструкция «desktop → Подключить Android → QR», сканирование QR,
  сохранение host/CA-fingerprint/одноразового токена, экран «Подключитесь к Wi-Fi» и
  повторный redeem. QR можно сканировать без Wi-Fi; без компьютера используйте
  `LoginScreen`. Новый QR содержит `cafp` (CA), старый `fp` (leaf) поддерживается.
- `LoginScreen` — **самостоятельный вход без desktop**: адрес сервера, отпечаток
  CA, логин и пароль. Адрес по умолчанию — `https://192.168.10.6:8443`; его можно
  изменить. Кнопка «Получить отпечаток CA с сервера» скачивает `/server/ca` через
  одноразовый TOFU-канал и подставляет SHA-256; пользователь сверяет его с
  сервером. Основной pin — **CA**, поэтому перевыпуск leaf не ломает вход.
  QR остаётся быстрым альтернативным способом. Пароль не сохраняется.
- `ChangePasswordScreen` — принудительная смена временного пароля:
  - если `/auth/login` или `/auth/pairing/redeem` вернул `must_change_password=true`,
    сразу открывается отдельный экран (текущий временный пароль, новый, подтверждение);
  - вызывается `POST /api/v1/me/password`, после успеха профиль перечитывается
    через `GET /me`, токены ротируются через `/auth/refresh`, и только затем
    открываются чаты и запускается FGS;
  - экран нельзя пропустить, но можно выйти из аккаунта; повторяющихся ошибок
    на каждое действие нет. Если сервер вернёт `403 PASSWORD_CHANGE_REQUIRED`
    во время работы (админ сбросил пароль), клиент один раз переключается на
    этот экран;
  - флаг `must_change_password` хранится в зашифрованном DataStore и снимается
    после успешной смены, в том числе после следующего refresh.
- Проверка обновлений: после входа (не блокируя чат) выполняется
  `GET /api/v1/client/update?platform=android&version=<BuildConfig.VERSION_NAME>`;
  при `update_available=true` показывается закрываемый диалог с версией,
  `mandatory`-предупреждением и notes. «Скачать» тянет APK с того же сервера
  через pinned TLS (с проверкой `sha256`, если сервер его прислал), «Установить»
  отдаёт `content://` через `FileProvider` системному установщику Android.
  Тихая установка не выполняется; при необходимости открывается настройка
  «Установка неизвестных приложений».
- `ChatListScreen` — реальные чаты из Room:
  - закреплённые сверху (последнее закрепление выше), затем по последнему сообщению;
  - unread-badge, превью последнего сообщения, время, индикатор закрепления;
  - long-press и кнопка-«канцелярская кнопка» для «Закрепить»/«Открепить»;
  - «Новый чат» — список сотрудников из `GET /users`, создание direct-чата
    (`POST /chats`, повторный запрос возвращает существующий чат);
  - офлайн-баннер: показан кэш, отправка уйдёт после подключения;
  - состояния синхронизации/ошибок и предупреждение об отключённых уведомлениях.
- `ChatScreen` — лента сообщений, composer, отправка:
  - свои/чужие сообщения, имя отправителя, время, tombstone «Сообщение удалено»;
  - `PENDING`/`SENDING`/`FAILED` для outbox и «Повторить отправку»;
  - автоматическая отметка прочтения при открытом чате (локально сразу,
    `POST /chats/{id}/read` с debounce);
  - «Избранное» показывает предупреждение об автоочистке;
  - прикрепление файлов через SAF (`OpenMultipleDocuments`), до 10 штук; прогресс
    по чанкам, отмена, повтор (не более 2 раз), удаление до отправки;
  - отправка блокируется, пока есть незавершённые/неудачные вложения; текст
    и вложения уходят одним `POST /chats/{id}/messages`;
  - в сообщении показываются имя, размер, тип и иконка вложения; скачивание в
    выбранный SAF-документ (обычно Downloads), share через `FileProvider` +
    `ACTION_SEND`; сохранение файла в «Избранное» только после диалога с
    предупреждением «сервис для пересылки, не для хранения»;
  - HTML/SVG/исполняемые файлы никогда не рендерятся inline; превью изображений
    в этой версии нет (только метаданные и явное скачивание).
- **Задания** (tasks v2):
  - нижняя навигация «Чаты / Задания»; бейдж — новые задания, где я исполнитель
    (отдельного unread-состояния задач протокол v2 не задаёт);
  - `TasksScreen`: «Мои», «Выданные мной» (manager/admin), «Все» (admin), фильтры
    по статусу/приоритету/просрочке, сортировка urgent → overdue → due_date → created;
  - цвета: обычное — серое, «К сроку» — жёлтое, «Срочно» — красное; всегда есть
    текстовая метка, просрочка — красный бейдж и рамка;
  - `TaskDialog`: заголовок/описание, priority, дата только для `deadline`,
    `urgent`/`normal` очищают и блокируют дату, дата в прошлом запрещена;
    исполнитель read-only (автор сообщения/выбранный сотрудник), offline-исполнитель
    допустим;
  - long-press сообщения (manager/admin) → «Создать задание»; long-press участника
    в чате или сотрудника в «Новом чате» → direct-чат + задание;
  - карточки `message.type=task`/`task_id` в ленте и превью чата, статус, срок,
    «Срочно», «Просрочено»;
  - действия: взять в работу, выполнить, отменить (с подтверждением), переоткрыть,
    изменить (manager — своё, admin — любое); сервер проверяет права повторно;
  - `Idempotency-Key` на создание: повтор после ошибки не создаёт дубль.
- `ApiClient` (OkHttp, Bearer, pinning):
  `GET /health`, `GET /server/info`, `POST /auth/login`, `POST /auth/pairing/redeem`,
  `POST /auth/refresh`, `POST /auth/logout`, `GET /me`,
  `POST /me/password`, `GET /client/update`
  (`platform=android&version=…`, разбор `update_available/latest_version/
  download_url/sha256/mandatory/notes`), `GET /client/update/file/{platform}`,
  `GET /chats`, `POST /chats` (direct),
  `GET /chats/{id}/messages`, `POST /chats/{id}/messages`
  (`client_msg_id`, `attachment_ids`, `Idempotency-Key`),
  `POST /chats/{id}/read`, `POST/DELETE /chats/{id}/pin`, `GET /users`,
  `GET /sync?since_seq&server_epoch`, `GET /snapshot`, WebSocket `/ws`,
  `POST /uploads`, `PUT /uploads/{id}` (`Content-Range`, `X-Upload-Received`),
  `HEAD/DELETE /uploads/{id}`, `POST /uploads/{id}/complete`,
  `GET /files/{id}` (Range/ETag), `GET /saved`, `POST /files/{id}/save`,
  `POST /messages/{id}/save`, `DELETE /saved/{id}`,
  `GET /tasks` (`role/status/priority/overdue/due_before/q/limit/cursor`),
  `GET /tasks/{id}`, `POST /tasks` (`chat_id`, `source_message_id`, `assignee_id`,
  `title`, `description`, `priority`, `due_date`, `Idempotency-Key`),
  `PATCH /tasks/{id}`, `POST /tasks/{id}/status`, `POST /tasks/{id}/cancel`,
  `POST /tasks/{id}/reopen`.
- `SessionManager` + `SingleFlightTokenRefresher`:
  - access/refresh-токены в памяти и в зашифрованном DataStore; refresh-токен
    ротируется и сохраняется только ciphertext'ом;
  - при HTTP `401` запрос один раз повторяется после `/auth/refresh`;
  - ровно один refresh на процесс при параллельных 401/4401 (Mutex);
  - refresh обновляет `must_change_password` и в памяти, и в DataStore, чтобы
    после смены пароля экран блокировки не возвращался;
  - `401/403` при refresh — локальный logout и экран QR; `5xx/429/IOException`
    сессию **не** очищают, следующий запрос повторит refresh;
  - защита от гонки logout/refresh: результат устаревшего refresh не применяется.
- Room-кэш (`data/db/`):
  - `ChatEntity`, `MessageEntity`, `SyncStateEntity`, `PinEntity`, `SavedItemEntity`,
    `TaskEntity`, `TaskEventEntity`;
  - `MessageEntity.attachmentsJson` — только метаданные вложений (id, имя, MIME,
    размер, SHA-256, kind), `attachmentIdsJson` — id для outbox; байтов файлов в
    Room нет;
  - `MessageEntity.taskId` и `ChatEntity.lastMessageTaskId` — карточка задания без
    дублирования текста задания; `TaskEntity` хранит поля/срок/статус/overdue,
    `TaskEventEntity` — локальную историю (аудит из `GET /tasks/{id}` и sync);
  - `SavedItemEntity` — метаданные «Избранного» (имя, размер, MIME, retention
    notice), `protected=false` всегда; байты не кэшируются;
  - индексы: last_message/updated/type, chat_id+seq, уникальный client_msg_id,
    created_at, local_status, pinned_at/position, saved created_at/attachment_id,
    tasks chat/assignee/creator/status/due/updated, task_events task/created;
  - `LanChatDao` с Flow-запросами списка чатов, ленты, «Избранного», заданий,
    истории заданий, suspend-операциями, outbox и pending-read;
  - `LanChatDatabase` version 3, `exportSchema=true`; схемы 1, 2 и 3 лежат в
    `app/schemas/com.lanchat.android.data.db.LanChatDatabase/`.
- `ChatRepository` — единственный источник истины для UI/сервиса:
  - слияние чатов/сообщений/закреплений/прочтений из REST и WS идемпотентно;
  - курсор `last_seq` двигается только вперёд, дубликаты по seq/id отбрасываются;
  - локальные исходящие хранятся в `messages` со статусом и `client_msg_id`,
    после ответа сервера заменяются серверной строкой без дубля;
  - `file.deleted`/`attachment.deleted` оставляют tombstone в метаданных и
    удаляют saved-ref; байты не скачиваются автоматически;
  - `history.pruned` (ежегодная очистка) удаляет из Room старые подтверждённые
    сообщения чата, оставляя 10 последних по `created_at`/`id`, пересчитывает
    превью списка чатов и unread; outbox (`PENDING/SENDING/FAILED`) сохраняется,
    метаданные вложений удаляются вместе со строками сообщений;
  - `task.created` сохраняет задание и карточку-сообщение, `task.updated` —
    полную карточку, `task.status_changed`/`task.cancelled`/`task.reopened` —
    частичный статус; более старые события не откатывают `done`/`cancelled`;
  - snapshot заменяет `tasks` целиком, но сохраняет неподтверждённые прочтения
    и outbox сообщений; при смене пользователя кэш (включая задания) очищается.
- `FileRepository`:
  - SAF: имя/MIME/размер из `OpenableColumns`, SHA-256 потоком, лимит 2 ГБ;
  - `startUpload` → чанки 4 МиБ (`Content-Range`, повтор идемпотентен) →
    `complete`; `OFFSET_MISMATCH` продолжает с `expected_offset`;
  - отмена/ошибка → `DELETE /uploads/{id}` (освобождение резерва), не более
    2 ручных повторов;
  - скачивание потоком в SAF; докачка кэша для share через `Range` с проверкой
    `206` и fallback на полный ответ `200`;
  - «Избранное»: список/сохранение/удаление, метаданные в Room.
- `SyncEngine`:
  - первичный `GET /snapshot?message_limit_per_chat=50`;
  - при недоступном `/snapshot` (404/405) — fallback `GET /chats` + история
    `GET /chats/{id}/messages`; курсор в этом режиме выставляется по `hello` WS;
  - догон `GET /sync?since_seq=&server_epoch=` страницами до `has_more=false`;
  - сохраняет `server_epoch`/`last_seq`; при `409 SNAPSHOT_REQUIRED`, смене epoch
    или `OFFSET_MISMATCH` сбрасывает серверный кэш и повторяет snapshot;
  - при сбросе сохраняет outbox (неотправленные сообщения) и чаты с outbox;
  - отправляет outbox (PENDING/SENDING/FAILED) и отложенные отметки прочтения;
  - догружает `/tasks` страницами (assignee; creator для manager/admin; all для
    admin), в fallback без `/snapshot` — после `/chats` + `/messages`;
  - единый process-wide Mutex: UI, FGS и WorkManager не идут в `/sync` параллельно.
- `ChatService` (foreground `specialUse`):
  - после `hello` подписывается `subscribe` с `last_seq` из Room;
  - если нужен первичный snapshot/сменился epoch — сначала синхронизация,
    затем subscribe с новым курсором (без реплея всей истории);
  - применяет в Room `message.created/updated/deleted`, `chat.created/updated`,
    `chat.member_removed`, `chat.pinned/unpinned`, `read.updated`,
    `task.created/updated/status_changed/cancelled/reopened`, `history.pruned`;
  - уведомления заданий в канал «Задания» (IMPORTANCE_HIGH): назначение (только
    исполнителю), статус/переоткрытие/отмена (создателю/исполнителю, кроме автора
    действия); повторное применение события не создаёт новое уведомление;
  - при разрыве seq не применяет «дырявое» событие, а догоняет `/sync` с прежнего
    `last_seq` — потери и дубли исключены;
  - reconnect 1/2/5/10/30 с, heartbeat ping/pong, ответ на серверный ping;
  - `4401` — refresh access-токена и немедленный reconnect; если refresh
    отклонён — logout, если сеть/5xx — backoff без потери сессии;
  - `4403` — сессия отозвана: очистка токенов, остановка сервиса, уведомление
    «Требуется повторный вход», UI переключается на QR;
  - уведомления «Новое сообщение»/«Задание» без текста сообщения.
- `ChatSyncWorker`: раз в 15 минут выполняет тот же snapshot/догон/outbox, а не
  только `/health`; это фолбэк, не замена FGS/push.
- `BootReceiver`: автозапуск после `BOOT_COMPLETED`/обновления APK, с обработкой
  запрета старта FGS и WorkManager-фолбэком.
- Выход: остановка сервиса/наблюдателей, очистка Room и DataStore, best-effort
  `POST /auth/logout`.

## 2. Структура

```text
android/
├── settings.gradle.kts
├── build.gradle.kts
├── gradle.properties
├── gradlew, gradlew.bat, gradle/wrapper/
├── app/
│   ├── build.gradle.kts
│   ├── proguard-rules.pro
│   ├── schemas/com.lanchat.android.data.db.LanChatDatabase/1.json, 2.json, 3.json
│   └── src/
│       ├── main/
│       │   ├── AndroidManifest.xml
│       │   ├── java/com/lanchat/android/
│       │   │   ├── LanChatApp.kt, MainActivity.kt, AppViewModel.kt
│       │   │   ├── data/   ApiClient, ApiException, AuthProtocol, ChatModels,
│       │   │   │           ChatRepository, FileModels, FileRepository, Models,
│       │   │   │           PairingPayload, PairingStore, PasswordModels,
│       │   │   │           ProtocolJson, SessionManager, TaskModels, TokenCipher,
│       │   │   │           TlsPin, UpdateModels
│       │   │   ├── data/db/ ChatEntity/MessageEntity/SyncStateEntity/PinEntity/
│       │   │   │           SavedItemEntity/TaskEntity/TaskEventEntity,
│       │   │   │           LanChatDao, LanChatDatabase
│       │   │   ├── net/    LanNetwork (только Wi-Fi/Ethernet)
│       │   │   ├── service/ ChatService, BootReceiver, ServiceController,
│       │   │   │           ChatSyncWorker, NotificationChannels
│       │   │   ├── sync/   SyncEngine
│       │   │   └── ui/     AppRoot, PairingScreen, LoginScreen,
│       │   │               ChangePasswordScreen, ChatListScreen, ChatScreen,
│       │   │               TasksScreen, TaskComponents, SavedFilesDialog,
│       │   │               UpdateDialog, Components, theme/
│       │   └── res/        строки (ru), тема, иконки, file_paths,
│       │                   network_security_config
│       └── test/java/com/lanchat/android/data/
│           ├── PairingPayloadTest.kt
│           ├── ProtocolJsonTest.kt
│           ├── AuthProtocolTest.kt
│           ├── PasswordChangeTest.kt
│           ├── UpdateProtocolTest.kt
│           ├── ChatDaoTest.kt
│           ├── SyncMergeTest.kt
│           ├── SessionRefreshTest.kt
│           ├── FileProtocolTest.kt
│           ├── AttachmentDaoTest.kt
│           ├── HistoryPruneTest.kt
│           ├── TaskProtocolTest.kt
│           ├── TaskMergeTest.kt
│           └── TaskRulesTest.kt
└── README.md
```

## 3. Сборка и тесты

Требования:

- JDK 21 (Gradle toolchain 21);
- Android SDK Platform 36, Build-Tools 36.0.0;
- Gradle wrapper 8.11.1 (уже в репозитории);
- `local.properties` с `sdk.dir=/path/to/Android/Sdk` (не коммитить).

```bash
cd android
export JAVA_HOME=/path/to/jdk-21
export ANDROID_HOME=/path/to/Android/Sdk
./gradlew :app:testDebugUnitTest :app:assembleDebug
```

Тесты (JVM, Robolectric для Room):

- `ProtocolJsonTest` — парсинг чата/сообщения/событий REST и WS, snapshot/sync,
  nullable-полей и времени;
- `ChatDaoTest` — in-memory Room, порядок pinned/последнее сообщение, unread,
  сортировка ленты, outbox и уникальность `client_msg_id`;
- `SyncMergeTest` — идемпотентное слияние REST+WS, unread только один раз,
  tombstone, pin/unpin, `read.updated`, gap-событие, reset с сохранением outbox,
  snapshot;
- `SessionRefreshTest` — 20 параллельных 401 дают один refresh (single-flight),
  повторное использование свежего access без второго refresh, отказ 401 очищает
  сессию один раз, 503 сохраняет токены для повтора, refresh снимает/сохраняет
  `must_change_password` после смены временного пароля;
- `AuthProtocolTest` — разбор `must_change_password` в login/redeem/refresh,
  профиль и токены, ошибка при отсутствии `access_token`;
- `PasswordChangeTest` — обязательные поля, минимум 10/максимум 256 символов,
  кириллица, запрет совпадения с временным паролем и несовпадения подтверждения;
- `UpdateProtocolTest` — разбор `update_available/latest_version/download_url/
  sha256/mandatory/notes`, пустой `204`, проверка `platform=android&version=…`,
  HTTPS-ссылки, отказ `http://`/`javascript:` и безопасное имя APK;
- `FileProtocolTest` — разбор 507 `QUOTA_EXCEEDED`/`DISK_FULL`, 503
  `CLEANUP_IN_PROGRESS` + `Retry-After`, чанки/`Content-Range`, лимиты 2 ГБ и
  10 вложений, парсинг upload/saved/attachment, retention notice;
- `AttachmentDaoTest` — метаданные вложений в Room (без байтов), attachment_ids
  в outbox и после подтверждения, кэш «Избранного» с `protected=false`,
  `file.deleted` tombstone + удаление saved-ref;
- `HistoryPruneTest` — `history.pruned` по WS и через `/sync`: 15 сообщений →
  остаются 10 последних, пересчёт превью/unread, удаление вложений старых строк,
  идемпотентный повтор и сохранение локального outbox;
- `TaskProtocolTest` — парсинг Task/TaskPage/TaskEvent/TaskCreateResponse,
  `task.created` WS-события, `task_id` карточки, snapshot.tasks, nullable-полей,
  ISO-даты и тел create/update (явные null);
- `TaskMergeTest` — `task.created` + карточка-сообщение без дублей, unread только
  один раз, status_changed done/просрочка, игнор устаревшего события,
  cancelled/reopened, task.updated с очисткой даты, замена sync-истории
  каноническим аудитом, snapshot.tasks, сортировка urgent → overdue → due;
- `TaskRulesTest` — три приоритета (urgent/normal очищают дату, deadline требует),
  запрет прошлой даты, лимиты title/description, overdue, форматы «Сегодня»/
  «Завтра», права manager/admin/employee/assignee и фильтры списка;
- `PairingPayloadTest` — QR/адрес, IPv6, fingerprint и адрес fallback-входа
  по умолчанию `https://192.168.10.6:8443`.

Debug APK: `app/build/outputs/apk/debug/app-debug.apk`.
Release-сборка требует keystore в CI/secrets (`signingConfig` намеренно не добавлен).
`isMinifyEnabled` пока `false`; правила ProGuard заготовлены.

### Room-схема и миграции

- Версия 1 — первая схема; версия 2 — `attachments_json`/`attachment_ids_json`
  в `messages` и таблица `saved_items`; версия 3 — `tasks`, `task_events`,
  `messages.task_id`, `chats.last_message_task_id`. JSON-схемы коммитятся в
  `app/schemas/`.
- Миграция 1→2 (`MIGRATION_1_2`) добавляет колонки и таблицу без потери outbox
  и прочитанных сообщений; 2→3 (`MIGRATION_2_3`) добавляет задания и индексы.
  Деструктивный fallback не включён.
- При следующем изменении таблиц/индексов: поднять `LanChatDatabase.VERSION`,
  добавить `Migration` в `LanChatDatabase.MIGRATIONS`, проверить
  `MigrationTestHelper` и обновить экспортированную схему.

## 4. Распространение APK

- Google Play и MDM **не требуются**. Подходит GitHub Releases или ссылка на облачный
  диск/внутренний файловый сервер.
- Публиковать: APK + `SHA256SUMS` + release notes. Пользователь сверяет SHA-256 и,
  желательно, подпись APK:

```bash
sha256sum LanChat-0.1.0-debug.apk
# сравнить с SHA256SUMS из релиза

$ANDROID_HOME/build-tools/36.0.0/apksigner verify --print-certs LanChat-0.1.0-debug.apk
```

- Установка: `adb install -r …apk` или файловый менеджер. Android предупредит о
  «неизвестном источнике» — это ожидаемо для sideload.
- Встроенная проверка обновлений: после входа приложение запрашивает
  `GET /api/v1/client/update?platform=android&version=<текущая>`. Если сервер
  вернул `update_available=true`, показывается закрываемый диалог. APK скачивается
  на телефон по тому же pinned TLS, что и API; `download_url` должен быть HTTPS.
  SHA-256 из `manifest.json` проверяется клиентом, если он передан. Установка —
  только через системный установщик (`FileProvider` + `ACTION_VIEW`), тихой
  установки нет. Пользователь должен разрешить «Установка неизвестных приложений»
  для LanChat; без этого открывается соответствующая настройка Android.
- `DownloadManager` намеренно не используется: он доверяет системным CA и не
  пройдёт pinning к приватному CA LanChat. Скачивание идёт через OkHttp.
- Автообновления «в фоне» нет: новая версия ставится поверх старой с тем же
  signing key, пользователь подтверждает установку в Android.
- Подпись APK v2/v3 настраивается в CI; SHA-256 публикуется рядом с APK. Не обещать
  «без предупреждений» SmartScreen/антивируса без подписи и репутации.

## 5. Пейринг и Wi-Fi

1. Сотрудник входит в desktop-клиент по логину/паролю.
2. В desktop: «Подключить Android» → сервер создаёт одноразовый pairing-токен
   (TTL ~10 минут) и QR.
3. QR: `lanchat://host:port?fp=<CA fingerprint>&pair=<token>&v=2` (пароль не входит;
   `user_id` опционален; парсер принимает v=1 и v=2).
4. Телефон сканирует QR **без Wi-Fi**: камера и запись конфига работают офлайн.
5. Позже, подключившись к нужному Wi-Fi/LAN, сотрудник нажимает «Повторить
   подключение». Приложение делает `POST /auth/pairing/redeem`; токен одноразовый.
6. После успеха токен инвалидируется, устройство появляется в сессиях пользователя
   и может быть отозвано. Админ не создаёт Android-сессию.

Особенности:

- Мобильный интернет для сервера **не используется**: `LanNetwork` разрешает только
  Wi-Fi/Ethernet. При активном VPN транспорт может определяться как VPN — это
  ограничение. Если Wi-Fi без интернета, а мобильная сеть остаётся default-сетью
  Android, запросы блокируются; для такого сценария нужен
  `bindProcessToNetwork`/отключение мобильных данных (см. TODO).
- Сканирование нового QR очищает локальный кэш, чтобы не смешать аккаунты/серверы.
- Если QR-токен истёк (примерно 10 минут), нужен новый QR из desktop.
- AP isolation на Wi-Fi не даст телефону увидеть сервер; это настройка сети.
- Резервный вход по логину/паролю требует адрес сервера и 64-hex отпечаток CA.
  Адрес по умолчанию — `https://192.168.10.6:8443`; отпечаток можно получить из
  QR или ввести вручную. QR-сценарий не менялся: если сервер уже сохранён из QR,
  в форме подставляется его адрес.

## 6. Как работает синхронизация

1. После входа UI и FGS создают/открывают аккаунт в Room (`SyncStateEntity.userId`).
2. `SyncEngine` проверяет `server_epoch`/`last_seq`:
   - нет курса — `GET /snapshot?message_limit_per_chat=50`;
   - `/snapshot` недоступен — `GET /chats` + `GET /chats/{id}/messages` и режим
     fallback до первого `hello` WS;
   - есть курс — `GET /sync?since_seq=&server_epoch=` страницами по 500.
3. `409 SNAPSHOT_REQUIRED` (слишком старый курс, смена epoch) → удаляются
   серверные сообщения/пины, outbox сохраняется, снова snapshot.
4. WS после `hello` подписывается с `last_seq`; live-события применяются в Room.
   Если событие пришло с разрывом seq, оно не применяется, а запускается `/sync`
   с прежнего курсора (фильтрация событий по правам не считается потерей).
5. `history.pruned` — ежегодная очистка (по событию на затронутый чат) приходит
   и по WS, и в `/sync`. Android удаляет из Room старые подтверждённые сообщения,
   оставляя 10 последних (как сервер: `created_at DESC, id DESC`), пересчитывает
   превью и unread, сохраняя локальный outbox; метаданные вложений удалённых
   сообщений исчезают вместе со строками.
6. Исходящее сообщение:
   - сразу пишется в Room (`PENDING`, `client_msg_id`);
   - `POST /chats/{id}/messages` с `client_msg_id` + `Idempotency-Key`;
   - ответ `200/201` заменяет локальную строку, WS-событие с тем же id/клиентским
     id не создаёт дубль;
   - при обрыве/таймауте остаётся `PENDING`, повтор идёт при reconnect/WorkManager.
7. Прочтение: локально `last_read_seq`/unread обновляются сразу, отправка
   `POST /chats/{id}/read` — с debounce; неотправленные отметки повторяются.
8. Activity/Service/Worker используют один process-wide Mutex и один курсор.

Ограничение fallback-режима: без `/snapshot` история и курсор точны только после
`hello`; до этого `/sync` не вызывается, чтобы не получить ложный
`SNAPSHOT_REQUIRED`. На сервере v2 `/snapshot` реализован, режим нужен для
совместимости с промежуточными сборками.

## 7. Безопасность

- Pinning: CA/leaf fingerprint из QR; при handshake проверяются отпечаток, сроки и
  подписи цепочки. Hostname verification OkHttp не отключается — SAN сертификата
  должен содержать IP/DNS сервера. Если QR пиннит CA, сервер обязан присылать
  цепочку с этим CA; при цепочке только из leaf пин CA не совпадёт.
- При ротации сертификата нужен новый QR/re-pair; это ожидаемо.
- Access/refresh/pairing-токены шифруются AES-GCM ключом Android Keystore; в DataStore
  лежит только ciphertext. Backup приложения выключен.
- Refresh-токен ротируется сервером; клиент делает один refresh на процесс и
  сохраняет новую пару только после успешного ответа. При `5xx`/сети сессия не
  очищается, при `401/403` — очищается (logout).
- Пароль не пишется на диск, не попадает в состояние Compose (`remember`, не
  `rememberSaveable`) и не логируется. На экране обязательной смены временный
  пароль вводится заново; после успеха в DataStore остаётся только новый
  `must_change_password=false`, а токены ротируются.
- Обновления: `download_url` допускается только HTTPS; APK скачивается через тот
  же pinned TLS, проверяется размер и SHA-256 (если сервер его прислал), затем
  отдаётся установщику через `FileProvider` (`files/updates/`). Подпись APK
  дополнительно проверяет Android при установке поверх той же подписи.
- `usesCleartextTraffic=false`, network security config запрещает cleartext.
- Логи не содержат токенов/паролей. Сообщения в уведомлениях не раскрываются:
  показывается «Новое сообщение». Задания тоже не раскрывают заголовок/описание:
  только «Вам назначено задание»/«Статус задания изменён»/«Задание отменено».
- Кэш сообщений Room лежит в sandbox приложения в открытом виде (как и стандартный
  Android-мессенджер без SQLCipher); backup/device-transfer исключены. Если нужна
  защита от root/forensics — потребуется SQLCipher, это отдельное решение.
- Биометрия не используется; device lock — на усмотрение ОС.
- При выходе Room и DataStore очищаются; при отзыве сессии (`4403`) или отказе
  refresh сессия и локальный кэш очищаются, нужен новый QR.

## 8. Foreground service и ограничения OEM

- На API 29–33 используется `startForeground()` без типа; в манифесте тип `specialUse`
  (старые версии неизвестный флаг игнорируют).
- На API 34+ — `FOREGROUND_SERVICE_SPECIAL_USE` + `ServiceCompat.startForeground(...,
  FOREGROUND_SERVICE_TYPE_SPECIAL_USE)`. В манифесте указано property с обоснованием.
- `specialUse` не предназначен для Google Play review; для sideload/внутреннего
  распространения это допустимо, политику компании нужно проверить.
- `POST_NOTIFICATIONS` (Android 13+) запрашивается при старте. Если пользователь
  запретил — FGS-уведомление может быть скрыто, в приложении показывается
  предупреждение и кнопка «Открыть настройки».
- `RECEIVE_BOOT_COMPLETED` не гарантирует старт FGS: Android 12+ ограничивает запуск
  из фона, Android 15+ дополнительно ограничивает часть типов. Ошибка перехватывается,
  включается WorkManager-фолбэк (раз в 15 минут, тоже синхронизирует Room).
- Xiaomi/Huawei/Samsung и др. могут убивать процесс: нужны автозапуск, отключение
  агрессивной экономии батареи, разрешение фоновой работы. Без FCM **нельзя
  гарантировать real-time при убитом приложении**; WorkManager — не замена push.
- Doze и DND ОС могут подавить уведомления; badge/in-app остаются.
- `specialUse` — постоянное соединение; таймаута 6 часов, как у `dataSync`, нет, но
  поведение конкретного OEM нужно проверять на устройствах.
- Access-токен живёт около 15 минут. WS закрывается `4401`, `ChatService`
  обновляет токен через `/auth/refresh` и переподключается; `4403` означает
  отзыв сессии — токены очищаются, требуется новый QR. Refresh-токен хранится
  зашифрованным; при его отзыве/истечении приложение просит войти заново.

## 9. Что не сделано / TODO

- **Файлы/вложения**: базовый сценарий есть (SAF, чанки, прогресс, отмена/повтор,
  скачивание, share, «Избранное»). Нет inline-превью изображений/видео, догрузки
  превью (`/files/{id}/thumbnail` сервер пока отдаёт 404), выбора нескольких
  получателей/пересылки в другой чат, ограничения типов на клиенте (полагаемся
  на сервер) и сохранения «Избранного» для текстовых сообщений в UI (API готов).
- **Задания**: базовый сценарий есть (списки/фильтры, создание из сообщения и
  сотрудника, карточки, статусы/отмена/переоткрытие, кэш, уведомления).
  Ограничения v2: нет выбора вложений в форме задания (API `attachment_ids`
  поддержан сервером, но Android пока не отправляет), нет переназначения
  исполнителя (admin-only в API), создания задания офлайн-outbox нет —
  само создание требует Wi-Fi/LAN (исполнитель при этом может быть офлайн),
  нет отдельного треда комментариев и задачи не грузятся бесконечно: до 10
  страниц по 100 при ручном refresh (дальше — фильтры/сервер). Имена
  исполнителя/создателя берутся из участников кэшированных чатов; для чужих
  заданий admin может временно увидеть «Сотрудник».
- **RDP**: Android только открывает внешнее приложение через Intent — не
  реализовано; RDP остаётся desktop-сценарием.
- **QR-пейринг** не менялся; новые функции используют уже сохранённую сессию.
- Нет экрана сессий/отзыва устройства, профиля и добровольной смены пароля:
  `POST /me/password` используется только в обязательном сценарии
  `must_change_password=true`.
- Нет групповых чатов в UI (direct и `saved` показываются), добавления/удаления
  участников, редактирования/удаления сообщений, ответов/пересылки, поиска.
- Лента грузит последние 400 сообщений из Room; подгрузки более старой истории
  (`before_id`) в UI нет, хотя API готов.
- Нет presence/typing, read- receipts для собеседника, deep link из уведомления
  в конкретный чат, badge на иконке.
- Нет instrumented/e2e-тестов, CI workflow, проверки на устройствах и OEM-прошивках.
- Нет Android 17 (API 37) runtime-permission на локальную сеть. При target 36
  ожидается неявный grant, но это надо проверить.
- Нет явного binding сокетов к Wi-Fi (`bindProcessToNetwork`): используется
  активная сеть Android, поэтому сценарий «Wi-Fi без интернета + мобильная сеть
  default» требует доработки.
- **Обновления APK**: проверка выполняется после входа и при появлении сети,
  один раз за сессию; фоновой периодической проверки нет. Скачивание не
  докачивается после обрыва (начинается заново), старые APK из
  `filesDir/updates` не чистятся. `download_url` с другого HTTPS-хоста не
  пройдёт pinning к CA LanChat; поддерживается путь на том же сервере.
  Установка требует разрешения «неизвестные источники» и подтверждения
  пользователя; тихого обновления нет. Подпись APK проверяет Android, отдельной
  проверки сертификата подписи в приложении нет.
- Fallback без `/snapshot` не догоняет события до первого WS `hello`.
- **Ежегодная очистка истории**: событие `history.pruned` удаляет старые
  сообщения из Room без локального tombstone (вложения исчезают вместе со
  строками). Строки заданий/`task_events` сохраняются, но `source_message_id`
  может ссылаться на уже удалённую карточку. Если событие было пропущено,
  старые строки исчезнут при следующем snapshot или применении события из
  `/sync`; отдельного экрана восстановления истории нет (на сервере её тоже
  уже нет).

## 10. Риски

1. **Проверена только debug-сборка**: unit-тесты и `assembleDebug` прошли на
   временном JDK 21 + SDK 36. Release/R8, подпись, установка на реальные устройства
   и OEM-прошивки не проверялись.
2. **TLS/pinning**: сертификат должен содержать SAN с IP/DNS, по которому идёт
   подключение; иначе OkHttp отклонит hostname. Смена IP сервера/CA → re-pair.
3. **Wi-Fi/LAN**: AP isolation, несколько VLAN, VPN, captive portal и мобильный
   интернет — частая причина «сервер не найден». Приложение намеренно не ходит через
   cellular. Если сервер присылает только leaf-сертификат без CA, пиннинг CA из QR
   не сработает — это нужно согласовать с W1/сервером. Отдельный случай — Wi-Fi без
   интернета при активной мобильной сети: нужен binding к Wi-Fi.
4. **OEM-агрессия**: FGS может быть убит; real-time без FCM не гарантируется.
   WorkManager синхронизирует раз в 15 минут, но не заменяет push.
5. **Уведомления**: отказ в `POST_NOTIFICATIONS` скрывает FGS-уведомление; остаётся
   предупреждение в приложении, но пользователь может не увидеть новые сообщения.
6. **Android 17 local network permission**: target 36 может получить неявный grant,
   но при следующем повышении target приложение без разрешения потеряет доступ к LAN.
7. **Токены**: Keystore-ключ может быть инвалидирован (сброс блокировки/restore);
   тогда сессия пропадает, нужен повторный вход. При отзыве refresh-токена
   (`401/403`) клиент делает logout; при `5xx`/сети — сохраняет сессию и
   повторяет. Ротация refresh означает, что повторный refresh со старым токеном
   невозможен — single-flight обязателен и покрыт тестом.
8. **QR-токен TTL 10 минут**: сотрудник может не успеть подключиться к Wi-Fi; нужен
   новый QR. UI это объясняет. Если ответ redeem потерян после инвалидации токена,
   повтор вернёт «уже использован» — нужен новый QR.
9. **Синхронизация**: контракт `/sync`/`/snapshot` — draft. Фильтрация событий по
   правам означает «дыры» в seq; клиент догоняет через `/sync`, но сервер обязан
   двигать `next_seq` даже на пустой странице. При расхождении с сервером нужны
   совместные фикстуры. При конфликте «WS-событие пришло раньше snapshot» возможен
   повторный `SNAPSHOT_REQUIRED` и лишний трафик, но не потеря outbox/сообщений.
10. **Room без шифрования**: текст сообщений и заданий в sandbox приложения; при
    требовании защиты от root/forensics нужен SQLCipher. Backup выключен.
11. **FGS specialUse**: политика Google Play не подходит; для внутреннего
    распространения нужна юридическая/ИТ-проверка.
12. **Ограниченная история**: в Room хранятся последние сообщения snapshot + 400
    в ленте UI; полная история доступна только через API и в UI не догружается.
13. **Большие файлы и SAF**: SHA-256 считается до начала загрузки, поэтому файл
    читается дважды; для 2 ГБ это заметно по времени/батарее. Content provider
    может не отдать размер/поток или изменить файл между чтениями — будет ошибка
    «файл изменился», нужен повторный выбор. Прогресс считается по принятым
    сервером байтам; UI не показывает ETA.
14. **Квота/повторы**: серверная реализация `POST /uploads` сейчас не использует
    `Idempotency-Key` (клиент его присылает). При сетевом обрыве после создания
    сессии повтор может создать вторую резервную сессию; резерв освобождается по
    TTL 24 ч. Ручных повторов не больше 2, но серверу стоит включить идемпотентность.
15. **«Избранное»**: saved-файлы не protected; автоочистка сервера может удалить
    файл, после чего скачивание вернёт `410`, а UI покажет tombstone. Это
    ожидаемое поведение, а не ошибка клиента.
16. **Share**: копия файла на время share лежит в `cacheDir/shares`; ОС может
    очистить кэш до открытия получателем. Повторный share скачает файл заново.
17. **Outbox с вложениями**: attachment привязывается к сообщению только при
    успешном `POST /chats/{id}/messages`. Если сообщение осталось FAILED дольше
    24 часов, сервер удалит непривязанное вложение; повторная отправка получит
    `VALIDATION`. UI покажет ошибку, но пересобрать вложение в старом outbox
    нельзя — нужно отправить файл заново. Удаление сообщений в Android-UI пока
    не реализовано.
18. **Задания и часовой пояс**: `due_date` — DATE компании; серверный `overdue`
    авторитетен, но UI дополнительно считает просрочку по локальной дате
    телефона. При разных TZ телефона и компании возможен рассинхрон на границе
    суток; сортировка списка использует серверный флаг, бейдж — локальную дату.
19. **Задания: события и уведомления**: live-уведомления отправляет FGS при
    применении WS-события. Если приложение было убито, `/sync` WorkManager
    обновит Room, но трей-уведомление не будет восстановлено; при разрыве seq
    задача догоняется через `/sync` без повторного уведомления. Повторный
    reconnect не спамит: одно событие применяется один раз.
20. **Задания: контракт**: сервер фактически присылает `task.reopened`
    (нет в enum OpenAPI, есть в реализации) и `description=""` вместо null;
    клиент поддерживает оба варианта. `TaskPage` фильтры/пагинация — черновик:
    Android грузит до 1000 заданий на роль, при большем объёме нужен
    бесконечный список/поиск на сервере. Права UI дублируют сервер, но
    окончательное решение всегда за сервером (403/409/422 показываются в форме).
21. **Временный пароль**: после `must_change_password=true` Android блокирует
    чаты до успешного `POST /me/password`; если сеть пропала, повторить можно
    на том же экране. Пароль не сохраняется, поэтому после перезапуска
    приложения временный пароль нужно ввести заново. При смене сервер отзывает
    остальные сессии — другие устройства потребуют повторный вход. Источник
    истины о флаге — ответы `/me` и `/auth/refresh`; при обрыве сети уже после
    успешной смены пароля повторная попытка со старым временным паролем
    получит `AUTH_INVALID`, тогда нужно войти заново с новым паролем.
22. **Доставка обновлений**: `manifest.json`, SHA-256 и сам APK — доверенная
    зона сервера; клиент проверяет только то, что прислал сервер. Приватный CA
    не установлен в системе, поэтому `DownloadManager`/браузер не подходят —
    скачивание идёт внутри приложения с pinning. Пользователь может отказаться
    разрешать установку неизвестных приложений; обновление останется скачанным
    до следующего запуска/повторного диалога. Откат на старую версию не
    поддерживается.

## 11. Контракт и источники

- `docs/11-v2-changes.md` — Android: QR, распространение, без биометрии; закрепления,
  «Избранное» не архив.
- `protocol/openapi.yaml` — `/chats`, `/chats/{id}/messages` (`attachment_ids`),
  `/read`, `/pin`, `/users`, `/sync`, `/snapshot`, `/auth/refresh`,
  `/me`, `/me/password`, `/uploads*`, `/files*`, `/saved*`, `/tasks*`
  (`Task`, `TaskPriority`, `TaskStatus`, `TaskEvent`, `TaskPage`,
  `TaskCreateRequest`),
  `TASK_ASSIGNEE_DISABLED`, `TASK_ASSIGNEE_CONTEXT_MISMATCH`,
  `TASK_PRIORITY_DATE_CONFLICT`, `TASK_DUE_DATE_IN_PAST`,
  `TASK_INVALID_TRANSITION`, коды `SNAPSHOT_REQUIRED`,
  `PIN_LIMIT_REACHED`, `IDEMPOTENCY_MISMATCH`, `FILE_TOO_LARGE`,
  `QUOTA_EXCEEDED`, `DISK_FULL`, `CLEANUP_IN_PROGRESS`, `OFFSET_MISMATCH`,
  идемпотентность `client_msg_id`/`Idempotency-Key`.
- `server/README.md` (раздел «Обновления клиентов») и
  `server/internal/api/updates.go` — фактический публичный контракт
  `/client/update` и `/client/update/file/{platform}`; в `openapi.yaml` он пока
  не описан.
- `protocol/asyncapi.yaml` — `hello`, `event`, `subscribe`, `ping/pong`, коды
  4401 (refresh) /4403 (logout), типы `message.*`, `chat.*`, `read.updated`,
  `task.created/updated/status_changed/cancelled` (+ `task.reopened` в текущей
  серверной реализации), `file.deleted`/`attachment.deleted`, `history.pruned`.
- `protocol/README.md` — общая проза контракта и ограничения v2.
- `docs/02-architecture.md` — Kotlin/Compose, Room, FGS, pinning.
- `docs/05-platforms.md` — Android 10+, FGS, ZXing, Wi-Fi, тестирование.

Протокол — черновик. Перед развитием tasks/RDP синхронизировать детали с W1
и общие фикстуры — с desktop; для files уже используются общие коды/поля
OpenAPI, но серверную идемпотентность upload-сессий и превью нужно довести.
Android-задания используют те же поля/коды, что desktop и сервер; RDP на
Android не реализован (только внешнее приложение через Intent, см. §9).

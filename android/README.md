# LanChat Android (W8)

Android-клиент LanChat: Kotlin + Jetpack Compose, minSdk 29 (Android 10), targetSdk 36,
JDK 21. Без Google Play Services, Firebase и FCM. UI только на русском, биометрии нет.

**Статус:** поверх скелета добавлены Room-кэш, синхронизация `/snapshot` + `/sync`,
offline-outbox, реальный список чатов, лента сообщений, отправка/прочтение, новый
direct-чат из справочника и персональные закрепления. Проверены
`:app:testDebugUnitTest` (25 тестов) и `:app:assembleDebug` на временном JDK 21 +
Android SDK 36. Проверок на реальном устройстве/эмуляторе, release-подписи и CI
по-прежнему нет. Debug APK: `app/build/outputs/apk/debug/app-debug.apk`
(в репозиторий не входит, `app/build/` в `.gitignore`).

## 1. Что реализовано

- Gradle Kotlin DSL: `settings.gradle.kts`, корневой `build.gradle.kts`,
  `gradle.properties`, `app/build.gradle.kts`, wrapper Gradle 8.11.1, Room KSP.
- Зависимости: Compose BOM, Material 3, Activity Compose, OkHttp, Room (runtime,
  ktx, compiler через KSP), DataStore, WorkManager, ZXing embedded (без GMS).
- `PairingScreen`: инструкция «desktop → Подключить Android → QR», сканирование QR,
  сохранение host/fingerprint/одноразового токена, экран «Подключитесь к Wi-Fi» и
  повторный redeem. QR можно сканировать без Wi-Fi.
- `LoginScreen` — резервный вход по адресу сервера, отпечатку CA, логину и паролю.
  Пароль не сохраняется.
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
  - «Избранное» показывает предупреждение об автоочистке.
- `ApiClient` (OkHttp, Bearer, pinning):
  `GET /health`, `GET /server/info`, `POST /auth/login`, `POST /auth/pairing/redeem`,
  `POST /auth/logout`, `GET /chats`, `POST /chats` (direct), `GET /chats/{id}/messages`,
  `POST /chats/{id}/messages` (`client_msg_id` + `Idempotency-Key`),
  `POST /chats/{id}/read`, `POST/DELETE /chats/{id}/pin`, `GET /users`,
  `GET /sync?since_seq&server_epoch`, `GET /snapshot`, WebSocket `/ws`.
- Room-кэш (`data/db/`):
  - `ChatEntity`, `MessageEntity`, `SyncStateEntity`, `PinEntity`;
  - индексы: last_message/updated/type, chat_id+seq, уникальный client_msg_id,
    created_at, local_status, pinned_at/position;
  - `LanChatDao` с Flow-запросами списка чатов и ленты, suspend-операциями,
    outbox и pending-read;
  - `LanChatDatabase` version 1, `exportSchema=true`; схема лежит в
    `app/schemas/com.lanchat.android.data.db.LanChatDatabase/1.json`.
- `ChatRepository` — единственный источник истины для UI/сервиса:
  - слияние чатов/сообщений/закреплений/прочтений из REST и WS идемпотентно;
  - курсор `last_seq` двигается только вперёд, дубликаты по seq/id отбрасываются;
  - локальные исходящие хранятся в `messages` со статусом и `client_msg_id`,
    после ответа сервера заменяются серверной строкой без дубля;
  - при смене пользователя кэш очищается.
- `SyncEngine`:
  - первичный `GET /snapshot?message_limit_per_chat=50`;
  - при недоступном `/snapshot` (404/405) — fallback `GET /chats` + история
    `GET /chats/{id}/messages`; курсор в этом режиме выставляется по `hello` WS;
  - догон `GET /sync?since_seq=&server_epoch=` страницами до `has_more=false`;
  - сохраняет `server_epoch`/`last_seq`; при `409 SNAPSHOT_REQUIRED`, смене epoch
    или `OFFSET_MISMATCH` сбрасывает серверный кэш и повторяет snapshot;
  - при сбросе сохраняет outbox (неотправленные сообщения) и чаты с outbox;
  - отправляет outbox (PENDING/SENDING/FAILED) и отложенные отметки прочтения;
  - единый process-wide Mutex: UI, FGS и WorkManager не идут в `/sync` параллельно.
- `ChatService` (foreground `specialUse`):
  - после `hello` подписывается `subscribe` с `last_seq` из Room;
  - если нужен первичный snapshot/сменился epoch — сначала синхронизация,
    затем subscribe с новым курсором (без реплея всей истории);
  - применяет в Room `message.created/updated/deleted`, `chat.created/updated`,
    `chat.member_removed`, `chat.pinned/unpinned`, `read.updated`;
  - при разрыве seq не применяет «дырявое» событие, а догоняет `/sync` с прежнего
    `last_seq` — потери и дубли исключены;
  - reconnect 1/2/5/10/30 с, heartbeat ping/pong, ответ на серверный ping;
  - `4401/4403` — сессия истекла/отозвана (refresh-токена пока нет, см. §8);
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
│   ├── schemas/com.lanchat.android.data.db.LanChatDatabase/1.json
│   └── src/
│       ├── main/
│       │   ├── AndroidManifest.xml
│       │   ├── java/com/lanchat/android/
│       │   │   ├── LanChatApp.kt, MainActivity.kt, AppViewModel.kt
│       │   │   ├── data/   ApiClient, ApiException, ChatModels, ChatRepository,
│       │   │   │           Models, PairingPayload, PairingStore, ProtocolJson,
│       │   │   │           TokenCipher, TlsPin
│       │   │   ├── data/db/ ChatEntity/MessageEntity/SyncStateEntity/PinEntity,
│       │   │   │           LanChatDao, LanChatDatabase
│       │   │   ├── net/    LanNetwork (только Wi-Fi/Ethernet)
│       │   │   ├── service/ ChatService, BootReceiver, ServiceController,
│       │   │   │           ChatSyncWorker, NotificationChannels
│       │   │   ├── sync/   SyncEngine
│       │   │   └── ui/     AppRoot, PairingScreen, LoginScreen, ChatListScreen,
│       │   │               ChatScreen, Components, theme/
│       │   └── res/        строки (ru), тема, иконки, network_security_config
│       └── test/java/com/lanchat/android/data/
│           ├── PairingPayloadTest.kt
│           ├── ProtocolJsonTest.kt
│           ├── ChatDaoTest.kt
│           └── SyncMergeTest.kt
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
- `PairingPayloadTest` — прежние 7 тестов QR/адреса.

Debug APK: `app/build/outputs/apk/debug/app-debug.apk`.
Release-сборка требует keystore в CI/secrets (`signingConfig` намеренно не добавлен).
`isMinifyEnabled` пока `false`; правила ProGuard заготовлены.

### Room-схема и миграции

- Версия 1 — первая схема, `exportSchema=true`; JSON коммитится в `app/schemas/`.
- При изменении таблиц/индексов: поднять `LanChatDatabase.VERSION`, добавить
  `Migration` в `LanChatDatabase.MIGRATIONS`, проверить `MigrationTestHelper`
  и обновить экспортированную схему. Деструктивный fallback не включён: иначе
  можно потерять outbox/непрочитанные.
- Сейчас миграций нет, потому что предыдущей Room-схемы в приложении не было.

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
- Автообновления нет: новая версия ставится вручную поверх старой (тот же signing key).
  `FileProvider`/`REQUEST_INSTALL_PACKAGES` для встроенного updater не добавлены.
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
5. Исходящее сообщение:
   - сразу пишется в Room (`PENDING`, `client_msg_id`);
   - `POST /chats/{id}/messages` с `client_msg_id` + `Idempotency-Key`;
   - ответ `200/201` заменяет локальную строку, WS-событие с тем же id/клиентским
     id не создаёт дубль;
   - при обрыве/таймауте остаётся `PENDING`, повтор идёт при reconnect/WorkManager.
6. Прочтение: локально `last_read_seq`/unread обновляются сразу, отправка
   `POST /chats/{id}/read` — с debounce; неотправленные отметки повторяются.
7. Activity/Service/Worker используют один process-wide Mutex и один курсор.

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
- Пароль не пишется на диск, не попадает в состояние Compose (`remember`, не
  `rememberSaveable`) и не логируется.
- `usesCleartextTraffic=false`, network security config запрещает cleartext.
- Логи не содержат токенов/паролей. Сообщения в уведомлениях не раскрываются:
  показывается «Новое сообщение».
- Кэш сообщений Room лежит в sandbox приложения в открытом виде (как и стандартный
  Android-мессенджер без SQLCipher); backup/device-transfer исключены. Если нужна
  защита от root/forensics — потребуется SQLCipher, это отдельное решение.
- Биометрия не используется; device lock — на усмотрение ОС.
- При выходе Room и DataStore очищаются; при отзыве сессии (`4403`) — сессия
  очищается, кэш остаётся для повторного входа.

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
- Access-токен живёт 15 минут, refresh-токена в клиенте пока нет. После истечения
  WS закрывается `4401`, приложение просит войти заново. Это главный оставшийся
  auth-долг; для реальной эксплуатации нужен `/auth/refresh` и ротация refresh.

## 9. Что не сделано / TODO

- **Файлы/вложения**: нет upload/download, SAF, превью, «Избранного» как файлового
  сценария. Сообщения типа `file` показываются как «Вложение»/текст.
- **Задания**: карточки tasks не кэшируются и не создаются; уведомление
  `task.created` осталось от скелета. Экранов заданий нет.
- **RDP**: Android только открывает внешнее приложение через Intent — не
  реализовано; RDP остаётся desktop-сценарием.
- **QR-пейринг** не менялся; новые функции используют уже сохранённую сессию.
- Нет refresh-токена (см. §8), экрана сессий/отзыва устройства, смены пароля,
  профиля. `must_change_password=true` показывается предупреждением, сменить пароль
  можно только в desktop.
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
- Нет встроенного обновления APK/FileProvider/проверки подписи в приложении.
- Fallback без `/snapshot` не догоняет события до первого WS `hello`.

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
   тогда сессия пропадает, нужен повторный вход. Refresh-токена нет, access живёт
   15 минут — до реализации `/auth/refresh` это ограничивает сессию.
8. **QR-токен TTL 10 минут**: сотрудник может не успеть подключиться к Wi-Fi; нужен
   новый QR. UI это объясняет. Если ответ redeem потерян после инвалидации токена,
   повтор вернёт «уже использован» — нужен новый QR.
9. **Синхронизация**: контракт `/sync`/`/snapshot` — draft. Фильтрация событий по
   правам означает «дыры» в seq; клиент догоняет через `/sync`, но сервер обязан
   двигать `next_seq` даже на пустой странице. При расхождении с сервером нужны
   совместные фикстуры. При конфликте «WS-событие пришло раньше snapshot» возможен
   повторный `SNAPSHOT_REQUIRED` и лишний трафик, но не потеря outbox/сообщений.
10. **Room без шифрования**: текст сообщений в sandbox приложения; при требовании
    защиты от root/forensics нужен SQLCipher. Backup выключен.
11. **FGS specialUse**: политика Google Play не подходит; для внутреннего
    распространения нужна юридическая/ИТ-проверка.
12. **Ограниченная история**: в Room хранятся последние сообщения snapshot + 400
    в ленте UI; полная история доступна только через API и в UI не догружается.

## 11. Контракт и источники

- `docs/11-v2-changes.md` — Android: QR, распространение, без биометрии; закрепления,
  «Избранное» не архив.
- `protocol/openapi.yaml` — `/chats`, `/chats/{id}/messages`, `/read`, `/pin`,
  `/users`, `/sync`, `/snapshot`, коды `SNAPSHOT_REQUIRED`, `PIN_LIMIT_REACHED`,
  `IDEMPOTENCY_MISMATCH`, идемпотентность `client_msg_id`.
- `protocol/asyncapi.yaml` — `hello`, `event`, `subscribe`, `ping/pong`, коды
  4401/4403, типы `message.*`, `chat.*`, `read.updated`.
- `protocol/README.md` — общая проза контракта и ограничения v2.
- `docs/02-architecture.md` — Kotlin/Compose, Room, FGS, pinning.
- `docs/05-platforms.md` — Android 10+, FGS, ZXing, Wi-Fi, тестирование.

Протокол — черновик. Перед реализацией files/tasks/RDP синхронизировать детали с W1
и общие фикстуры — с desktop.

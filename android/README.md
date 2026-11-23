# LanChat Android (W8)

Android-клиент LanChat: Kotlin + Jetpack Compose, minSdk 29 (Android 10), targetSdk 36,
JDK 21. Без Google Play Services, Firebase и FCM. UI только на русском, биометрии нет.

**Статус:** скелет, проверенный сборкой. Изначально Android SDK в окружении не было;
для валидации был временно установлен JDK 21 + Android SDK 36. Успешно прошли
`:app:compileDebugKotlin`, `:app:testDebugUnitTest` (7 тестов), `:app:assembleDebug`
и `:app:lintDebug` (остались только информационные предупреждения о версиях
зависимостей и о v26-каталоге adaptive icon, который нужен AAPT).
Debug APK собран, но в репозиторий не входит (`app/build/` в `.gitignore`).
Проверки на реальном устройстве/эмуляторе, release-подпись и CI не делались.

## 1. Что реализовано

- Gradle Kotlin DSL: `settings.gradle.kts`, корневой `build.gradle.kts`,
  `gradle.properties`, `app/build.gradle.kts`, wrapper Gradle 8.11.1.
- Зависимости: Compose BOM, Material 3, Activity Compose, OkHttp, Room (пока только
  зависимость), DataStore, WorkManager, ZXing embedded (без GMS).
- `PairingScreen`: инструкция «desktop → Подключить Android → QR», сканирование QR,
  сохранение host/fingerprint/одноразового токена, экран «Подключитесь к Wi-Fi» и
  повторный redeem. QR можно сканировать без Wi-Fi.
- `LoginScreen` — резервный вход по адресу сервера, отпечатку CA, логину и паролю.
  Пароль не сохраняется.
- `ChatListScreen` — заглушка списка чатов, состояние Wi-Fi/LAN, предупреждение об
  отключённых уведомлениях, выход.
- `ApiClient` (OkHttp): `GET /api/v1/health`, `POST /api/v1/auth/login`,
  `POST /api/v1/auth/pairing/redeem`, `POST /api/v1/auth/logout`,
  WebSocket `wss://…/api/v1/ws`.
- TLS pinning по SHA-256 отпечатку из QR: собственный `X509TrustManager`, проверка
  цепочки и сроков сертификатов; системный trust store не используется.
- `PairingStore`: DataStore для конфигурации, токены шифруются AES/GCM ключом
  Android Keystore. Backup приложения выключен.
- `ChatService`: foreground service типа `specialUse`, постоянное WS-соединение,
  app-level ping, reconnect с backoff (1/2/5/10/30 с), уведомления «Сообщения»,
  «Задания», «Сервис», действие «Остановить».
- `BootReceiver`: автозапуск после `BOOT_COMPLETED`/обновления APK, с обработкой
  запрета старта FGS и WorkManager-фолбэком.
- `ChatSyncWorker`: периодическая проверка доступности сервера раз в 15 минут
  (не real-time; TODO — заменить на `/sync` + Room).
- `NotificationChannels`: три канала, русские названия.
- Выход: локальная очистка сессии + best-effort `POST /auth/logout` (если есть
  Wi-Fi/LAN); серверная сессия отзывается, когда сервер доступен.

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
│   └── src/main/
│       ├── AndroidManifest.xml
│       ├── java/com/lanchat/android/
│       │   ├── LanChatApp.kt, MainActivity.kt, AppViewModel.kt
│       │   ├── data/   ApiClient, Models, PairingPayload, PairingStore,
│       │   │           TokenCipher, TlsPin, ApiException
│       │   ├── net/    LanNetwork (только Wi-Fi/Ethernet)
│       │   ├── service/ ChatService, BootReceiver, ServiceController,
│       │   │           ChatSyncWorker, NotificationChannels
│       │   └── ui/     AppRoot, PairingScreen, LoginScreen, ChatListScreen,
│       │               Components, theme/
│       └── res/        строки (ru), тема, иконки, network_security_config
├── app/src/test/java/.../PairingPayloadTest.kt
└── README.md
```

## 3. Сборка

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

Debug APK: `app/build/outputs/apk/debug/app-debug.apk`.
Юнит-тесты парсера QR/адреса: `./gradlew :app:testDebugUnitTest`.

Release-сборка требует keystore в CI/secrets (`signingConfig` намеренно не добавлен).
`isMinifyEnabled` пока `false`; правила ProGuard заготовлены.

## 4. Распространение APK

- Google Play и MDM **не требуются**. Подходит GitHub Releases или ссылка на облачный
  диск/внутренний файловый сервер.
- Публиковать: APK + `SHA256SUMS` + release notes. Пользователь сверяет SHA-256 и,
  желательно, подпись APK:

```bash
sha256sum LanChat-0.1.0.apk
# сравнить с SHA256SUMS из релиза

$ANDROID_HOME/build-tools/36.0.0/apksigner verify --print-certs LanChat-0.1.0.apk
```

- Установка: `adb install -r LanChat-0.1.0.apk` или файловый менеджер. Android
  предупредит о «неизвестном источнике» — это ожидаемо для sideload.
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
  ограничение скелета. Если Wi-Fi без интернета, а мобильная сеть остаётся
  default-сетью Android, запросы блокируются; для такого сценария нужен
  `bindProcessToNetwork`/отключение мобильных данных (см. TODO).
- Если Wi-Fi ещё нет, показывается «Подключитесь к Wi-Fi» и кнопка повтора redeem.
- Если QR-токен истёк (примерно 10 минут), нужен новый QR из desktop.
- AP isolation на Wi-Fi не даст телефону увидеть сервер; это настройка сети.
- После перезапуска приложения сохранённый QR и адрес остаются в DataStore.
- Резервный вход по логину/паролю требует адрес сервера и 64-hex отпечаток CA.

## 6. Foreground service и ограничения OEM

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
  включается WorkManager-фолбэк.
- Xiaomi/Huawei/Samsung и др. могут убивать процесс: нужны автозапуск, отключение
  агрессивной экономии батареи, разрешение фоновой работы. Без FCM **нельзя
  гарантировать real-time при убитом приложении**; WorkManager раз в 15 минут — не
  замена push.
- Doze и DND ОС могут подавить уведомления; badge/in-app остаются.
- `specialUse` — постоянное соединение; таймаута 6 часов, как у `dataSync`, нет, но
  поведение конкретного OEM нужно проверять на устройствах.

## 7. Безопасность

- Pinning: CA/leaf fingerprint из QR; при handshake проверяются отпечаток, сроки и
  подписи цепочки. Hostname verification OkHttp не отключается — SAN сертификата
  должен содержать IP/DNS сервера. Если QR пиннит CA, сервер обязан присылать
  цепочку с этим CA; при цепочке только из leaf пин CA не совпадёт.
- При ротации сертификата нужен новый QR/re-pair; это ожидаемо.
- Access/refresh/pairing-токены шифруются AES-GCM ключом Android Keystore; в DataStore
  лежит только ciphertext. Backup выключен.
- Пароль не пишется на диск, не попадает в состояние Compose (`remember`, не
  `rememberSaveable`) и не логируется.
- `usesCleartextTraffic=false`, network security config запрещает cleartext.
- Логи не содержат токенов/паролей. Сообщения в уведомлениях не раскрываются:
  показывается «Новое сообщение».
- Биометрия не используется; device lock — на усмотрение ОС.

## 8. Что не сделано / TODO

- Room-кэш не подключён: зависимость есть, но Entity/Dao/Database и миграции не
  реализованы. Список чатов — заглушка.
- Нет sync/outbox: `since_seq` в WS subscribe захардкожен `0`, `/sync`, `/snapshot`,
  `last_seq`, `server_epoch` не реализованы.
- Нет refresh-токена: истёкший access-токен приводит к уведомлению «Требуется
  повторный вход», автоматического `/auth/refresh` нет. При WS close 4401/4403
  локальная сессия очищается, пользователь входит заново.
- Нет отправки сообщений, истории, файлов, SAF, скачивания, «Избранного», заданий,
  закреплённых чатов, RDP (RDP — desktop).
- Нет обработки Android 17 (API 37) runtime-permission на локальную сеть. При target 36
  сейчас ожидается неявный grant, но это надо проверить на практике.
- Нет встроенного обновления APK/FileProvider/проверки подписи в приложении.
- Нет экрана сессий/отзыва устройства, смены пароля, профиля.
  `must_change_password=true` показывается предупреждением, но сменить пароль
  можно только в desktop.
- Нет instrumented/e2e-тестов и CI workflow; unit-тесты парсера QR/адреса есть
  (7 тестов). Signing config не добавлен.
- Нет deep link из уведомления в конкретный чат (открывается главный экран).
- Нет обработки AP isolation, mDNS discovery (только QR/ручной ввод), enterprise Wi-Fi.
- Нет явного binding сокетов к Wi-Fi (`bindProcessToNetwork`): используется
  активная сеть Android, поэтому сценарий «Wi-Fi без интернета + мобильная сеть
  default» требует доработки.
- WorkManager-фолбэк проверяет только `/health`, не синхронизирует сообщения.
- QR-экран использует `zxing-android-embedded` с Activity; на некоторых OEM возможны
  особенности ориентации/камеры — тестировать на реальных устройствах.
- FGS `specialUse` и sideload требуют проверки политики компании; Google Play не
  цель.

## 9. Риски

1. **Проверена только debug-сборка**: `compileDebugKotlin`, unit-тесты, `assembleDebug`
   и `lintDebug` прошли на временном JDK 21 + SDK 36. Release/R8, подпись, установка
   на реальные устройства и OEM-прошивки не проверялись. Версии зависимостей
   зафиксированы стабильные, но при обновлении Gradle/AGP возможны миграции.
2. **TLS/pinning**: сертификат должен содержать SAN с IP/DNS, по которому идёт
   подключение; иначе OkHttp отклонит hostname. Смена IP сервера/CA → re-pair.
3. **Wi-Fi/LAN**: AP isolation, несколько VLAN, VPN, captive portal и мобильный
   интернет — частая причина «сервер не найден». Приложение намеренно не ходит через
   cellular. Если сервер присылает только leaf-сертификат без CA, пиннинг CA из QR
   не сработает — это нужно согласовать с W1/сервером. Отдельный случай — Wi-Fi без
   интернета при активной мобильной сети: нужен binding к Wi-Fi, иначе Android может
   оставить default-сетью cellular, и приложение честно покажет «нет Wi-Fi/LAN».
4. **OEM-агрессия**: FGS может быть убит; real-time без FCM не гарантируется.
   Требуется инструкция по автозапуску и батарее для Xiaomi/Huawei/Samsung.
5. **Уведомления**: отказ в `POST_NOTIFICATIONS` скрывает FGS-уведомление; остаётся
   предупреждение в приложении, но пользователь может не увидеть новые сообщения.
6. **Android 17 local network permission**: target 36 может получить неявный grant,
   но при следующем повышении target приложение без разрешения потеряет доступ к LAN.
7. **Токены**: Keystore-ключ может быть инвалидирован (сброс блокировки/restore);
   тогда сессия пропадает, нужен повторный вход. Это осознанный выбор.
8. **QR-токен TTL 10 минут**: сотрудник может не успеть подключиться к Wi-Fi; нужен
   новый QR. UI это объясняет, но UX требует доработки (например, авто-retry при
   появлении Wi-Fi). Если ответ redeem потерян после инвалидации токена, повтор
   вернёт «уже использован» — нужен новый QR.
9. **Room-заглушка**: без кэша приложение не работает офлайн, хотя требование «офлайн
   кэш» заявлено в документации.
10. **FGS specialUse**: политика Google Play не подходит; для внутреннего распространения
    нужна юридическая/ИТ-проверка. На API 34+ обязательны permission и property —
    они добавлены, но поведение на конкретных прошивках не проверено.

## 10. Контракт и источники

- `docs/11-v2-changes.md` — Android: QR, распространение, без биометрии.
- `docs/05-platforms.md` — Android 10+, FGS, ZXing, Wi-Fi, тестирование.
- `docs/02-architecture.md` — Kotlin/Compose, Room, FGS, pinning.
- `protocol/README.md` — `/auth/login`, `/auth/pairing/redeem`, `/health`, WS,
  `lanchat://host:port?fp=…&pair=…&v=2`, коды 4401/4403, TTL 10 минут,
  `X-Protocol-Version: 2`.

Протокол — черновик. Перед реализацией sync/files/tasks синхронизировать детали с W1
и общие фикстуры — с desktop.

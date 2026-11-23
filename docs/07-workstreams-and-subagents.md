# 07. Потоки работ и параллельные субагенты

## 1. Принцип

Проект режется не по «слоям» (все пишут всё), а по **вертикальным потокам с чётким контрактом и владением файлами**. Параллелизм возможен только там, где:

1. есть замороженный контракт (API/схема/события);
2. у каждого субагента — своя директория;
3. есть тесты/фикстуры, по которым можно проверить работу без другого потока;
4. есть интегратор, который принимает решения по спорным местам.

Иначе получится «шесть агентов переписывают один файл» и неделя merge-конфликтов.

## 2. Потоки

| ID | Поток | Владелец (профиль) | Владеет файлами | Выход |
|---|---|---|---|---|
| W0 | Product/UX | PM/UX | `docs/01`, `docs/04`, `design/` | Сценарии, экраны, критерии, словарь полей |
| W1 | Protocol/contracts | Backend lead | `protocol/`, `tests/contract/` | OpenAPI, AsyncAPI, ошибки, фикстуры, версия |
| W2 | Server core/auth/admin | Backend | `server/internal/auth`, `users`, `admin`, `settings`, `audit`, `db`, `migrations/` | Вход, RBAC, пользователи, справочники, настройки, аудит |
| W3 | Server messaging/sync/ws | Backend | `server/internal/chats`, `messages`, `events`, `ws`, `presence` | Чаты, сообщения, события, reconnect |
| W4 | Server storage/retention | Backend/storage | `server/internal/files`, `storage`, `cleanup`, `backup` | Загрузка, квота, очистка, tombstone, отчёты |
| W5 | Server tasks/notifications | Backend | `server/internal/tasks`, `notifications` | Задания, статусы, напоминания, аудит |
| W6 | Desktop modern (Qt6) | C++/Qt6 | `desktop/src/platform`, `desktop/packaging`, `resources/` | Трей, TLS, updater, installer Win10/11/Linux |
| W7 | Desktop UI/core | C++/Qt | `desktop/src/ui/{chat,files,tasks,admin}`, `core`, `models` | Вход, чаты, файлы, задания, админка, pins |
| W8 | Android | Android | `android/` | Auth, QR, чаты, файлы, FGS, задания, APK |
| W9 | QA/automation | QA | `tests/`, `tools/`, `fixtures/` | Contract, integration, property, E2E, нагрузка |
| W10 | DevOps/release | DevOps | `deploy/`, `.github/`, `packaging/` | CI, systemd, installers, signing, GitHub/cloud APK |
| W11 | Security/UX review | Security/UX | отчёт + назначенные фиксы | Threat model, аудит, pen-test, RDP/QR чек-лист |
| W12 | Legacy Win7 (Qt5) | C++/Qt5 | `legacy-win7/` | Базовый клиент и отдельный installer |
| W13 | Integrations | Fullstack | `desktop/src/support`, `server/internal/support`, `server/internal/pairing` | RDP launch, QR pairing, pins |
| W14 | Integrator | Тимлид | `protocol/`, `migrations/`, merge | Контракт, merge, решения, релиз |

W14 — не «ещё один субагент», а человек/лид, который принимает решения и мержит. Без него параллельная работа разваливается.

## 3. Зависимости

```
W0 ──► W1 ──► W2 ──► W3 ──► W7 ──► W4 ──► W5 ──► W9 ──► W11
       │       │       │       │
       │       └──────► W8 ◄────┘
       ├──────────────► W6 (modern)
       ├──────────────► W12 (legacy Win7)
       └──────────────► W13 (RDP/QR/pins)
W10 (CI) ── с самого начала, независимо
W9 (harness) ── с начала, параллельно
```

- W1 — блокер для сервера, desktop и Android. Начинать первым.
- W6 (трей/TLS/установщик) можно делать на mock-сервере.
- W7 (UI) можно делать на фикстурах, пока W3 не готов.
- W8 (Android) можно делать на mock-сервере после W1.
- W4 (storage) можно начинать с симуляции/тестов, не дожидаясь UI.
- W5 (tasks) зависит от W3 (карточка в чате) и W1.

## 4. Параллельные батчи

### Батч A — спайки и контракт (недели 1–2)

| Агент | Задача | Выход |
|---|---|---|
| A1 (W0) | Сценарии, wireframes, словарь полей, acceptance | `docs/01`, `docs/04`, `design/` |
| A2 (W1) | OpenAPI/AsyncAPI v0, события, ошибки, фикстуры | `protocol/` |
| A3 (W6) | Modern Qt6-спайк: Win10/11/Linux, трей, TLS, установщик, замер | Отчёт + прототип |
| A4 (W8) | Android-спайк: FGS, WS, QR-пейринг без Wi-Fi, TLS pinning | Отчёт + прототип |
| A7 (W12) | Win7 legacy Qt5-спайк: сборка, отдельный installer, KB | Отчёт + прототип |
| A8 (W13) | RDP-запуск `mstsc`/`xfreerdp`, аудит, pins | Отчёт |
| A5 (W4) | Симуляция квоты/очистки, property-тесты | Отчёт + тесты |
| A6 (W10) | CI-скелет, сборка сервера, линтеры | `.github/`, `deploy/` |

Все 6 — независимы. Не запускать production-код до review W1/W0.

### Батч B — фундамент (недели 3–6)

| Агент | Задача | Зависит от |
|---|---|---|
| B1 (W2) | Auth, bootstrap, пользователи, RBAC, аудит | W1 |
| B2 (W3) | Чаты, сообщения, events, WS, sync | W1, B1 (частично) |
| B3 (W6) | Трей, autostart, single instance, TLS, updater v0 | W1, A3 |
| B4 (W7) | Вход, список чатов, лента, composer на фикстурах | W1, B3 |
| B5 (W8) | QR-пейринг, чаты, Room, outbox на mock | W1, A4 |
| B6 (W9) | Contract/integration harness, фикстуры | W1 |
| B7 (W12) | Legacy Win7: вход, чаты, трей на mock | W1, A7 |

Максимум 4–5 coding-агентов одновременно. W2 и W3 могут быть одним агентом, если команда маленькая; тогда батч длиннее.

### Батч C — файлы и задания (недели 7–10)

| Агент | Задача | Зависит от |
|---|---|---|
| C1 (W4) | Production upload/download, Q+E, 00:00 reset, force cleanup, диск-гард | W2 |
| C2 (W7) | Files UI, «Избранное», прогресс, админ-хранилище | C1, B4 |
| C3 (W5) | Tasks API, auto-assignee, offline, права, аудит | B2 |
| C4 (W7) | Tasks UI, форма, цвета, список, pins | C3, B4 |
| C5 (W8) | Files, FGS, notifications, QR redeem | B5, C1 |
| C6 (W9) | Retention property tests, chaos | C1 |
| C7 (W11) | Threat model, authz checklist | W1 |

Здесь начинается самое ценное параллельное окно: сервер storage и tasks независимы, desktop UI делится на files/tasks, Android — на files/notifications. C6/C7 — тесты/ревью, не конкурируют за production-файлы; одновременно держим 4–5 coding-агентов, остальные — в очереди.

Важно: W7 может делать files и tasks **последовательно в разных поддиректориях**, но не двум агентам одновременно в `desktop/src/ui`. W6 владеет `desktop/packaging`, W10 — серверным/релизным `packaging` и signing; W1 — `protocol/`, W9 — `tests/` (W1 не пишет тесты W9, W9 не меняет контракт).

### Батч D — интеграция и hardening (недели 11–14)

| Агент | Задача |
|---|---|
| D1 (W8) | Android tasks, long-press, статусы, APK GitHub/cloud |
| D2 (W7) | Полировка modern, ошибки, пустые состояния, RDP-меню |
| D7 (W12) | Legacy Win7: базовые файлы/задания, отдельный installer |
| D8 (W13) | Pins sync, QR edge cases, RDP audit |
| D3 (W5) | Reminders/overdue, notification dedupe |
| D4 (W10) | Installers, signing, update manifest, rollback |
| D5 (W9) | E2E, load 200 users, power-loss, disk-full |
| D6 (W11) | Security review, pen-test, fixes |

После батча D — freeze, пилот, только bugfix.

## 5. Правила для субагентов

1. **Контракт раньше кода.** Нельзя менять API/схему/события без W1 и интегратора. Изменение — отдельный PR с версией/совместимостью.
2. **Один владелец на директорию/поддиректорию.** Два агента не редактируют один файл. Общие файлы (`protocol/`, миграции, UI-kit, packaging) — только владелец. W7 делит UI на chat/files/tasks/admin; W6 и W10 не делят `packaging`.
3. **Worktree на поток.** Каждый агент работает в своём git worktree; merge — через интегратора.
4. **Контекст-пакет.** В промпт: цель, документы, контракт, owned paths, non-goals, тесты, формат отчёта. Субагент не помнит предыдущие сессии.
5. **Тесты — часть задачи.** Без тестов/фикстур работа не принимается. Минимум: unit + contract/integration для своего слоя.
6. **Миграции — только W2/интегратор.** Остальные присылают предложение, не правят `migrations/`.
7. **Секреты — никогда.** Никаких signing keys, production CA, паролей в промптах/репозитории. Тестовые сертификаты — отдельно.
8. **Не расширять скоуп.** Если нужна новая фича — вопрос интегратору/W0, не «допишу по пути».
9. **Максимум 4–6 агентов.** Больше — очередь на review и конфликты; параллелизм не равен скорости.
10. **Ежедневная интеграция.** Короткий merge-окно, зелёный CI, обновление changelog/decision log.
11. **Feature flags.** Крупные фичи — за флагом, чтобы не ломать пилот.
12. **Security review в середине**, не только в конце.

## 6. Шаблон промпта

```text
Ты — субагент потока <W#>, работаешь в <worktree>.

Контекст проекта:
- Прочитай: README.md, docs/01, docs/02, docs/03, docs/04, protocol/README.md.
- Твоя зона: <директории>.
- Не трогай: <директории/файлы>.
- Контракт: <ссылка на OpenAPI/AsyncAPI/схему>.
- Зависимости: <что уже готово/моки>.

Цель:
<одна конкретная измеримая цель>

Выход:
- код в <пути>;
- тесты <команда>;
- документация/миграция/фикстуры;
- отчёт: что сделано, что не сделано, риски, как проверить.

Acceptance:
<3–7 критериев>

Ограничения:
- не менять публичный контракт без W1;
- не менять миграции;
- не добавлять зависимости без обоснования;
- не коммитить секреты;
- придерживаться стиля проекта.

В конце: список изменённых файлов, команды тестов, известные ограничения.
```

## 7. Примеры промптов

### 7.1 W4 — storage/retention

```text
Цель: реализовать серверный модуль квоты и очистки по docs/03.
Зона: server/internal/files, storage, cleanup; тесты рядом.
Не трогай: migrations (предложи), protocol, desktop, android.
Сделай:
1) upload_sessions с резервом квоты и диска;
2) завершение upload с SHA-256 и атомарным rename;
3) ежедневный job 00:00 + catch-up + DST;
4) Q+E: в течение дня — force cleanup до Q+E; в 00:00 — target Q и freed≥C;
5) «Избранное» не protected; защищены только active tasks; tombstone/cleanup_runs;
6) property-тесты и crash-injection.
Acceptance: docs/03 §14; тесты `go test ./internal/storage/...`.
```

### 7.2 W7 — desktop UI

```text
Цель: экран чата и список чатов в стиле Telegram, без блокировки UI.
Зона: desktop/src/ui, models; тесты desktop/tests.
Контракт: protocol/README.md, фикстуры tests/fixtures.
Сделай: виртуализированный список, пузыри, composer, вложения, прогресс, пустые состояния, ошибки.
Не трогай: platform (W6), server, protocol.
Acceptance: 10k сообщений скроллятся без фризов; память <150 МБ; клавиатура.
```

### 7.3 W8 — Android FGS

```text
Цель: foreground service с WebSocket и уведомлениями без FCM.
Зона: android/app/src/main/...; не трогай desktop/server.
Сделай: specialUse FGS, канал сервиса, reconnect, boot receiver, POST_NOTIFICATIONS, WorkManager fallback.
Тест: Android 10/13/15, 8 часов экрана off, перезагрузка.
Acceptance: сообщение приходит при свернутом приложении; батарея не убивает за смену; понятный fallback.
```

## 8. Интеграция и merge

Порядок:

1. `protocol/` — W1, review W2/W7/W8.
2. Миграции/схема — W2/W12.
3. Серверные модули — W2/W3/W4/W5, каждый с тестами.
4. Desktop platform — W6, затем UI — W7.
5. Android — W8, после стабильного контракта.
6. QA/DevOps — параллельно, финальная матрица.

Правила merge:

- Маленькие PR, один поток — один PR.
- CI обязателен; падает — не мержим.
- Конфликт в общем файле решает владелец, не «кто первый».
- После merge — smoke на двух клиентах и сервере.
- Раз в день — интеграционная сборка; перед вехой — freeze.

## 9. Definition of Done

- Код соответствует контракту и стилю.
- Unit + contract/integration тесты; для UI — smoke/ручной чек-лист.
- Обработка ошибок/пустых состояний/offline.
- Права проверены на сервере, не только в UI.
- Логи без секретов; аудит для админ/задач.
- Документация/миграция/фикстуры обновлены.
- Нет новых предупреждений линтера/критичных TODO.
- Проверено на целевой платформе (Win10/11 + Linux для modern, Win7 для legacy, Android 10 для Android).
- Отчёт: что сделано, как проверить, риски.

## 10. Антипаттерны

- **Много агентов на старте.** Сначала контракт и спайки, потом массовая параллель.
- **Параллельные миграции.** Один владелец схемы.
- **Агент «сам придумал API».** Контракт — W1.
- **Один общий UI-файл на всех.** Разделять по экранам/компонентам.
- **Нет интегратора.** Merge-конфликты и «каждый прав».
- **Фоновые агенты без учёта.** Ведите список сессий/веток; иначе потерянные изменения.
- **Игнор legacy Win7 до конца.** Отдельный спайк/feature-freeze; modern не должен тянуть Qt5-ограничения.
- **Security в конце.** Угрозы и authz — с первого спринта.
- **«Потом напишем тесты».** Для квоты/прав/синхронизации — сразу.

## 11. Инструменты OpenCode

- `subagent` с `agent=general` — реализация/исследование; `agent=explore` — быстрый поиск по коду, не реализация.
- `background=true` — для независимых спайков/исследований; не для задач, где нужен немедленный review.
- `worktree_create` — отдельная ветка/директория на поток; `session_move` — если worktree становится основной рабочей директорией.
- Перед запуском субагента: создать worktree, положить контекст-пакет, указать owned paths.
- После завершения: review diff, тесты, merge; не запускать следующий батч на той же директории без merge.

## 12. Немедленный следующий батч

1. **A1 (W0):** финализировать сценарии и экраны чата/задания/хранилища; ответить на вопросы.
2. **A2 (W1):** OpenAPI/AsyncAPI v0 + фикстуры; review.
3. **A3 (W6):** modern Qt6-спайк Win10/11/Linux.
4. **A4 (W8):** Android FGS/QR без Wi-Fi/WS.
5. **A5 (W4):** Q+E/force cleanup/00:00 reset + property-тесты.
6. **A6 (W10):** CI-скелет и сборка сервера.
7. **A7 (W12):** Win7 legacy Qt5-спайк + отдельный installer.
8. **A8 (W13):** RDP launch/аудит + pins.

После батча A — старт батча B; стек уже зафиксирован (Qt6 + Qt5 legacy + Kotlin + Go).

## 13. Координация

- 15-минутный daily: что готово, что блокирует, какие контракты меняются.
- Decision log: каждое изменение API/схемы/ролей — с датой и причиной.
- Один интеграционный стенд в LAN (сервер + Win7 + Win10 + Android).
- Релизный чек-лист: версия, миграции, backup, подпись, checksums, changelog, rollback.
- Пилот — отдельный поток обратной связи, не «ещё одна фича».

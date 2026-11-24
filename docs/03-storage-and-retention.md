# 03. Файлы, квота и очистка (v2)

Версия v2.1: «Избранное» — не архив; задания и их файлы **не защищены** от автоочистки; есть Q+E; отдельно действует ежегодная чистка текста.

## 1. Требования

- Базовая квота сервера Q, например **10 ГБ**.
- Дополнительная дневная квота E, по умолчанию **3 ГБ**, настраивается админом (можно 0).
- В течение дня файлы могут занимать до **Q + E**, чтобы дожить до конца дня.
- Если загрузка превышает Q + E — принудительно удаляются самые старые незащищённые файлы; если места всё равно нет — загрузка отклоняется.
- В **00:00** по часовому поясу сервера дневная надбавка сбрасывается: занятость возвращается к Q, освобождается минимум C (очищаемый объём, по умолчанию 1 ГБ), если это возможно.
- Q, E и C настраиваются администратором через клиент.
- «Избранное» **не защищено** от автоочистки. Это сервис пересылки телефон↔компьютер, не архив.
- Файлы заданий и «Избранного» **не защищены** от автоочистки; защищённых классов файлов нет.
- Проверка свободного места — ежедневно в 00:00 + защита при каждой загрузке.

## 2. Термины

| Термин | Обозначение | Значение |
|---|---|---|
| Базовая квота | `quota_bytes` Q | Постоянный лимит, по умолчанию 10 ГБ |
| Дневная надбавка | `daily_extra_quota_bytes` E | По умолчанию 3 ГБ; действует до ближайшего 00:00 |
| Дневной лимит | `quota_effective_today` | Q + E |
| Очищаемый объём | `cleanup_bytes` C | Минимум, который освобождается в 00:00 при превышении Q; по умолчанию 1 ГБ |
| Занято | `used_bytes` | Сумма физических blob'ов с активными ссылками |
| Резерв | `reserved_bytes` | Незавершённые загрузки |
| Эффективно занято | `effective_used` | `used + reserved` |
| Защищено | `protected_bytes` | Всегда 0; legacy-поле оставлено для совместимости |
| Свободно | `disk_free` | Реальное свободное место ФС |
| Резерв диска | `disk_reserve` | `max(1 ГБ, 10% тома)` |

В UI показываем «ГБ», внутри байты. **1 ГБ = 1024³ байт**.

**Что входит в квоту:** оригинальные вложения. **Не входит:** превью, аватары, БД, temp, backup, логи. Они учитываются в `disk_free` и мониторинге; превью удаляется вместе с оригиналом.

## 3. Модель данных

```
blobs
  id, sha256, size, path, created_at
  ref_count, protected_ref_count, deleted_at

attachments
  id, message_id, blob_id, filename, mime, size
  uploaded_by, linked_at, created_at
  deleted_at, deleted_reason

attachment_refs
  id, attachment_id
  ref_type          -- message | saved | task | task_source
  ref_id, user_id, created_at, revoked_at

saved_items
  id, user_id, message_id NULL, attachment_id NULL, created_at

task_attachments
  task_id, attachment_id, created_at

upload_sessions
  id, user_id, filename, size, sha256, mime
  temp_path, received_bytes, reserved_bytes
  created_at, expires_at, status

cleanup_runs
  id, trigger, started_at, finished_at
  usage_before, usage_after, freed_bytes
  deleted_count, status, error, details_json
```

Ссылки:

- Сообщение — `message`.
- «Избранное» — `saved`; **не увеличивает** `protected_ref_count`, только `ref_count`.
- Активное задание — `task`; вложение исходного сообщения — `task_source`; это ACL-ссылки, **не protected**.
- Удаление ссылки — `revoked_at`, пересчёт счётчиков.

Инварианты:

```
used_bytes = SUM(blobs.size) WHERE deleted_at IS NULL AND ref_count > 0
protected_bytes = SUM(blobs.size) WHERE deleted_at IS NULL AND protected_ref_count > 0
ref_count = COUNT(active attachment_refs)
protected_ref_count = 0  // ни один класс вложений не защищён
physical delete: ref_count = 0 AND protected_ref_count = 0
```

`protected_ref_count` — подмножество `ref_count`. Счётчики сверяются ежедневно; расхождение > 1 МБ — алерт.

## 4. Загрузка

### 4.1 Начало

`POST /api/v1/uploads`:

```json
{ "filename": "отчёт.pdf", "size": 104857600, "sha256": "…", "mime": "application/pdf" }
```

Под storage-lock/транзакцией:

1. Проверить пользователя, лимит файла, MIME/расширение.
2. `effective_used + size > Q + E`?
   - запустить принудительную очистку `needBytes=size` до `used + size <= Q + E`;
   - если не удалось — `507 QUOTA_EXCEEDED`.
3. `disk_after = disk_free - size - disk_reserve - reserved_disk_bytes`; если < 0 — `507 DISK_FULL`.
4. Создать `upload_session`, `reserved += size`, вернуть `upload_id`, chunk 4 МБ, TTL 24 ч.

`Q + E` должно помещаться на диск с запасом; админ видит предупреждение, если `Q + E > 80%` тома.

### 4.2 Чанки

- `PUT /uploads/{id}` с `Content-Range`; проверка offset и `received + chunk <= declared_size`.
- Повтор чанка идемпотентен (`204`).
- `HEAD` — прогресс; `DELETE` — отмена и освобождение резерва.
- Просроченные сессии чистятся каждые 15 минут и при старте.

### 4.3 Завершение

1. Проверить размер/SHA-256; ошибка — `422`, temp удалить, резерв освободить.
2. `rename` в `blobs/...`, `fsync`.
3. Создать blob/attachment (`uploaded_by`, `linked_at=NULL`); **резерв сохраняется до привязки**.
4. Вернуть `attachment_id`; клиент привязывает к сообщению/заданию в течение 24 ч.
5. При привязке проверить владельца/непривязанность/complete; создать ref, `linked_at`, уменьшить резерв, увеличить `used`.

Непривязанное вложение через 24 ч удаляется; резерв не течёт. Чужой `attachment_id` привязать нельзя.

### 4.4 Ограничения

- Максимальный файл 2 ГБ (настраивается; не больше Q).
- 3 одновременных загрузки и `max_reserved_bytes_per_user` (рекомендуется 25% Q).
- Имя санитизируется для БД и `Content-Disposition` (CR/LF/кавычки/Unicode); путь не из имени.
- HTML/SVG не рендерятся inline; опасные расширения — предупреждение/блокировка админом.
- ClamAV опционален.
- Превью — с лимитом пикселей, защита от decompression bomb.

## 5. Дневная квота и очистка

### 5.1 Расписание

- 00:00 по IANA-зоне сервера.
- При старте — catch-up, если полночь прошла; один запуск.
- DST/смена зоны — один корректный запуск.
- Дневная надбавка E действует до 00:00; после очистки снова Q.

### 5.2 Кандидаты

Удаляем **blob**, не отдельное вложение:

- `ref_count > 0`, `protected_ref_count = 0`, `deleted_at IS NULL`.
- Сортировка по самому старому активному `attachment_refs.created_at`.
- Удаление blob'а tombstone'ит все его attachments и отзывает все refs; физические байты освобождаются один раз.
- Blob с protected ref (активное задание) не кандидат.
- «Избранное» — кандидат, потому что `saved` не protected.
- Пересылка шарит blob; удаление tombstone'ит все копии. Независимые загрузки не дедуплицируются.

### 5.3 Ежедневная очистка 00:00

```
runScheduledCleanup(now):
  lock storage
  cleanupExpiredUploads(15m/24h)
  usage = recompute()
  before = usage.used
  freed = 0

  if usage.used > Q:
      evictUntil(needBytes=0, target=Q, minFreed=C)
      if usage.used - freed > Q:
          alertAdmin("Недостаточно незащищённых файлов")

  if usage.disk_free < disk_reserve:
      evictForDiskPressure(targetFree=disk_reserve)

  cleanupUnlinkedAttachments(24h)
  cleanupOrphans(24h)
  reconcileCounters()
  recordRun("scheduled", before, after, freed)
  scheduleNextMidnight()
  unlock storage

evictUntil(needBytes, target, minFreed):
  // target — Q для 00:00, Q+E для дневной загрузки
  while candidates:
      blob = oldestCandidate()             // protected_ref_count = 0
      if blob is null: break
      freed += deleteBlobAndRefs(blob)
      if freed >= max(minFreed, needBytes) AND (usage.used - freed + needBytes) <= target:
          break
```

- В 00:00 `target=Q`, `minFreed=C`; если used уже ≤ Q — очистка не нужна.
- Если used > Q, удаляем до `used <= Q` и минимум C (если хватает кандидатов).
- E не участвует в цели 00:00: надбавка сгорает.
- `reserved` не участвует в плановом eviction; незавершённая загрузка не удаляет чужое.
- Если protected > Q — очистка останавливается, алерт, новые загрузки блокируются.

### 5.4 Принудительная очистка при загрузке

- Если `used + size > Q + E`, запускаем `evictUntil(needBytes=size, target=Q+E, minFreed=0)`.
- Удаляем только столько старых файлов, сколько нужно, чтобы новая загрузка влезла; C здесь не минимум.
- Если кандидатов нет — `507 QUOTA_EXCEEDED`, загрузка не начинается.
- Ждём до 10 с; если очистка идёт дольше — `503 CLEANUP_IN_PROGRESS` + `Retry-After`; очистка продолжается в фоне.
- «Избранное» может быть удалено в этом процессе; UI предупреждает заранее.

### 5.5 Ручной запуск

Админ может «Очистить сейчас»: тот же алгоритм, `trigger=manual`, подтверждение. Protected задания не удаляются; админ может снять защиту/закрыть задание отдельной операцией с аудитом.

## 6. Защита диска

- `disk_free` проверяется при каждой загрузке; резерв `max(1 ГБ, 10%)`.
- `Q + E` + backup + запас ≤ ёмкость; иначе админ-UI не даёт сохранить настройки.
- Отдельный раздел/LVM; Q+E ≤ 80% тома.
- При `disk_free < 15%` — warning; при `< disk_reserve` — disk-pressure очистка (не привязана к Q) и алерт.
- Disk-pressure удаляет старейшие незащищённые blob'ы до резерва или до отсутствия кандидатов.
- Inode-мониторинг; backup на другом диске; temp/orphans чистятся.
- При `disk_free < disk_reserve` новые загрузки запрещены, даже если Q+E свободна.

## 6.1 Ежегодная чистка истории сообщений

- 1 января в 00:00 по часовому поясу сервера.
- В каждом чате (direct/group/saved) остаются **10 последних сообщений**; остальные удаляются.
- Catch-up: если сервер был выключен и за текущий год чистка ещё не выполнялась, она запускается при старте.
- `attachment_refs` старых сообщений отзываются; blob'ы становятся кандидатами обычной очистки.
- Старые карточки заданий удаляются вместе с сообщениями; сущность `tasks`/`task_events` остаётся.
- Повторный запуск в том же году блокируется `settings.history_pruned_year`.
- Событие `history.pruned` пишется на каждый затронутый чат.

## 7. «Избранное»

- Личный чат `saved`; только владелец.
- Сохранение сообщения/файла создаёт `saved_items` и `saved` ref; **не protected**.
- Файл может быть удалён автоочисткой в 00:00 или при переполнении Q+E.
- UI постоянно показывает: «Сервис для пересылки, не для хранения. Файлы могут быть удалены автоочисткой».
- При сохранении большого файла — предупреждение.
- Основной сценарий: телефон → «Избранное» → компьютер (и наоборот).
- Если исходное сообщение удалено, saved ref остаётся, но не защищает; файл — кандидат.
- Удаление из «Избранного» отзывает ref; blob может быть удалён, если других ссылок нет.

## 8. Задания и админ

- Вложения задания (`task`) и источника (`task_source`) **не protected**, как и «Избранное». Они являются обычными кандидатами очистки.
- `task_grace_days`/`task_protection_max_days` оставлены как deprecated no-op.
- Админ не читает «Избранное»/чаты; видит метаданные protected-файлов задания.
- Admin override: `POST /admin/protected/{attachment_id}/remove` — только admin, reason, аудит, уведомление владельца. Для favorites не нужен: они не protected.
- Закрытие зависшего задания — с аудитом.

## 9. Настройки администратора

| Параметр | Правило |
|---|---|
| `quota_bytes` Q | > 0; Q+E ≤ 80% тома |
| `daily_extra_quota_bytes` E | 0–10 ГБ; default 3 ГБ |
| `cleanup_bytes` C | > 0; ≤ Q; рекомендуется 10–20% |
| Часовой пояс | IANA |
| `disk_pressure_cleanup` | default true |
| `protect_active_tasks` | default true |
| `task_grace_days` | deprecated no-op |
| `task_protection_max_days` | deprecated no-op |
| Максимальный файл | 0.1–10 ГБ; ≤ Q |
| `max_reserved_bytes_per_user` | 25% Q |
| `upload_session_ttl` | 1–24 ч; чистка каждые 15 мин |
| `disk_reserve` | auto/10%/1 ГБ |
| Блокировка расширений | список |
| ClamAV | вкл/выкл |

Изменения валидируются, аудируются. Если Q+E уменьшены ниже used — новые загрузки блокируются, очистка в 00:00/вручную, предупреждение. Мгновенного удаления без предупреждения нет.

## 10. Панель и алерты

Панель: Q, E, C, used, reserved, protected, disk/inodes, разбивка, старые кандидаты, последняя/следующая очистка, ручной запуск, журнал.

Алерты:

- used > 80/90/100% Q;
- used > Q+E (не удалось очистить);
- disk_free < 15% / < reserve;
- counters mismatch > 1 МБ;
- cleanup failed;
- unlinked uploads > 100 / > 1 ГБ;

## 11. Backup/restore

- Storage-lock; `sqlite3 .backup` + manifest (`snapshot_seq`, blob list).
- В backup: БД, blobs, настройки, TLS CA/keys, `server_epoch`.
- Restore: manifest check, `server_epoch++`, клиенты с другим epoch/большим `last_seq` — snapshot.
- RPO 24 ч; RTO 1–2 ч; шифрование; restore drill.
- Backup не входит в Q/E и не должен лежать на том же диске.

## 12. Краевые случаи

| Ситуация | Поведение |
|---|---|
| Загрузка в 23:59 | Резерв; после 00:00 E сгорает, cleaning может удалить файл |
| Q+E превышена | Force cleanup старых; если нет — 507 |
| Q уменьшена | Новые загрузки блокируются; очистка в 00:00/вручную |
| Диск полон | Загрузки запрещены; disk-pressure; алерт |
| Сервер выключен в 00:00 | Catch-up |
| DST | Один запуск в корректную полночь |
| Файл скачивают и удаляют | Новые 410; текущий поток может дочитать |
| Файл в «Избранном» | Не защищён; может быть удалён; UI предупреждает |
| Файл в активном задании | Защищён; после done+grace — кандидат |
| Protected > Q | Алерт; uploads block; админ может закрыть задание/снять защиту |
| Blob shared | Удаление tombstone'ит все копии |
| Orphan/unlinked | 24 ч, затем удаление |
| Backup на том же диске | Запрет/предупреждение |
| Очистка > 10 с | 503 + retry, фон |
| Пользователь удалён | Сессии revoke; файлы по политике |

## 13. Тестирование

- Property-based: upload/delete/pin/unpin/cleanup; `used=sum(blobs)`, refcounts, protected не удалён.
- Fake clock: 23:59, 00:00, 00:01, пропуск, DST, смена TZ.
- Q=10, E=3, used=12.9, upload 0.2 -> fit without deleting? 13.1 > 13 -> force; test.
- used=13.1, upload -> delete oldest until <=13.
- 00:00: used=12 -> target 10, freed>=1.
- Favorites: saved file gets deleted by cleanup; UI warning; no protected count.
- Task files are ordinary candidates; no candidates -> 507/alert.
- Concurrent uploads + cleanup; disk admission.
- Crash/power-loss with `synchronous=FULL`.
- Backup/restore epoch/seq.
- Large file > C, shared blobs, orphan, path traversal, CRLF filename.
- 1000 files/10GB cleanup async.

## 14. Критерии приёмки

1. Админ задаёт Q, E, C; Q+E ≤ 80%.
2. В течение дня файлы живут до Q+E; при превышении forcible cleanup старых.
3. В 00:00 used возвращается к Q (и freed ≥ C, если возможно); E сгорает.
4. «Избранное» может быть очищено; UI предупреждает; нет protected-статуса.
5. Файлы заданий и «Избранного» могут быть очищены; protected всегда 0.
6. Диск не переполняется; disk pressure работает.
7. Пропущенный 00:00 догоняется; DST ок.
8. Tombstone/event `file.deleted`; аудит.
9. Backup/restore с epoch/seq/TLS.
10. Нет расхождений счётчиков после 10k операций.

## 15. Открытые детали

- Точно ли E сбрасывается в 00:00 к Q? (в v2 — да)
- Нужен ли «карантин» вместо безвозвратного удаления? (нет, backup)
- Защищать ли вложения завершённых заданий дольше grace? (30 дней default)
- Нужен ли лимит на «Избранное» сверх Q? (нет, оно не protected)

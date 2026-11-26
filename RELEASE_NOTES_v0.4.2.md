# LanChat v0.4.2 — чистый список чатов, рабочий «Новый чат», контраст

Исправления интерфейса desktop и Android после v0.4.1.

## Файлы релиза

| Файл | Платформа |
|---|---|
| `LanChat-Setup-Windows10-11-x64.exe` | **Windows 10/11 x64** |
| `LanChat-Setup-Windows7-x64.exe` | **Windows 7 SP1 x64** |
| `LanChat-Server-Windows-x64.exe` | Windows 10/11 x64 server |
| `LanChat-Android-10plus-debug.apk` | **Android 10+** |
| `SHA256SUMS.txt` | Контрольные суммы |

SHA-256:

```text
e42b86a54ad848a734b2b4298211e6ae4df0d32f89ee9b4352029df6fc0b80d8  LanChat-Setup-Windows10-11-x64.exe
00420185db70dd54f1e90d70847ee305ce67bf1b2d5b40e5d4325cdc83e5eb02  LanChat-Setup-Windows7-x64.exe
bdd64694e925809f0b981654d58f20a3bee1c78ed45398dc6e0b00e40e080ef2  LanChat-Server-Windows-x64.exe
b9cb23e102b210c001c5f273e19fba461b915c41c9f371593c2290a0a17d4215  LanChat-Android-10plus-debug.apk
```

## Что исправлено

### Список чатов

- Убраны отдельные кнопки «Поиск по чатам» и «Обновить».
- Сообщения приходят автоматически через WebSocket и `/sync`; ручное
  обновление больше не требуется.
- Убрана нечитаемая подсказка под списком чатов.

### «Новый чат»

Причина ошибки «Сотрудники не найдены или недоступны»: сервер отдаёт
`{"users":[...]}`, а desktop и Android читали только `{"items":[...]}`.
Теперь поддержаны оба формата:

- desktop `parseUsers()` читает `users` с fallback на `items`;
- Android `ProtocolJson.parseUserPage()` делает то же;
- добавлен regression-тест Android для контракта `/users`;
- «Новый чат» снова открывает список активных сотрудников.

### Контраст

- Все подписи, подсказки и статусы, которые использовали `palette(mid)` /
  `palette(dark)` и пропадали на тёмной теме, переведены на `palette(text)`.
- Убраны лишние серые подсказки в списке чатов.
- Ошибки и предупреждения используют контрастные цвета (`#EF5350`,
  `#FFB74D`), а не тёмно-красный/тёмно-янтарный на тёмном фоне.
- Приоритеты заданий и статусы в admin-панели больше не теряются на тёмной теме.
- В Android статус сети и просроченные задания используют цвета Material Theme.

## Android

- Убрана кнопка ручного обновления в списке чатов.
- Список сотрудников для «Нового чата» снова заполняется.
- Версия 0.4.2 (versionCode 4).

## Проверка

```powershell
Get-FileHash .\LanChat-Setup-Windows10-11-x64.exe -Algorithm SHA256
Get-FileHash .\LanChat-Setup-Windows7-x64.exe -Algorithm SHA256
Get-Content .\SHA256SUMS.txt
```

Проверено локально:

- desktop собирается, «Новый чат» открывает список сотрудников;
- Android `testDebugUnitTest` и `assembleDebug`;
- Go `go test ./...`.

Ограничения прежние: Windows-файлы не подписаны, Android APK debug, smoke на
чистых VM/устройствах не выполнен.

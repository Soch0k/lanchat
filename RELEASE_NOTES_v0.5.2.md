# LanChat v0.5.2 — вход в Win7 с временным паролем

Исправлен реальный блокер Windows 7: если сервер требовал сменить временный
пароль (`must_change_password=true`), legacy-клиент раньше сразу выходил и
показывал, что смена пароля недоступна. Теперь смена пароля работает прямо в
Win7-клиенте.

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
11c4c5d71b2e9798ce15017ea17e3a17f08e8bb812a971ab071dab2edda2652d  LanChat-Setup-Windows10-11-x64.exe
787099491f215b29228c6d7d90624b56bd85db60871a5cecc5a62b43772845f8  LanChat-Setup-Windows7-x64.exe
c6f0400341d665e12e73c629f9f2463d4e51fc8afcc1e1b5ea83797b639c79b7  LanChat-Server-Windows-x64.exe
2be5d47ed850435aaad327bc88eced90077609bda7f3941223030a453b008546  LanChat-Android-10plus-debug.apk
```

## Что исправлено

- Win7: при первом входе с временным паролем появляется диалог смены пароля.
  Новый пароль — не менее 10 символов, вводится дважды.
- После успешной смены клиент автоматически входит с новым паролем.
- Если смена отменена или не удалась, сессия корректно закрывается и
  показывается ошибка.
- Экран входа Win7: шире карточка, читаемые подписи полей.
- Сервер и CA уже встроены в Win7-клиент; адрес
  `https://192.168.10.6:8443` подставляется автоматически.

Версия desktop/legacy/server/Android — `0.5.2`.

## Проверка

Сценарий проверен на реальном сервере:

```text
POST /auth/login 200 (must_change_password=true)
POST /me/password 204
POST /auth/login 200 (новый пароль)
```

Дополнительно: Go-тесты, desktop-сборка, Android unit-тесты и `assembleDebug`,
Windows 10/11 и Windows 7 CI.

Ограничения: Windows-файлы не подписаны, Android APK — debug, smoke на
чистых VM/устройствах не выполнен.

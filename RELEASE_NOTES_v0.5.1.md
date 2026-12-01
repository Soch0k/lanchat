# LanChat v0.5.1 — сервер уже указан во всех клиентах

Обновление для тех, кому надоело вводить адрес сервера руками. Во всех
клиентах текущий сервер уже подставлен по умолчанию.

## Файлы релиза

| Файл | Платформа |
|---|---|
| `LanChat-Setup-Windows10-11-x64.exe` | **Windows 10/11 x64** |
| `LanChat-Setup-Windows7-x64.exe` | **Windows 7 SP1 x64** |
| `LanChat-Server-Windows-x64.exe` | Windows 10/11 x64 server |
| `LanChat-Android-10plus-debug.apk` | **Android 10+** |
| `SHA256SUMS.txt` | Контрольные суммы |

## Что изменилось

- Во всех клиентах по умолчанию:
  ```text
  https://192.168.10.6:8443
  ```
- **Windows 7**: поле сервера больше не пустое — адрес подставляется при
  первом запуске; в установщик встроен CA-сертификат текущего сервера.
  Пользователю достаточно ввести логин и пароль.
- **Windows 10/11**: если в старых настройках сохранён пустой адрес, клиент
  подставляет текущий сервер вместо пустого поля.
- **Android**: адрес по умолчанию уже был; APK пересобран с версией 0.5.1.
- Явно сохранённый пользователем адрес по-прежнему имеет приоритет — если
  сервер переедет, адрес можно изменить вручную.
- CA встроен в Win7-клиент как trust anchor; если сервер сменит CA, Win7-клиент
  нужно пересобрать или указать новый `tls/ca_file`.

Версия desktop/legacy/server/Android — `0.5.1`.

## Проверка

```powershell
Get-FileHash .\LanChat-Setup-Windows10-11-x64.exe -Algorithm SHA256
Get-FileHash .\LanChat-Setup-Windows7-x64.exe -Algorithm SHA256
Get-Content .\SHA256SUMS.txt
```

Проверено: сборка desktop, Qt6 syntax-check legacy, Android unit-тесты и
`assembleDebug`, Go `go test ./...`, Windows 10/11 и Windows 7 CI.

Ограничения: Windows-файлы не подписаны, Android APK — debug, smoke на
чистых VM/устройствах не выполнен.

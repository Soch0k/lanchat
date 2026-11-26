# LanChat v0.4.1 — стабильный TLS и Android без компьютера

Исправление ошибки `fingerprint сертификата не совпадает` и самостоятельный
вход в Android-клиент без QR-кода из desktop.

## Файлы релиза

| Файл | Платформа | Что это |
|---|---|---|
| `LanChat-Setup-Windows10-11-x64.exe` | **Windows 10/11 x64** | Modern-клиент, Qt 6.8 |
| `LanChat-Setup-Windows7-x64.exe` | **Windows 7 SP1 x64** | Legacy-клиент, Qt 5.15 |
| `LanChat-Server-Windows-x64.exe` | Windows 10/11 x64 | Сервер |
| `LanChat-Android-10plus-debug.apk` | **Android 10+** | Debug APK |
| `SHA256SUMS.txt` | — | Контрольные суммы |

SHA-256:

```text
79cf5b5daa383d72c860e362f38e889c57fab877fbade71cccf17a1f4f21ed10  LanChat-Setup-Windows10-11-x64.exe
f59bd5534e4168bbf65d0136c0d750665c948e584331dbdd688d4268a2e1f33c  LanChat-Setup-Windows7-x64.exe
16be2c3d868c9e65f336af599bc7f30daddc9acaed5f2c81dfe7c603e0e6a58f  LanChat-Server-Windows-x64.exe
b47a78759475f20ffa151fdb1f8d3eabd813667ded555db13c4978805354badf  LanChat-Android-10plus-debug.apk
```

## TLS: почему была ошибка

Сервер добавлял в SAN сертификата все IP-адреса интерфейсов, включая
временные IPv6 link-local (`fe80::…`). При изменении сети сертификат
перевыпускался, а desktop был закреплён на старый **leaf** fingerprint и
отклонял соединение.

Исправлено:

- сервер больше не включает нестабильные link-local/multicast адреса в
  сертификат;
- в TLS-цепочку добавлен CA-сертификат;
- server info отдаёт `tls.ca_fingerprint_sha256`;
- QR-код содержит `cafp` — стабильный отпечаток CA;
- desktop принимает CA-pin и автоматически обновляет старый leaf-pin, если
  новый сертификат подписан тем же доверенным CA;
- `start-server.sh` печатает **CA fingerprint** и leaf fingerprint.

Для Android и ручного ввода используйте **CA fingerprint**, а не leaf.
CA fingerprint в текущем офисе: `7c827b8cce312bfcbc0a0cae5feb143632113ac394c382a59f6a207468da8a26`.

## Android без компьютера

Теперь сотруднику не нужен личный ПК:

1. Установить APK.
2. Нажать «Войти без QR (логин и пароль)».
3. Ввести адрес сервера.
4. Нажать «Получить отпечаток CA с сервера» (или ввести CA fingerprint,
   который печатает `start-server.sh`).
5. Ввести логин и временный пароль `11111111`, затем сменить пароль.

После входа доступны чаты, файлы, «Избранное», задания и уведомления.
Приложение может работать без desktop-клиента; QR остаётся быстрым
альтернативным способом.

«Получить отпечаток CA» — одноразовый TOFU-шаг: приложение скачивает
`/api/v1/server/ca` без pin и показывает SHA-256. Сверьте его с сервером.
После этого все запросы идут только через `PinnedTrustManager`.

## Установка Windows

`LanChat-Setup-Windows10-11-x64.exe` и `LanChat-Setup-Windows7-x64.exe`
ставятся поверх предыдущей версии, per-user, без UAC. Файлы не подписаны —
SmartScreen может предупредить.

## Проверка

```powershell
Get-FileHash .\LanChat-Setup-Windows10-11-x64.exe -Algorithm SHA256
Get-FileHash .\LanChat-Setup-Windows7-x64.exe -Algorithm SHA256
Get-Content .\SHA256SUMS.txt
```

```bash
# Linux: сервер и CA
./start-server.sh
curl -fsS --cacert runtime/server/tls/ca.crt \
  https://<server>:8443/api/v1/server/info
```

## Известные ограничения

- Windows-файлы не подписаны; нужен smoke на чистых Win10/11 и Win7 SP1.
- Android APK — debug, без release signing.
- Нет E2EE и mDNS autodiscovery.
- Это тестовый MVP, не production-релиз.

#pragma once

#include <QByteArray>
#include <QList>
#include <QSslConfiguration>
#include <QString>

class QSslCertificate;
class QSslError;

// Общая настройка TLS для REST и WebSocket.
//
// Проверка сертификата и имени хоста не отключается: собственный CA
// добавляется к системным доверенным корням, а fingerprint (SHA-256 leaf)
// используется как дополнительный pin. Fingerprint не заменяет проверку
// цепочки — для самоподписанного сервера всё равно нужен CA-файл.
namespace TlsConfig {

// Приводит fingerprint к нижнему регистру и убирает разделители.
// Принимает "AA:BB:…", "sha256/…", "sha256:…", пробелы.
// Возвращает пустую строку, если входная строка пустая или содержит
// недопустимые символы.
QString normalizeFingerprint(const QString &raw);

// Допустимый нормализованный fingerprint — ровно 64 hex-символа.
bool isValidFingerprint(const QString &normalized);

// SHA-256 сертификата в hex (нижний регистр).
QString certificateFingerprint(const QSslCertificate &certificate);

// Собирает QSslConfiguration из системной конфигурации, добавляет CA из
// caFile (PEM или DER) и нормализует fingerprint.
bool loadConfiguration(const QString &caFile, const QString &fingerprint,
                       QSslConfiguration *configuration,
                       QByteArray *normalizedFingerprint,
                       QString *errorMessage);

// Сверяет leaf-сертификат с ожидаемым fingerprint. Пустой fingerprint
// означает «дополнительная проверка не задана» и возвращает true.
bool verifyPeerFingerprint(const QSslConfiguration &configuration,
                           const QByteArray &expectedFingerprint,
                           QString *errorMessage);

// Человекочитаемое описание ошибок TLS для логов/статуса. Проверка не
// ослабляется: вызывающий код не должен делать ignoreSslErrors().
QString describeSslErrors(const QList<QSslError> &errors,
                          const QByteArray &expectedFingerprint);

} // namespace TlsConfig

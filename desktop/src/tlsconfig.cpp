#include "tlsconfig.h"

#include <QCryptographicHash>
#include <QFile>
#include <QSslCertificate>
#include <QSslError>
#include <QSslSocket>

namespace {

bool isHexDigit(QChar character)
{
    const ushort value = character.unicode();
    return (value >= '0' && value <= '9')
        || (value >= 'a' && value <= 'f')
        || (value >= 'A' && value <= 'F');
}

QList<QSslCertificate> loadCertificates(const QString &path, QString *errorMessage)
{
    QList<QSslCertificate> certificates =
        QSslCertificate::fromPath(path, QSsl::Pem);
    if (certificates.isEmpty()) {
        certificates = QSslCertificate::fromPath(path, QSsl::Der);
    }
    if (!certificates.isEmpty()) {
        return certificates;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Не удалось открыть CA-файл «%1»: %2")
                                .arg(path, file.errorString());
        }
        return {};
    }
    const QByteArray data = file.readAll();
    file.close();

    if (data.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("CA-файл «%1» пуст.").arg(path);
        }
        return {};
    }

    certificates = QSslCertificate::fromData(data, QSsl::Pem);
    if (certificates.isEmpty()) {
        certificates = QSslCertificate::fromData(data, QSsl::Der);
    }
    if (certificates.isEmpty() && errorMessage) {
        *errorMessage = QStringLiteral(
            "В файле «%1» не найден сертификат CA (поддерживаются PEM и DER).")
                            .arg(path);
    }
    return certificates;
}

} // namespace

namespace TlsConfig {

QString normalizeFingerprint(const QString &raw)
{
    QString text = raw.trimmed();
    if (text.isEmpty()) {
        return QString();
    }

    static const QStringList prefixes = {
        QStringLiteral("sha256/"),
        QStringLiteral("sha256:"),
        QStringLiteral("sha256$"),
        QStringLiteral("sha256="),
        QStringLiteral("sha-256/"),
        QStringLiteral("sha-256:"),
        QStringLiteral("sha-256="),
    };
    for (const QString &prefix : prefixes) {
        if (text.startsWith(prefix, Qt::CaseInsensitive)) {
            text = text.mid(prefix.size());
            break;
        }
    }

    QString normalized;
    normalized.reserve(64);
    for (const QChar character : text) {
        if (character.isSpace() || character == QLatin1Char(':')
            || character == QLatin1Char('-') || character == QLatin1Char('_')) {
            continue;
        }
        if (!isHexDigit(character)) {
            return QString();
        }
        normalized.append(character.toLower());
    }
    return normalized;
}

bool isValidFingerprint(const QString &normalized)
{
    if (normalized.size() != 64) {
        return false;
    }
    for (const QChar character : normalized) {
        if (!isHexDigit(character)) {
            return false;
        }
    }
    return true;
}

QString certificateFingerprint(const QSslCertificate &certificate)
{
    if (certificate.isNull()) {
        return QString();
    }
    return QString::fromLatin1(
        certificate.digest(QCryptographicHash::Sha256).toHex());
}

bool loadConfiguration(const QString &caFile, const QString &fingerprint,
                       QSslConfiguration *configuration,
                       QByteArray *normalizedFingerprint,
                       QString *errorMessage)
{
    if (!configuration) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Внутренняя ошибка TLS-конфигурации.");
        }
        return false;
    }
    if (errorMessage) {
        errorMessage->clear();
    }

    QSslConfiguration config = QSslConfiguration::defaultConfiguration();
    config.setPeerVerifyMode(QSslSocket::VerifyPeer);
    config.setProtocol(QSsl::TlsV1_2OrLater);

    const QString path = caFile.trimmed();
    if (!path.isEmpty()) {
        const QList<QSslCertificate> customCertificates =
            loadCertificates(path, errorMessage);
        if (customCertificates.isEmpty()) {
            return false;
        }

        QList<QSslCertificate> allCertificates = config.caCertificates();
        allCertificates.append(customCertificates);
        config.setCaCertificates(allCertificates);
    }

    QByteArray normalized;
    if (!fingerprint.trimmed().isEmpty()) {
        const QString text = normalizeFingerprint(fingerprint);
        if (!isValidFingerprint(text)) {
            if (errorMessage) {
                *errorMessage = QStringLiteral(
                    "Fingerprint должен быть SHA-256 в hex: 64 символа "
                    "(допустимы разделители «:» и пробелы).");
            }
            return false;
        }
        normalized = text.toLatin1();
    }

    *configuration = config;
    if (normalizedFingerprint) {
        *normalizedFingerprint = normalized;
    }
    return true;
}

bool verifyPeerFingerprint(const QSslConfiguration &configuration,
                           const QByteArray &expectedFingerprint,
                           QString *errorMessage)
{
    if (errorMessage) {
        errorMessage->clear();
    }
    if (expectedFingerprint.isEmpty()) {
        return true;
    }

    QSslCertificate leaf = configuration.peerCertificate();
    if (leaf.isNull()) {
        const QList<QSslCertificate> chain = configuration.peerCertificateChain();
        if (!chain.isEmpty()) {
            leaf = chain.first();
        }
    }
    if (leaf.isNull()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "TLS: сервер не предъявил сертификат, проверить fingerprint нельзя.");
        }
        return false;
    }

    const QString actual = certificateFingerprint(leaf);
    const QString expected = QString::fromLatin1(expectedFingerprint).toLower();
    if (actual == expected) {
        return true;
    }

    // A pin may identify the CA rather than the leaf. In that case Qt has
    // already validated the chain against this CA; a rotated leaf is expected
    // and must not break the connection. This is the stable pin printed by
    // start-server.sh and embedded in new Android QR codes.
    for (const QSslCertificate &ca : configuration.caCertificates()) {
        if (certificateFingerprint(ca).toLower() == expected) {
            return true;
        }
    }

    if (errorMessage) {
        *errorMessage = QStringLiteral(
            "TLS: SHA-256 сертификата сервера (%1) не совпадает с "
            "закреплённым fingerprint (%2). Соединение отклонено.")
                            .arg(actual, expected);
    }
    return false;
}

QString describeSslErrors(const QList<QSslError> &errors,
                          const QByteArray &expectedFingerprint)
{
    Q_UNUSED(expectedFingerprint)

    QStringList parts;
    parts.reserve(errors.size());

    for (const QSslError &error : errors) {
        QString text = error.errorString();
        const QSslCertificate certificate = error.certificate();
        if (!certificate.isNull()) {
            // В ошибке может быть не только leaf, поэтому здесь не утверждаем
            // «совпадает/не совпадает с pin»: это делает
            // verifyPeerFingerprint() по leaf-сертификату.
            text += QStringLiteral(" [SHA-256 %1]")
                        .arg(certificateFingerprint(certificate));
        }
        parts.append(text.trimmed());
    }

    if (parts.isEmpty()) {
        return QStringLiteral("TLS: не удалось проверить сертификат сервера.");
    }
    return QStringLiteral("TLS: ") + parts.join(QStringLiteral("; "));
}

} // namespace TlsConfig

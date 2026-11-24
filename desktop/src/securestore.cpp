#include "securestore.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QStandardPaths>

#if defined(Q_OS_WIN)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <wincrypt.h>
#endif

namespace {

constexpr int kStoreVersion = 1;

QString storageDirectory()
{
#if defined(Q_OS_WIN)
    // LocalAppData, а не roaming: refresh-токен не должен синхронизироваться
    // с профилем на другие машины. DPAPI всё равно привязан к учётной записи.
    QString directory =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath()
            + QStringLiteral("/AppData/Local/LanChat/LanChatModern");
    }
#else
    // Требование: ~/.local/share/LanChat/session.json. GenericDataLocation
    // учитывает XDG_DATA_HOME, по умолчанию это ~/.local/share.
    QString directory =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath() + QStringLiteral("/.local/share");
    }
    directory += QStringLiteral("/LanChat");
#endif
    return directory;
}

QString storageFileName()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("session.dat");
#else
    return QStringLiteral("session.json");
#endif
}

} // namespace

SecureStore::SecureStore() = default;

QString SecureStore::filePath()
{
    return storageDirectory() + QLatin1Char('/') + storageFileName();
}

bool SecureStore::exists() const
{
    return QFile::exists(filePath());
}

void SecureStore::clear()
{
    const QString path = filePath();
    if (QFile::exists(path) && !QFile::remove(path)) {
        qWarning() << "Не удалось удалить файл сессии:" << path;
    }
}

bool SecureStore::save(const SecureSession &session, QString *errorMessage)
{
    if (errorMessage) {
        errorMessage->clear();
    }
    if (!session.isValid()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Неполные данные сессии: нужны сервер, пользователь и refresh-токен.");
        }
        return false;
    }

    QJsonObject object;
    object.insert(QStringLiteral("version"), kStoreVersion);
    object.insert(QStringLiteral("server_url"), session.serverUrl);
    object.insert(QStringLiteral("user_id"), session.userId);
    object.insert(QStringLiteral("username"), session.username);
    object.insert(QStringLiteral("refresh_token"), session.refreshToken);
    object.insert(QStringLiteral("saved_at"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));

    const QByteArray plain =
        QJsonDocument(object).toJson(QJsonDocument::Compact);
    const QByteArray stored = protect(plain, errorMessage);
    if (stored.isEmpty()) {
        return false;
    }

    const QString directoryPath = storageDirectory();
    if (!QDir().mkpath(directoryPath)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Не удалось создать каталог «%1».")
                                .arg(directoryPath);
        }
        return false;
    }
#if !defined(Q_OS_WIN)
    QFile::setPermissions(directoryPath,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner
                              | QFileDevice::ExeOwner);
#endif

    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Не удалось открыть «%1»: %2")
                                .arg(filePath(), file.errorString());
        }
        return false;
    }
#if !defined(Q_OS_WIN)
    // QSaveFile пишет во временный файл; каталог уже 0700, поэтому содержимое
    // недоступно другим пользователям даже до финального chmod.
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    if (file.write(stored) != stored.size()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Не удалось записать «%1»: %2")
                                .arg(filePath(), file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Не удалось сохранить «%1»: %2")
                                .arg(filePath(), file.errorString());
        }
        return false;
    }

#if !defined(Q_OS_WIN)
    if (!QFile::setPermissions(filePath(),
                               QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        qWarning() << "Не удалось выставить права 0600 на файл сессии:"
                   << filePath();
    }
#endif
    return true;
}

bool SecureStore::load(SecureSession *session, QString *errorMessage) const
{
    if (errorMessage) {
        errorMessage->clear();
    }
    if (!session) {
        return false;
    }
    *session = SecureSession();

    const QString path = filePath();
    QFile file(path);
    if (!file.exists()) {
        return false;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Не удалось открыть «%1»: %2")
                                .arg(path, file.errorString());
        }
        return false;
    }
    const QByteArray stored = file.readAll();
    file.close();
    if (stored.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Файл сессии «%1» пуст.").arg(path);
        }
        return false;
    }

    const QByteArray plain = unprotect(stored, errorMessage);
    if (plain.isEmpty()) {
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(plain, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Файл сессии «%1» повреждён: %2")
                                .arg(path, parseError.errorString());
        }
        return false;
    }

    const QJsonObject object = document.object();
    SecureSession parsed;
    parsed.serverUrl = object.value(QStringLiteral("server_url")).toString();
    parsed.userId = object.value(QStringLiteral("user_id")).toString();
    parsed.username = object.value(QStringLiteral("username")).toString();
    parsed.refreshToken =
        object.value(QStringLiteral("refresh_token")).toString();

    if (!parsed.isValid()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "В файле сессии «%1» не хватает обязательных полей.").arg(path);
        }
        return false;
    }

    *session = parsed;
    return true;
}

QByteArray SecureStore::protect(const QByteArray &plain, QString *errorMessage)
{
#if defined(Q_OS_WIN)
    static const char kEntropy[] = "LanChatModern/session/v1";
    DATA_BLOB input;
    input.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plain.constData()));
    input.cbData = static_cast<DWORD>(plain.size());
    DATA_BLOB entropy;
    entropy.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(kEntropy));
    entropy.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);
    DATA_BLOB output;
    output.pbData = nullptr;
    output.cbData = 0;

    if (!CryptProtectData(&input, L"LanChat session", &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "DPAPI не смог зашифровать refresh-токен (код %1).")
                                .arg(static_cast<qulonglong>(GetLastError()));
        }
        return {};
    }

    const QByteArray encrypted(
        reinterpret_cast<const char *>(output.pbData),
        static_cast<int>(output.cbData));
    LocalFree(output.pbData);
    return encrypted.toBase64();
#else
    Q_UNUSED(errorMessage)
    return plain;
#endif
}

QByteArray SecureStore::unprotect(const QByteArray &stored, QString *errorMessage)
{
#if defined(Q_OS_WIN)
    QByteArray encrypted = QByteArray::fromBase64(stored);
    if (encrypted.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Файл сессии содержит некорректные данные.");
        }
        return {};
    }

    static const char kEntropy[] = "LanChatModern/session/v1";
    DATA_BLOB input;
    input.pbData = reinterpret_cast<BYTE *>(encrypted.data());
    input.cbData = static_cast<DWORD>(encrypted.size());
    DATA_BLOB entropy;
    entropy.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(kEntropy));
    entropy.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);
    DATA_BLOB output;
    output.pbData = nullptr;
    output.cbData = 0;

    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "DPAPI не смог расшифровать refresh-токен (код %1). "
                "Войдите заново.")
                                .arg(static_cast<qulonglong>(GetLastError()));
        }
        return {};
    }

    const QByteArray plain(
        reinterpret_cast<const char *>(output.pbData),
        static_cast<int>(output.cbData));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return plain;
#else
    // TODO: keyring/libsecret для Linux не используется осознанно: клиент не
    // обещает защиту keychain. Защита — права 0600 на файл и 0700 на каталог.
    Q_UNUSED(errorMessage)
    return stored;
#endif
}

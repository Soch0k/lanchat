#include "apiclient.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSettings>
#include <QSsl>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QSysInfo>
#include <QTimer>
#include <QUuid>
#include <QVariant>

namespace {

const int kDefaultPageLimit = 50;
const int kMaxPageLimit = 100;
const int kUploadChunkFallback = 4 * 1024 * 1024;

QString deviceName()
{
    QString name = QSysInfo::machineHostName().trimmed();
    if (name.isEmpty())
        name = QHostInfo::localHostName().trimmed();
    if (name.isEmpty())
        name = QStringLiteral("Windows 7");
    return name;
}

qint64 jsonInt64(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (value.isString())
        return value.toString().toLongLong();
    return static_cast<qint64>(value.toDouble());
}

QString jsonString(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (value.isString())
        return value.toString();
    if (value.isDouble())
        return QString::number(static_cast<qint64>(value.toDouble()));
    return QString();
}

QJsonArray pageItems(const QJsonObject &object)
{
    // The OpenAPI draft says "items"; the server currently also uses named
    // arrays for some collections (for example GET /users -> "users").
    const char *keys[] = {"items", "chats", "users", "tasks", "messages",
                          "saved", "events"};
    for (const char *key : keys) {
        const QJsonValue value = object.value(QString::fromLatin1(key));
        if (value.isArray())
            return value.toArray();
    }
    return QJsonArray();
}

QString uploadIdFromSession(const QJsonObject &session)
{
    QString id = session.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        id = session.value(QStringLiteral("upload_id")).toString();
    return id;
}

QString idempotencyKey()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool retryableStatus(int status)
{
    return status == 408 || status == 425 || status == 429 || status == 500
            || status == 502 || status == 503 || status == 504 || status == 507;
}

} // namespace

ApiClient::ApiClient(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_refreshTimer(new QTimer(this))
    , m_sslConfiguration(QSslConfiguration::defaultConfiguration())
    , m_accessExpiresAtMs(0)
    , m_refreshing(false)
{
    m_refreshTimer->setSingleShot(true);
    connect(m_refreshTimer, &QTimer::timeout, this, &ApiClient::refreshSession);
    loadTlsSettings();
}

QUrl ApiClient::normalizeBaseUrl(const QString &input, QString *errorMessage)
{
    const auto fail = [errorMessage](const QString &text) {
        if (errorMessage)
            *errorMessage = text;
        return QUrl();
    };

    QString value = input.trimmed();
    if (value.isEmpty())
        return fail(QStringLiteral("Введите адрес сервера, например https://lanchat.local:8443."));

    if (!value.contains(QStringLiteral("://")))
        value.prepend(QStringLiteral("https://"));

    const QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty())
        return fail(QStringLiteral("Не удалось разобрать адрес. Укажите host:port или https://host:port."));
    if (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0)
        return fail(QStringLiteral("Разрешено только HTTPS-подключение."));
    if (!url.userInfo().isEmpty())
        return fail(QStringLiteral("Адрес не должен содержать логин или пароль."));

    QUrl result = url;
    QString path = result.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    if (!path.endsWith(QStringLiteral("/api/v1")))
        path += QStringLiteral("/api/v1");
    if (path.isEmpty())
        path = QStringLiteral("/api/v1");
    result.setPath(path);
    result.setQuery(QString());
    result.setFragment(QString());
    if (result.port() < 0)
        result.setPort(8443);
    return result;
}

void ApiClient::login(const QString &serverUrl, const QString &username,
                      const QString &password)
{
    QString urlError;
    const QUrl base = normalizeBaseUrl(serverUrl, &urlError);
    if (!base.isValid()) {
        emit loginFailed(urlError);
        return;
    }

    if (!m_tlsError.isEmpty()) {
        emit loginFailed(m_tlsError);
        return;
    }

    const QString loginName = username.trimmed();
    if (loginName.isEmpty()) {
        emit loginFailed(QStringLiteral("Введите имя пользователя."));
        return;
    }
    if (password.isEmpty()) {
        emit loginFailed(QStringLiteral("Введите пароль."));
        return;
    }

    // A new login always starts a fresh in-memory session.
    stopRefreshTimer();
    abortInFlight();
    abortDownloads();
    m_refreshing = false;
    m_pendingRequests.clear();
    m_accessToken.clear();
    m_refreshToken.clear();
    m_user = QJsonObject();
    m_server = QJsonObject();
    m_accessExpiresAtMs = 0;
    m_baseUrl = base;

    QJsonObject payload;
    payload.insert(QStringLiteral("username"), loginName);
    payload.insert(QStringLiteral("password"), password);
    payload.insert(QStringLiteral("device_name"), deviceName());
    payload.insert(QStringLiteral("platform"), QStringLiteral("windows"));
    payload.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());
    payload.insert(QStringLiteral("hostname"), QSysInfo::machineHostName());

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/auth/login");
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("login");
    request.authenticated = false;
    submit(request);
}

void ApiClient::changePassword(const QString &currentPassword,
                               const QString &newPassword)
{
    if (m_accessToken.isEmpty()) {
        emit passwordChangeFailed(QStringLiteral("Сессия не создана. Войдите снова."));
        return;
    }
    if (currentPassword.isEmpty() || newPassword.size() < 10) {
        emit passwordChangeFailed(
            QStringLiteral("Новый пароль должен содержать не менее 10 символов."));
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("current_password"), currentPassword);
    payload.insert(QStringLiteral("new_password"), newPassword);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/me/password");
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("changePassword");
    request.authenticated = true;
    submit(request);
}

void ApiClient::logout()
{
    abortInFlight();
    // Best-effort revocation. The UI must not wait for the network on exit.
    if (!m_accessToken.isEmpty() && m_baseUrl.isValid()) {
        PendingRequest request;
        request.method = QStringLiteral("POST");
        request.path = QStringLiteral("/auth/logout");
        request.contentType = "application/json";
        request.operation = QStringLiteral("logout");
        request.authenticated = true;

        QJsonObject payload;
        if (!m_refreshToken.isEmpty())
            payload.insert(QStringLiteral("refresh_token"), m_refreshToken);
        request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);

        sendNow(request);
    }

    stopRefreshTimer();
    abortDownloads();
    m_refreshing = false;
    m_pendingRequests.clear();
    m_accessToken.clear();
    m_refreshToken.clear();
    m_user = QJsonObject();
    m_server = QJsonObject();
    m_accessExpiresAtMs = 0;
}

void ApiClient::refreshSession()
{
    if (m_refreshing)
        return;
    if (m_refreshToken.isEmpty() || !m_baseUrl.isValid()) {
        expireSession(QStringLiteral("Сессия истекла. Войдите снова."));
        return;
    }

    m_refreshing = true;

    QJsonObject payload;
    payload.insert(QStringLiteral("refresh_token"), m_refreshToken);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/auth/refresh");
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("refreshSession");
    request.authenticated = false;
    sendNow(request);
}

void ApiClient::fetchChats(int limit, const QString &cursor)
{
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/chats");
    request.operation = QStringLiteral("listChats");
    request.query.addQueryItem(QStringLiteral("limit"),
                               QString::number(qBound(1, limit, kMaxPageLimit)));
    if (!cursor.isEmpty())
        request.query.addQueryItem(QStringLiteral("cursor"), cursor);
    submit(request);
}

void ApiClient::createDirectChat(const QString &userId)
{
    if (userId.trimmed().isEmpty()) {
        emit requestFailed(QStringLiteral("createDirectChat"),
                           QStringLiteral("Не выбран сотрудник."),
                           QStringLiteral("VALIDATION"), 0);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("type"), QStringLiteral("direct"));
    QJsonArray members;
    members.append(userId);
    payload.insert(QStringLiteral("member_ids"), members);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/chats");
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("createDirectChat");
    request.context.insert(QStringLiteral("userId"), userId);
    request.headers.append(qMakePair(QByteArray("Idempotency-Key"),
                                    idempotencyKey().toUtf8()));
    submit(request);
}

void ApiClient::fetchMessages(const QString &chatId, const QString &beforeId, int limit)
{
    if (chatId.isEmpty()) {
        emit messagesFailed(chatId, QStringLiteral("Чат не выбран."));
        return;
    }

    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/chats/%1/messages").arg(chatId);
    request.operation = QStringLiteral("listMessages");
    request.context.insert(QStringLiteral("chatId"), chatId);
    request.context.insert(QStringLiteral("beforeId"), beforeId);
    request.query.addQueryItem(QStringLiteral("limit"),
                               QString::number(qBound(1, limit, kMaxPageLimit)));
    if (!beforeId.isEmpty())
        request.query.addQueryItem(QStringLiteral("before_id"), beforeId);
    submit(request);
}

void ApiClient::sendMessage(const QString &chatId, const QString &text,
                            const QString &clientMsgId, const QString &replyToId,
                            const QStringList &attachmentIds)
{
    if (chatId.isEmpty() || clientMsgId.isEmpty()) {
        emit sendMessageFailed(chatId, clientMsgId,
                               QStringLiteral("Не указан чат или идентификатор сообщения."),
                               false);
        return;
    }
    if (text.trimmed().isEmpty() && attachmentIds.isEmpty()) {
        emit sendMessageFailed(chatId, clientMsgId,
                               QStringLiteral("Введите текст или прикрепите файл."),
                               false);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("client_msg_id"), clientMsgId);
    if (!text.isEmpty())
        payload.insert(QStringLiteral("text"), text);
    if (!replyToId.isEmpty())
        payload.insert(QStringLiteral("reply_to_id"), replyToId);

    if (!attachmentIds.isEmpty()) {
        QJsonArray ids;
        QStringList unique;
        for (const QString &id : attachmentIds) {
            if (!id.isEmpty() && !unique.contains(id))
                unique.append(id);
        }
        for (const QString &id : unique.mid(0, 10))
            ids.append(id);
        if (!ids.isEmpty())
            payload.insert(QStringLiteral("attachment_ids"), ids);
    }

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/chats/%1/messages").arg(chatId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("sendMessage");
    request.context.insert(QStringLiteral("chatId"), chatId);
    request.context.insert(QStringLiteral("clientMsgId"), clientMsgId);
    request.headers.append(qMakePair(QByteArray("Idempotency-Key"),
                                    clientMsgId.toUtf8()));
    submit(request);
}

void ApiClient::markRead(const QString &chatId, qint64 lastReadSeq)
{
    if (chatId.isEmpty() || lastReadSeq < 0)
        return;

    QJsonObject payload;
    payload.insert(QStringLiteral("last_read_seq"), static_cast<double>(lastReadSeq));

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/chats/%1/read").arg(chatId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("markRead");
    request.context.insert(QStringLiteral("chatId"), chatId);
    request.context.insert(QStringLiteral("lastReadSeq"), lastReadSeq);
    submit(request);
}

void ApiClient::pinChat(const QString &chatId)
{
    if (chatId.isEmpty())
        return;
    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/chats/%1/pin").arg(chatId);
    request.operation = QStringLiteral("pinChat");
    request.context.insert(QStringLiteral("chatId"), chatId);
    submit(request);
}

void ApiClient::unpinChat(const QString &chatId)
{
    if (chatId.isEmpty())
        return;
    PendingRequest request;
    request.method = QStringLiteral("DELETE");
    request.path = QStringLiteral("/chats/%1/pin").arg(chatId);
    request.operation = QStringLiteral("unpinChat");
    request.context.insert(QStringLiteral("chatId"), chatId);
    submit(request);
}

void ApiClient::fetchUsers(const QString &query, int limit)
{
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/users");
    request.operation = QStringLiteral("getUsers");
    request.query.addQueryItem(QStringLiteral("limit"),
                               QString::number(qBound(1, limit, kMaxPageLimit)));
    if (!query.isEmpty())
        request.query.addQueryItem(QStringLiteral("query"), query);
    submit(request);
}

void ApiClient::sync(qint64 sinceSeq, const QString &serverEpoch, int limit)
{
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/sync");
    request.operation = QStringLiteral("sync");
    request.query.addQueryItem(QStringLiteral("since_seq"),
                               QString::number(qMax<qint64>(0, sinceSeq)));
    request.query.addQueryItem(QStringLiteral("limit"),
                               QString::number(qBound(1, limit, 500)));
    if (!serverEpoch.isEmpty())
        request.query.addQueryItem(QStringLiteral("server_epoch"), serverEpoch);
    submit(request);
}

void ApiClient::startUpload(const QString &filename, qint64 size,
                            const QString &sha256, const QString &mime,
                            const QString &localId)
{
    const QString operationId = localId.isEmpty() ? idempotencyKey() : localId;
    if (filename.trimmed().isEmpty() || size <= 0 || sha256.size() != 64) {
        emit uploadFailed(operationId, QString(),
                          QStringLiteral("Некорректные параметры загрузки файла."),
                          QStringLiteral("VALIDATION"), false);
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("filename"), filename);
    payload.insert(QStringLiteral("size"), static_cast<double>(size));
    payload.insert(QStringLiteral("sha256"), sha256.toLower());
    payload.insert(QStringLiteral("mime"),
                   mime.isEmpty() ? QStringLiteral("application/octet-stream") : mime);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/uploads");
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("startUpload");
    request.context.insert(QStringLiteral("localId"), operationId);
    request.context.insert(QStringLiteral("filename"), filename);
    request.context.insert(QStringLiteral("size"), size);
    request.context.insert(QStringLiteral("sha256"), sha256.toLower());
    request.headers.append(qMakePair(QByteArray("Idempotency-Key"),
                                    operationId.toUtf8()));
    submit(request);
}

void ApiClient::uploadChunk(const QString &localId, const QString &uploadId,
                            qint64 offset, const QByteArray &data, qint64 totalSize)
{
    if (uploadId.isEmpty() || offset < 0 || data.isEmpty() || totalSize <= 0
            || offset + data.size() > totalSize) {
        emit uploadFailed(localId, uploadId,
                          QStringLiteral("Некорректный чанк загрузки файла."),
                          QStringLiteral("VALIDATION"), false);
        return;
    }

    const qint64 end = offset + data.size() - 1;
    PendingRequest request;
    request.method = QStringLiteral("PUT");
    request.path = QStringLiteral("/uploads/%1").arg(uploadId);
    request.body = data;
    request.contentType = "application/octet-stream";
    request.operation = QStringLiteral("uploadChunk");
    request.context.insert(QStringLiteral("localId"), localId);
    request.context.insert(QStringLiteral("uploadId"), uploadId);
    request.context.insert(QStringLiteral("offset"), offset);
    request.context.insert(QStringLiteral("chunkBytes"), data.size());
    request.context.insert(QStringLiteral("totalSize"), totalSize);
    request.headers.append(qMakePair(
        QByteArray("Content-Range"),
        QStringLiteral("bytes %1-%2/%3").arg(offset).arg(end).arg(totalSize).toUtf8()));
    submit(request);
}

void ApiClient::completeUpload(const QString &localId, const QString &uploadId,
                               const QString &sha256)
{
    if (uploadId.isEmpty()) {
        emit uploadFailed(localId, uploadId,
                          QStringLiteral("Сессия загрузки не создана."),
                          QStringLiteral("VALIDATION"), false);
        return;
    }

    QJsonObject payload;
    if (sha256.size() == 64)
        payload.insert(QStringLiteral("sha256"), sha256.toLower());

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/uploads/%1/complete").arg(uploadId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("completeUpload");
    request.context.insert(QStringLiteral("localId"), localId);
    request.context.insert(QStringLiteral("uploadId"), uploadId);
    request.headers.append(qMakePair(
        QByteArray("Idempotency-Key"),
        QStringLiteral("complete-%1").arg(uploadId).toUtf8()));
    submit(request);
}

void ApiClient::cancelUpload(const QString &localId, const QString &uploadId)
{
    if (uploadId.isEmpty()) {
        emit uploadCanceled(localId, uploadId);
        return;
    }
    PendingRequest request;
    request.method = QStringLiteral("DELETE");
    request.path = QStringLiteral("/uploads/%1").arg(uploadId);
    request.operation = QStringLiteral("cancelUpload");
    request.context.insert(QStringLiteral("localId"), localId);
    request.context.insert(QStringLiteral("uploadId"), uploadId);
    submit(request);
}

void ApiClient::downloadFile(const QString &attachmentId,
                             const QString &destinationPath,
                             const QString &localId)
{
    const QString operationId = localId.isEmpty() ? idempotencyKey() : localId;
    if (attachmentId.isEmpty() || destinationPath.isEmpty()) {
        emit downloadFailed(operationId, attachmentId,
                            QStringLiteral("Не указан файл или путь сохранения."),
                            QStringLiteral("VALIDATION"));
        return;
    }

    const QFileInfo destinationInfo(destinationPath);
    if (!QDir().mkpath(destinationInfo.absolutePath())) {
        emit downloadFailed(operationId, attachmentId,
                            QStringLiteral("Не удалось создать каталог для сохранения файла."),
                            QStringLiteral("FILESYSTEM"));
        return;
    }

    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/files/%1").arg(attachmentId);
    request.operation = QStringLiteral("downloadFile");
    request.authenticated = true;
    QNetworkRequest networkRequest = makeRequest(request);
    networkRequest.setRawHeader("Accept", "application/octet-stream");

    QNetworkReply *reply = m_network->get(networkRequest);
    if (!reply) {
        emit downloadFailed(operationId, attachmentId,
                            QStringLiteral("Не удалось создать запрос скачивания."),
                            QStringLiteral("INTERNAL"));
        return;
    }

    reply->setProperty("lc_local_id", operationId);
    reply->setProperty("lc_attachment_id", attachmentId);
    reply->setProperty("lc_destination", destinationPath);
    reply->setProperty("lc_canceled", false);
    m_downloads.insert(operationId, reply);

    if (networkRequest.url().scheme() == QStringLiteral("https")) {
        connect(reply, &QNetworkReply::encrypted, this, [this, reply]() {
            if (m_pinnedFingerprint.isEmpty())
                return;
            if (!verifyPinnedChain(reply)) {
                reply->setProperty(
                    "lc_tls_error",
                    QStringLiteral("Отпечаток TLS-сертификата сервера не совпадает "
                                   "с ожидаемым. Соединение отклонено."));
                reply->abort();
            }
        });
    }

    QSaveFile *file = new QSaveFile(destinationPath, reply);
    if (!file->open(QIODevice::WriteOnly)) {
        const QString message =
                QStringLiteral("Не удалось открыть файл для записи: %1")
                .arg(file->errorString());
        m_downloads.remove(operationId);
        reply->abort();
        reply->deleteLater();
        emit downloadFailed(operationId, attachmentId, message,
                            QStringLiteral("FILESYSTEM"));
        return;
    }

    connect(reply, &QNetworkReply::readyRead, this,
            [this, reply, file, operationId, attachmentId]() {
        const QByteArray data = reply->readAll();
        if (data.isEmpty())
            return;
        if (file->write(data) != data.size()) {
            reply->setProperty("lc_write_error", file->errorString());
            reply->abort();
            return;
        }
        const qint64 received = file->size();
        const qint64 total =
                reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        emit downloadProgress(operationId, attachmentId, received, total);
    });

    const QString savedPath = destinationPath;
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, file, operationId, attachmentId, savedPath]() {
        m_downloads.remove(operationId);
        reply->deleteLater();

        if (reply->property("lc_canceled").toBool()) {
            file->cancelWriting();
            emit downloadCanceled(operationId, attachmentId);
            return;
        }

        const QString tlsError = reply->property("lc_tls_error").toString();
        if (!tlsError.isEmpty()) {
            file->cancelWriting();
            emit downloadFailed(operationId, attachmentId, tlsError,
                                QStringLiteral("TLS"));
            return;
        }

        const int status =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400 || reply->error() != QNetworkReply::NoError) {
            QString code;
            const QByteArray body = reply->isReadable() ? reply->readAll()
                                                        : QByteArray();
            const QString message =
                    replyErrorMessage(reply, status, body, &code);
            file->cancelWriting();
            emit downloadFailed(operationId, attachmentId, message, code);
            return;
        }

        if (!file->commit()) {
            emit downloadFailed(operationId, attachmentId,
                                QStringLiteral("Не удалось сохранить файл: %1")
                                .arg(file->errorString()),
                                QStringLiteral("FILESYSTEM"));
            return;
        }
        emit downloadFinished(operationId, attachmentId, savedPath);
    });
}

void ApiClient::cancelDownload(const QString &localId)
{
    QNetworkReply *reply = m_downloads.value(localId, nullptr);
    if (!reply)
        return;
    reply->setProperty("lc_canceled", true);
    reply->abort();
}

void ApiClient::saveMessage(const QString &messageId,
                            const QStringList &attachmentIds)
{
    if (messageId.isEmpty()) {
        emit savedFailed(QStringLiteral("Сообщение не выбрано."));
        return;
    }

    QJsonObject payload;
    if (!attachmentIds.isEmpty()) {
        QJsonArray ids;
        QStringList unique;
        for (const QString &id : attachmentIds) {
            if (!id.isEmpty() && !unique.contains(id))
                unique.append(id);
        }
        for (const QString &id : unique.mid(0, 10))
            ids.append(id);
        if (!ids.isEmpty())
            payload.insert(QStringLiteral("attachment_ids"), ids);
    }

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/messages/%1/save").arg(messageId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("saveMessage");
    request.context.insert(QStringLiteral("messageId"), messageId);
    request.headers.append(qMakePair(QByteArray("Idempotency-Key"),
                                    idempotencyKey().toUtf8()));
    submit(request);
}

void ApiClient::saveFile(const QString &attachmentId)
{
    if (attachmentId.isEmpty()) {
        emit savedFailed(QStringLiteral("Вложение не выбрано."));
        return;
    }

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/files/%1/save").arg(attachmentId);
    request.body = QByteArray("{}");
    request.contentType = "application/json";
    request.operation = QStringLiteral("saveFile");
    request.context.insert(QStringLiteral("attachmentId"), attachmentId);
    request.headers.append(qMakePair(QByteArray("Idempotency-Key"),
                                    idempotencyKey().toUtf8()));
    submit(request);
}

void ApiClient::unsave(const QString &savedId)
{
    if (savedId.isEmpty())
        return;
    PendingRequest request;
    request.method = QStringLiteral("DELETE");
    request.path = QStringLiteral("/saved/%1").arg(savedId);
    request.operation = QStringLiteral("unsave");
    request.context.insert(QStringLiteral("savedId"), savedId);
    submit(request);
}

void ApiClient::listSaved(int limit, const QString &cursor)
{
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/saved");
    request.operation = QStringLiteral("listSaved");
    request.query.addQueryItem(QStringLiteral("limit"),
                               QString::number(qBound(1, limit, kMaxPageLimit)));
    if (!cursor.isEmpty())
        request.query.addQueryItem(QStringLiteral("cursor"), cursor);
    submit(request);
}

void ApiClient::listTasks(const QString &role, const QString &status,
                          const QString &priority, bool overdueOnly,
                          const QString &cursor, int limit)
{
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/tasks");
    request.operation = QStringLiteral("listTasks");
    request.context.insert(QStringLiteral("role"), role);
    request.query.addQueryItem(QStringLiteral("role"), role);
    if (!status.isEmpty())
        request.query.addQueryItem(QStringLiteral("status"), status);
    if (!priority.isEmpty())
        request.query.addQueryItem(QStringLiteral("priority"), priority);
    if (overdueOnly)
        request.query.addQueryItem(QStringLiteral("overdue"), QStringLiteral("true"));
    request.query.addQueryItem(QStringLiteral("limit"),
                               QString::number(qBound(1, limit, kMaxPageLimit)));
    if (!cursor.isEmpty())
        request.query.addQueryItem(QStringLiteral("cursor"), cursor);
    submit(request);
}

void ApiClient::getTask(const QString &taskId)
{
    if (taskId.isEmpty())
        return;
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/tasks/%1").arg(taskId);
    request.operation = QStringLiteral("getTask");
    request.context.insert(QStringLiteral("taskId"), taskId);
    submit(request);
}

void ApiClient::createTask(const QString &chatId, const QString &sourceMessageId,
                           const QString &assigneeId, const QString &title,
                           const QString &description, const QString &priority,
                           const QString &dueDate, const QString &requestId)
{
    const QString operationId = requestId.isEmpty() ? idempotencyKey() : requestId;

    QJsonObject payload;
    payload.insert(QStringLiteral("chat_id"), chatId);
    if (!sourceMessageId.isEmpty())
        payload.insert(QStringLiteral("source_message_id"), sourceMessageId);
    payload.insert(QStringLiteral("assignee_id"), assigneeId);
    payload.insert(QStringLiteral("title"), title);
    if (!description.isEmpty())
        payload.insert(QStringLiteral("description"), description);
    payload.insert(QStringLiteral("priority"), priority);
    if (priority == QStringLiteral("deadline") && !dueDate.isEmpty())
        payload.insert(QStringLiteral("due_date"), dueDate);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/tasks");
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("createTask");
    request.context.insert(QStringLiteral("requestId"), operationId);
    request.context.insert(QStringLiteral("chatId"), chatId);
    request.headers.append(qMakePair(QByteArray("Idempotency-Key"),
                                    operationId.toUtf8()));
    submit(request);
}

void ApiClient::changeTaskStatus(const QString &taskId, const QString &status,
                                 const QString &comment)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("status"), status);
    if (!comment.isEmpty())
        payload.insert(QStringLiteral("comment"), comment);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/tasks/%1/status").arg(taskId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("changeTaskStatus");
    request.context.insert(QStringLiteral("taskId"), taskId);
    submit(request);
}

void ApiClient::cancelTask(const QString &taskId, const QString &reason)
{
    QJsonObject payload;
    if (!reason.isEmpty())
        payload.insert(QStringLiteral("reason"), reason);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/tasks/%1/cancel").arg(taskId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("cancelTask");
    request.context.insert(QStringLiteral("taskId"), taskId);
    submit(request);
}

void ApiClient::reopenTask(const QString &taskId, const QString &comment)
{
    QJsonObject payload;
    if (!comment.isEmpty())
        payload.insert(QStringLiteral("comment"), comment);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/tasks/%1/reopen").arg(taskId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("reopenTask");
    request.context.insert(QStringLiteral("taskId"), taskId);
    submit(request);
}

void ApiClient::getSupportInfo(const QString &userId)
{
    if (userId.isEmpty())
        return;
    PendingRequest request;
    request.method = QStringLiteral("GET");
    request.path = QStringLiteral("/admin/users/%1/support").arg(userId);
    request.operation = QStringLiteral("getSupportInfo");
    request.context.insert(QStringLiteral("userId"), userId);
    submit(request);
}

void ApiClient::recordRdpAudit(const QString &userId, const QString &host,
                               int port, const QString &client,
                               const QString &note)
{
    if (userId.isEmpty() || host.isEmpty())
        return;

    QJsonObject payload;
    payload.insert(QStringLiteral("host"), host);
    payload.insert(QStringLiteral("port"), port);
    payload.insert(QStringLiteral("client"), client);
    if (!note.isEmpty())
        payload.insert(QStringLiteral("note"), note);

    PendingRequest request;
    request.method = QStringLiteral("POST");
    request.path = QStringLiteral("/admin/users/%1/rdp-audit").arg(userId);
    request.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    request.contentType = "application/json";
    request.operation = QStringLiteral("recordRdpAudit");
    request.context.insert(QStringLiteral("userId"), userId);
    submit(request);
}

bool ApiClient::isAuthenticated() const
{
    return !m_accessToken.isEmpty();
}

QUrl ApiClient::baseUrl() const
{
    return m_baseUrl;
}

QString ApiClient::accessToken() const
{
    return m_accessToken;
}

QJsonObject ApiClient::currentUser() const
{
    return m_user;
}

QJsonObject ApiClient::serverInfo() const
{
    return m_server;
}

QString ApiClient::currentUserId() const
{
    return m_user.value(QStringLiteral("id")).toString();
}

QString ApiClient::currentUserRole() const
{
    return m_user.value(QStringLiteral("role")).toString();
}

bool ApiClient::isAdmin() const
{
    return currentUserRole() == QLatin1String("admin");
}

bool ApiClient::canCreateTasks() const
{
    const QString role = currentUserRole();
    return role == QLatin1String("admin") || role == QLatin1String("manager");
}

QSslConfiguration ApiClient::sslConfiguration() const
{
    return m_sslConfiguration;
}

QByteArray ApiClient::tlsFingerprint() const
{
    return m_pinnedFingerprint;
}

void ApiClient::submit(const PendingRequest &request)
{
    if (request.authenticated && m_accessToken.isEmpty()) {
        if (!m_refreshToken.isEmpty() && !m_refreshing) {
            m_pendingRequests.append(request);
            refreshSession();
            return;
        }
        emitFailure(request,
                    QStringLiteral("Нет активной сессии. Войдите в систему."),
                    QStringLiteral("AUTH_EXPIRED"), 401, false);
        return;
    }
    if (request.authenticated && m_refreshing) {
        m_pendingRequests.append(request);
        return;
    }
    sendNow(request);
}

QNetworkReply *ApiClient::sendNow(const PendingRequest &request)
{
    QNetworkRequest networkRequest = makeRequest(request);
    QNetworkReply *reply = nullptr;

    if (request.method == QLatin1String("GET")) {
        reply = m_network->get(networkRequest);
    } else if (request.method == QLatin1String("POST")) {
        reply = m_network->post(networkRequest, request.body);
    } else if (request.method == QLatin1String("PUT")) {
        reply = m_network->put(networkRequest, request.body);
    } else if (request.method == QLatin1String("DELETE")) {
        reply = m_network->deleteResource(networkRequest);
    } else if (request.method == QLatin1String("HEAD")) {
        reply = m_network->head(networkRequest);
    } else {
        reply = m_network->sendCustomRequest(networkRequest,
                                             request.method.toLatin1(),
                                             request.body);
    }

    if (!reply) {
        emitFailure(request, QStringLiteral("Не удалось создать сетевой запрос."),
                    QStringLiteral("INTERNAL"), 0, false);
        return nullptr;
    }

    m_inFlight.insert(reply, request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        handleReply(reply);
    });

    if (networkRequest.url().scheme() == QStringLiteral("https")
            && !m_pinnedFingerprint.isEmpty()) {
        connect(reply, &QNetworkReply::encrypted, this, [this, reply]() {
            if (!verifyPinnedChain(reply)) {
                reply->setProperty(
                    "lc_tls_error",
                    QStringLiteral("Отпечаток TLS-сертификата сервера не совпадает "
                                   "с ожидаемым. Соединение отклонено."));
                reply->abort();
            }
        });
    }

    return reply;
}

QNetworkRequest ApiClient::makeRequest(const PendingRequest &request) const
{
    QUrl url = m_baseUrl;
    QString basePath = url.path();
    while (basePath.endsWith(QLatin1Char('/')))
        basePath.chop(1);

    QString path = request.path;
    if (!path.startsWith(QLatin1Char('/')))
        path.prepend(QLatin1Char('/'));

    url.setPath(basePath + path);
    if (!request.query.isEmpty())
        url.setQuery(request.query);
    else
        url.setQuery(QString());

    QNetworkRequest networkRequest(url);
    networkRequest.setRawHeader("Accept", "application/json");
    networkRequest.setRawHeader("X-Client-Version",
                                QCoreApplication::applicationVersion().toUtf8());
    networkRequest.setRawHeader("X-Protocol-Version", "2");
    networkRequest.setRawHeader(
        "User-Agent",
        QStringLiteral("LanChat-Win7/%1 (Qt %2)")
        .arg(QCoreApplication::applicationVersion(),
             QString::fromLatin1(qVersion()))
        .toUtf8());
    if (request.authenticated && !m_accessToken.isEmpty())
        networkRequest.setRawHeader("Authorization",
                                    "Bearer " + m_accessToken.toUtf8());
    if (!request.contentType.isEmpty()) {
        networkRequest.setHeader(QNetworkRequest::ContentTypeHeader,
                                 QString::fromLatin1(request.contentType));
    }
    for (const QPair<QByteArray, QByteArray> &header : request.headers)
        networkRequest.setRawHeader(header.first, header.second);

    networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                               QNetworkRequest::SameOriginRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    int timeoutMs = 30000;
    if (request.operation == QLatin1String("uploadChunk"))
        timeoutMs = 120000;
    else if (request.operation == QLatin1String("downloadFile"))
        timeoutMs = 300000;
    networkRequest.setTransferTimeout(timeoutMs);
#endif
    applyTls(networkRequest);
    return networkRequest;
}

void ApiClient::handleReply(QNetworkReply *reply)
{
    if (!reply)
        return;

    if (reply->property("lc_ignored").toBool()) {
        m_inFlight.remove(reply);
        reply->deleteLater();
        return;
    }

    const PendingRequest request = m_inFlight.take(reply);
    const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString tlsError = reply->property("lc_tls_error").toString();
    const QNetworkReply::NetworkError networkError = reply->error();
    QByteArray body;
    if (tlsError.isEmpty() && reply->isReadable())
        body = reply->readAll();

    reply->deleteLater();

    if (!tlsError.isEmpty()) {
        emitFailure(request, tlsError, QStringLiteral("TLS"), 0, false);
        return;
    }

    if (status >= 400) {
        QString code;
        QString requestId;
        const QString message =
                replyErrorMessage(reply, status, body, &code, &requestId);
        if (status == 401 && request.authenticated && !request.retried
                && !m_refreshToken.isEmpty()) {
            PendingRequest retry = request;
            retry.retried = true;
            m_pendingRequests.append(retry);
            if (!m_refreshing)
                refreshSession();
            return;
        }
        if (status == 401 && request.authenticated) {
            expireSession(message);
            return;
        }
        emitFailure(request, message, code, status, retryableStatus(status));
        return;
    }

    if (status == 0 && networkError != QNetworkReply::NoError) {
        emitFailure(request, networkErrorMessage(networkError),
                    QStringLiteral("NETWORK"), 0, true);
        return;
    }

    if (!verifyPinnedChain(reply)) {
        emitFailure(request,
                    QStringLiteral("Отпечаток TLS-сертификата сервера не совпадает "
                                   "с ожидаемым. Соединение отклонено."),
                    QStringLiteral("TLS"), 0, false);
        return;
    }

    QJsonObject object;
    if (!body.trimmed().isEmpty()) {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            emitFailure(request,
                        QStringLiteral("Сервер вернул некорректный ответ."),
                        QStringLiteral("INVALID_RESPONSE"), status, false);
            return;
        }
        if (document.isObject()) {
            object = document.object();
        } else if (document.isArray()) {
            object.insert(QStringLiteral("items"), document.array());
        } else {
            emitFailure(request,
                        QStringLiteral("Сервер вернул неожиданный ответ."),
                        QStringLiteral("INVALID_RESPONSE"), status, false);
            return;
        }
    }

    PendingRequest dispatched = request;
    if (request.operation == QLatin1String("uploadChunk")) {
        const QByteArray received = reply->rawHeader(QByteArray("X-Upload-Received"));
        if (!received.isEmpty())
            dispatched.context.insert(QStringLiteral("receivedBytes"),
                                      received.toLongLong());
    }
    dispatchSuccess(dispatched, object, status);
}

void ApiClient::dispatchSuccess(const PendingRequest &request,
                                const QJsonObject &object, int status)
{
    Q_UNUSED(status);
    const QString operation = request.operation;

    if (operation == QLatin1String("changePassword")) {
        emit passwordChanged();
        return;
    }

    if (operation == QLatin1String("login")) {
        const QString accessToken =
                object.value(QStringLiteral("access_token")).toString();
        if (accessToken.isEmpty()) {
            emit loginFailed(QStringLiteral("В ответе сервера отсутствует токен доступа."));
            return;
        }
        if (object.value(QStringLiteral("must_change_password")).toBool()) {
            // Keep the issued session: the user changes the temporary password
            // in a modal dialog and then logs in again with the new one.
            m_accessToken = accessToken;
            m_refreshToken = object.value(QStringLiteral("refresh_token")).toString();
            m_user = object.value(QStringLiteral("user")).toObject();
            m_server = object.value(QStringLiteral("server")).toObject();
            emit passwordChangeRequired(
                QStringLiteral("Требуется смена временного пароля. "
                               "Введите новый пароль (не менее 10 символов)."));
            return;
        }

        m_accessToken = accessToken;
        m_refreshToken = object.value(QStringLiteral("refresh_token")).toString();
        m_user = object.value(QStringLiteral("user")).toObject();
        m_server = object.value(QStringLiteral("server")).toObject();
        const int expiresIn =
                qMax(60, object.value(QStringLiteral("access_expires_in")).toInt(900));
        m_accessExpiresAtMs =
                QDateTime::currentMSecsSinceEpoch() + qint64(expiresIn) * 1000;
        scheduleRefresh();
        emit loginSucceeded(m_user, m_server);
        return;
    }

    if (operation == QLatin1String("refreshSession")) {
        const QString accessToken =
                object.value(QStringLiteral("access_token")).toString();
        if (accessToken.isEmpty()) {
            m_refreshing = false;
            expireSession(QStringLiteral("Сервер не выдал новый токен. Войдите снова."));
            return;
        }
        m_refreshing = false;
        m_accessToken = accessToken;
        const QString refreshToken =
                object.value(QStringLiteral("refresh_token")).toString();
        if (!refreshToken.isEmpty())
            m_refreshToken = refreshToken;
        const int expiresIn =
                qMax(60, object.value(QStringLiteral("access_expires_in")).toInt(900));
        m_accessExpiresAtMs =
                QDateTime::currentMSecsSinceEpoch() + qint64(expiresIn) * 1000;
        scheduleRefresh();
        emit sessionRefreshed();
        replayPendingRequests();
        return;
    }

    if (operation == QLatin1String("logout"))
        return;

    if (operation == QLatin1String("listChats")) {
        emit chatsReceived(pageItems(object),
                           object.value(QStringLiteral("has_more")).toBool(),
                           object.value(QStringLiteral("next_cursor")).toString());
        return;
    }

    if (operation == QLatin1String("createDirectChat")) {
        const QString userId =
                request.context.value(QStringLiteral("userId")).toString();
        if (object.value(QStringLiteral("id")).toString().isEmpty()) {
            emit requestFailed(operation,
                               QStringLiteral("Сервер не вернул личный чат."),
                               QStringLiteral("INVALID_RESPONSE"), 0);
            return;
        }
        emit directChatReady(userId, object);
        return;
    }

    if (operation == QLatin1String("listMessages")) {
        emit messagesReceived(
            request.context.value(QStringLiteral("chatId")).toString(),
            request.context.value(QStringLiteral("beforeId")).toString(),
            pageItems(object),
            object.value(QStringLiteral("has_more")).toBool(),
            object.value(QStringLiteral("next_cursor")).toString());
        return;
    }

    if (operation == QLatin1String("sendMessage")) {
        const QString chatId =
                request.context.value(QStringLiteral("chatId")).toString();
        const QString clientMsgId =
                request.context.value(QStringLiteral("clientMsgId")).toString();
        if (object.value(QStringLiteral("id")).toString().isEmpty()) {
            emit sendMessageFailed(chatId, clientMsgId,
                                   QStringLiteral("Сервер не вернул отправленное сообщение."),
                                   false);
            return;
        }
        emit messageSent(chatId, object, clientMsgId);
        return;
    }

    if (operation == QLatin1String("markRead")) {
        const QString chatId = object.value(QStringLiteral("chat_id")).toString().isEmpty()
                ? request.context.value(QStringLiteral("chatId")).toString()
                : object.value(QStringLiteral("chat_id")).toString();
        const qint64 seq = object.contains(QStringLiteral("last_read_seq"))
                ? jsonInt64(object, QStringLiteral("last_read_seq"))
                : request.context.value(QStringLiteral("lastReadSeq")).toLongLong();
        emit chatRead(chatId, seq);
        return;
    }

    if (operation == QLatin1String("pinChat")) {
        const QString chatId = object.value(QStringLiteral("chat_id")).toString().isEmpty()
                ? request.context.value(QStringLiteral("chatId")).toString()
                : object.value(QStringLiteral("chat_id")).toString();
        qint64 pinnedAtMs = QDateTime::fromString(
            object.value(QStringLiteral("pinned_at")).toString(), Qt::ISODate)
                .toMSecsSinceEpoch();
        if (pinnedAtMs <= 0)
            pinnedAtMs = QDateTime::currentMSecsSinceEpoch();
        emit chatPinned(chatId, pinnedAtMs,
                        object.value(QStringLiteral("position")).toInt());
        return;
    }

    if (operation == QLatin1String("unpinChat")) {
        emit chatUnpinned(
            request.context.value(QStringLiteral("chatId")).toString());
        return;
    }

    if (operation == QLatin1String("getUsers")) {
        emit usersReceived(pageItems(object),
                           object.value(QStringLiteral("has_more")).toBool(),
                           object.value(QStringLiteral("next_cursor")).toString());
        return;
    }

    if (operation == QLatin1String("sync")) {
        emit syncReceived(
            object.value(QStringLiteral("events")).toArray(),
            jsonInt64(object, QStringLiteral("next_seq")),
            object.value(QStringLiteral("has_more")).toBool(),
            object.value(QStringLiteral("server_epoch")).toString(),
            jsonString(object, QStringLiteral("snapshot_seq")),
            object.value(QStringLiteral("server_time")).toString());
        return;
    }

    if (operation == QLatin1String("startUpload")) {
        const QString localId =
                request.context.value(QStringLiteral("localId")).toString();
        const QString uploadId = uploadIdFromSession(object);
        if (uploadId.isEmpty()) {
            emit uploadFailed(localId, QString(),
                              QStringLiteral("Сервер не вернул сессию загрузки."),
                              QStringLiteral("INVALID_RESPONSE"), false);
            return;
        }
        QJsonObject session = object;
        if (!session.contains(QStringLiteral("id")))
            session.insert(QStringLiteral("id"), uploadId);
        if (!session.contains(QStringLiteral("chunk_size")))
            session.insert(QStringLiteral("chunk_size"), kUploadChunkFallback);
        emit uploadStarted(localId, session);
        return;
    }

    if (operation == QLatin1String("uploadChunk")) {
        const QString localId =
                request.context.value(QStringLiteral("localId")).toString();
        const QString uploadId =
                request.context.value(QStringLiteral("uploadId")).toString();
        const qint64 total =
                request.context.value(QStringLiteral("totalSize")).toLongLong();
        qint64 received =
                request.context.value(QStringLiteral("receivedBytes")).toLongLong();
        if (received <= 0)
            received = request.context.value(QStringLiteral("offset")).toLongLong()
                    + request.context.value(QStringLiteral("chunkBytes")).toLongLong();
        emit uploadProgress(localId, uploadId, received, total);
        return;
    }

    if (operation == QLatin1String("completeUpload")) {
        const QString localId =
                request.context.value(QStringLiteral("localId")).toString();
        const QString uploadId =
                request.context.value(QStringLiteral("uploadId")).toString();
        const QJsonObject attachment =
                object.value(QStringLiteral("attachment")).toObject();
        if (attachment.value(QStringLiteral("id")).toString().isEmpty()) {
            emit uploadFailed(localId, uploadId,
                              QStringLiteral("Сервер не вернул вложение после загрузки."),
                              QStringLiteral("INVALID_RESPONSE"), false);
            return;
        }
        emit uploadCompleted(localId, uploadId, attachment);
        return;
    }

    if (operation == QLatin1String("cancelUpload")) {
        emit uploadCanceled(
            request.context.value(QStringLiteral("localId")).toString(),
            request.context.value(QStringLiteral("uploadId")).toString());
        return;
    }

    if (operation == QLatin1String("saveMessage")) {
        emit messageSaved(
            request.context.value(QStringLiteral("messageId")).toString(),
            pageItems(object),
            object.value(QStringLiteral("retention_notice")).toString());
        return;
    }

    if (operation == QLatin1String("saveFile")) {
        emit fileSaved(
            request.context.value(QStringLiteral("attachmentId")).toString(),
            object,
            object.value(QStringLiteral("retention_notice")).toString());
        return;
    }

    if (operation == QLatin1String("listSaved")) {
        emit savedItemsReceived(
            pageItems(object),
            object.value(QStringLiteral("has_more")).toBool(),
            object.value(QStringLiteral("next_cursor")).toString(),
            object.value(QStringLiteral("retention_notice")).toString());
        return;
    }

    if (operation == QLatin1String("unsave")) {
        emit savedRemoved(request.context.value(QStringLiteral("savedId")).toString());
        return;
    }

    if (operation == QLatin1String("listTasks")) {
        emit tasksReceived(
            request.context.value(QStringLiteral("role")).toString(),
            pageItems(object),
            object.value(QStringLiteral("has_more")).toBool(),
            object.value(QStringLiteral("next_cursor")).toString());
        return;
    }

    if (operation == QLatin1String("createTask")) {
        const QJsonObject task = object.value(QStringLiteral("task")).toObject();
        if (task.value(QStringLiteral("id")).toString().isEmpty()) {
            emit taskActionFailed(operation,
                                  QStringLiteral("Сервер не вернул созданное задание."));
            return;
        }
        emit taskCreated(
            request.context.value(QStringLiteral("requestId")).toString(),
            task,
            object.value(QStringLiteral("message")).toObject(),
            jsonInt64(object, QStringLiteral("seq")));
        return;
    }

    if (operation == QLatin1String("getTask")) {
        if (object.value(QStringLiteral("id")).toString().isEmpty()) {
            emit taskActionFailed(operation,
                                  QStringLiteral("Сервер не вернул задание."));
            return;
        }
        emit taskFetched(object);
        return;
    }

    if (operation == QLatin1String("updateTask")
            || operation == QLatin1String("changeTaskStatus")
            || operation == QLatin1String("cancelTask")
            || operation == QLatin1String("reopenTask")) {
        if (object.value(QStringLiteral("id")).toString().isEmpty()) {
            emit taskActionFailed(operation,
                                  QStringLiteral("Сервер не вернул задание."));
            return;
        }
        if (operation == QLatin1String("changeTaskStatus"))
            emit taskStatusChanged(object);
        else if (operation == QLatin1String("cancelTask"))
            emit taskCancelled(object);
        else if (operation == QLatin1String("reopenTask"))
            emit taskReopened(object);
        else
            emit taskUpdated(object);
        return;
    }

    if (operation == QLatin1String("getSupportInfo")) {
        emit supportInfoReceived(
            request.context.value(QStringLiteral("userId")).toString(), object);
        return;
    }

    if (operation == QLatin1String("recordRdpAudit")) {
        emit rdpAuditRecorded(
            request.context.value(QStringLiteral("userId")).toString(), object);
        return;
    }
}

void ApiClient::emitFailure(const PendingRequest &request, const QString &message,
                            const QString &code, int status, bool retryable)
{
    const QString operation = request.operation;

    if (operation == QLatin1String("login")) {
        emit loginFailed(message);
        return;
    }
    if (operation == QLatin1String("changePassword")) {
        emit passwordChangeFailed(message);
        return;
    }
    if (operation == QLatin1String("refreshSession")) {
        m_refreshing = false;
        if (status == 401 || status == 403) {
            expireSession(message);
        } else {
            emit requestFailed(operation, message, code, status);
            failQueuedRequests(message, code);
            QTimer::singleShot(60000, this, &ApiClient::refreshSession);
        }
        return;
    }
    if (operation == QLatin1String("logout"))
        return;
    if (operation == QLatin1String("listChats")) {
        emit chatsFailed(message);
        return;
    }
    if (operation == QLatin1String("listMessages")) {
        emit messagesFailed(
            request.context.value(QStringLiteral("chatId")).toString(), message);
        return;
    }
    if (operation == QLatin1String("sendMessage")) {
        emit sendMessageFailed(
            request.context.value(QStringLiteral("chatId")).toString(),
            request.context.value(QStringLiteral("clientMsgId")).toString(),
            message, retryable);
        return;
    }
    if (operation == QLatin1String("getUsers")) {
        emit usersFailed(message);
        return;
    }
    if (operation == QLatin1String("sync")) {
        emit syncFailed(message);
        return;
    }
    if (operation == QLatin1String("startUpload")
            || operation == QLatin1String("uploadChunk")
            || operation == QLatin1String("completeUpload")) {
        emit uploadFailed(
            request.context.value(QStringLiteral("localId")).toString(),
            request.context.value(QStringLiteral("uploadId")).toString(),
            message, code, retryable);
        return;
    }
    if (operation == QLatin1String("cancelUpload")) {
        emit uploadCanceled(
            request.context.value(QStringLiteral("localId")).toString(),
            request.context.value(QStringLiteral("uploadId")).toString());
        return;
    }
    if (operation == QLatin1String("listSaved")
            || operation == QLatin1String("saveMessage")
            || operation == QLatin1String("saveFile")
            || operation == QLatin1String("unsave")) {
        emit savedFailed(message);
        return;
    }
    if (operation == QLatin1String("listTasks")) {
        emit tasksFailed(
            request.context.value(QStringLiteral("role")).toString(), message);
        return;
    }
    if (operation == QLatin1String("getTask")
            || operation == QLatin1String("createTask")
            || operation == QLatin1String("updateTask")
            || operation == QLatin1String("changeTaskStatus")
            || operation == QLatin1String("cancelTask")
            || operation == QLatin1String("reopenTask")) {
        emit taskActionFailed(operation, message);
        return;
    }
    if (operation == QLatin1String("getSupportInfo")) {
        emit supportInfoFailed(
            request.context.value(QStringLiteral("userId")).toString(), message);
        return;
    }
    if (operation == QLatin1String("recordRdpAudit")) {
        emit rdpAuditFailed(
            request.context.value(QStringLiteral("userId")).toString(), message);
        return;
    }

    emit requestFailed(operation, message, code, status);
}

void ApiClient::replayPendingRequests()
{
    if (m_pendingRequests.isEmpty())
        return;
    const QList<PendingRequest> pending = m_pendingRequests;
    m_pendingRequests.clear();
    for (const PendingRequest &request : pending) {
        submit(request);
    }
}

void ApiClient::failQueuedRequests(const QString &message, const QString &code)
{
    const QList<PendingRequest> pending = m_pendingRequests;
    m_pendingRequests.clear();
    for (const PendingRequest &request : pending)
        emitFailure(request, message, code, 0, false);
}

void ApiClient::expireSession(const QString &message)
{
    const bool hadSession = !m_accessToken.isEmpty() || !m_refreshToken.isEmpty();
    stopRefreshTimer();
    abortInFlight();
    abortDownloads();
    m_refreshing = false;
    m_pendingRequests.clear();
    m_accessToken.clear();
    m_refreshToken.clear();
    m_user = QJsonObject();
    m_server = QJsonObject();
    m_accessExpiresAtMs = 0;
    if (hadSession)
        emit sessionExpired(message);
}

void ApiClient::abortInFlight()
{
    const QList<QNetworkReply *> replies = m_inFlight.keys();
    for (QNetworkReply *reply : replies) {
        if (!reply)
            continue;
        reply->setProperty("lc_ignored", true);
        reply->abort();
    }
}

void ApiClient::abortDownloads()
{
    const QList<QNetworkReply *> replies = m_downloads.values();
    for (QNetworkReply *reply : replies) {
        if (reply) {
            reply->setProperty("lc_canceled", true);
            reply->abort();
        }
    }
    m_downloads.clear();
}

void ApiClient::applyTls(QNetworkRequest &request) const
{
    request.setSslConfiguration(m_sslConfiguration);
}

bool ApiClient::verifyPinnedChain(QNetworkReply *reply) const
{
    if (m_pinnedFingerprint.isEmpty())
        return true;

    // If the pinned fingerprint belongs to a configured CA, normal Qt chain
    // validation is sufficient: the trust anchor is exactly the pinned CA.
    for (const QSslCertificate &certificate : m_caCertificates) {
        if (certificate.digest(QCryptographicHash::Sha256).toHex() == m_pinnedFingerprint)
            return true;
    }

    const QSslConfiguration configuration = reply->sslConfiguration();
    QList<QSslCertificate> chain = configuration.peerCertificateChain();
    const QSslCertificate peer = configuration.peerCertificate();
    if (!peer.isNull() && !chain.contains(peer))
        chain.append(peer);

    for (const QSslCertificate &certificate : chain) {
        if (certificate.digest(QCryptographicHash::Sha256).toHex() == m_pinnedFingerprint)
            return true;
    }
    return false;
}

bool ApiClient::loadCaCertificateFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Не удалось открыть CA-сертификат:" << path;
        return false;
    }

    const QByteArray data = file.readAll();
    QList<QSslCertificate> certificates = QSslCertificate::fromData(data, QSsl::Pem);
    if (certificates.isEmpty())
        certificates = QSslCertificate::fromData(data, QSsl::Der);
    if (certificates.isEmpty()) {
        qWarning() << "Файл не содержит сертификатов:" << path;
        return false;
    }

    m_caCertificates = certificates;
    return true;
}

void ApiClient::loadTlsSettings()
{
    m_tlsError.clear();
    QSettings settings;
    QString caFile = settings.value(QStringLiteral("tls/ca_file")).toString().trimmed();
    // The installer embeds the deployment CA. On a fresh profile this is the
    // default trust anchor; an explicit tls/ca_file still wins.
    if (caFile.isEmpty()) {
        caFile = QStringLiteral(":/lanchat-ca.crt");
    }
    if (!caFile.isEmpty() && !loadCaCertificateFile(caFile)) {
        // Fail closed: a configured private CA must never silently fall back
        // to the system trust store on a Windows 7 machine.
        m_tlsError = QStringLiteral(
                    "Не удалось загрузить CA-сертификат из tls/ca_file. "
                    "Проверьте путь и формат PEM/DER. Вход заблокирован, "
                    "пока CA не исправлен.");
        qWarning() << "CA-сертификат не загружен:" << caFile;
    }

    const QString rawPin = settings.value(QStringLiteral("tls/fingerprint_sha256")).toString();
    if (!rawPin.trimmed().isEmpty()) {
        QString compact = rawPin;
        compact.remove(QLatin1Char(':'));
        compact.remove(QLatin1Char(' '));
        compact.remove(QLatin1Char('-'));
        compact.remove(QLatin1Char('\t'));
        if (isHexFingerprint(compact)) {
            m_pinnedFingerprint = compact.toLower().toLatin1();
        } else {
            m_tlsError = QStringLiteral(
                        "Некорректный tls/fingerprint_sha256: нужны 64 hex-символа "
                        "SHA-256. Вход заблокирован до исправления настройки.");
            qWarning() << "Некорректный tls/fingerprint_sha256.";
        }
    }

    m_sslConfiguration = QSslConfiguration::defaultConfiguration();
    m_sslConfiguration.setProtocol(QSsl::TlsV1_2OrLater);
    m_sslConfiguration.setPeerVerifyMode(QSslSocket::VerifyPeer);

    // With a private CA, trust only the certificates supplied by the
    // administrator. A CA fingerprint narrows the trust anchor further.
    if (!m_caCertificates.isEmpty()) {
        QList<QSslCertificate> authorities = m_caCertificates;
        if (!m_pinnedFingerprint.isEmpty()) {
            QList<QSslCertificate> pinnedAuthorities;
            for (const QSslCertificate &certificate : m_caCertificates) {
                if (certificate.digest(QCryptographicHash::Sha256).toHex()
                        == m_pinnedFingerprint) {
                    pinnedAuthorities.append(certificate);
                }
            }
            if (!pinnedAuthorities.isEmpty())
                authorities = pinnedAuthorities;
        }
        m_sslConfiguration.setCaCertificates(authorities);
    }
}

void ApiClient::scheduleRefresh()
{
    stopRefreshTimer();
    if (m_accessToken.isEmpty() || m_refreshToken.isEmpty())
        return;

    qint64 delay = m_accessExpiresAtMs - QDateTime::currentMSecsSinceEpoch() - 60000;
    if (delay < 5000)
        delay = 5000;
    m_refreshTimer->start(static_cast<int>(qMin<qint64>(delay, 24 * 60 * 60 * 1000)));
}

void ApiClient::stopRefreshTimer()
{
    if (m_refreshTimer)
        m_refreshTimer->stop();
}

QString ApiClient::replyErrorMessage(QNetworkReply *reply, int status,
                                     const QByteArray &body, QString *code,
                                     QString *requestId)
{
    QString serverMessage;
    QString serverCode;
    QString serverRequestId;

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonObject object = document.object();
        serverMessage = object.value(QStringLiteral("message")).toString().trimmed();
        serverCode = object.value(QStringLiteral("code")).toString().trimmed();
        serverRequestId = object.value(QStringLiteral("request_id")).toString().trimmed();
    }

    if (code)
        *code = serverCode;
    if (requestId)
        *requestId = serverRequestId;

    QString message;
    if (status == 0) {
        message = networkErrorMessage(reply ? reply->error() : QNetworkReply::UnknownNetworkError);
        if (message.isEmpty() && reply && reply->error() != QNetworkReply::NoError)
            message = QStringLiteral("Не удалось связаться с сервером: %1")
                    .arg(reply->errorString());
    } else if (!serverMessage.isEmpty()) {
        message = serverMessage;
    } else {
        message = statusErrorMessage(status, serverCode);
    }

    if (message.isEmpty()) {
        message = reply && reply->error() != QNetworkReply::NoError
                ? QStringLiteral("Ошибка сети: %1").arg(reply->errorString())
                : QStringLiteral("Сервер вернул неожиданный ответ.");
    }

    if (!serverCode.isEmpty())
        qWarning() << "Ошибка API:" << status << serverCode;
    if (!serverRequestId.isEmpty())
        message += QStringLiteral("\nКод обращения: %1").arg(serverRequestId);
    return message;
}

QString ApiClient::statusErrorMessage(int status, const QString &code)
{
    switch (status) {
    case 400:
        return QStringLiteral("Некорректный запрос.");
    case 401:
        return code == QLatin1String("AUTH_INVALID")
                ? QStringLiteral("Неверное имя пользователя или пароль.")
                : QStringLiteral("Сессия недействительна. Войдите снова.");
    case 403:
        return code == QLatin1String("PASSWORD_CHANGE_REQUIRED")
                ? QStringLiteral("Требуется смена временного пароля. Обратитесь к администратору.")
                : QStringLiteral("Доступ запрещён.");
    case 404:
        return QStringLiteral("Сервер не найден по указанному адресу или ресурс недоступен.");
    case 409:
        return QStringLiteral("Конфликт на сервере. Обновите данные и повторите попытку.");
    case 410:
        return QStringLiteral("Объект удалён или больше недоступен.");
    case 413:
        return QStringLiteral("Слишком большой запрос или файл.");
    case 422:
        return QStringLiteral("Сервер отклонил данные запроса.");
    case 426:
        return QStringLiteral("Версия клиента не поддерживается сервером. Обратитесь к администратору.");
    case 429:
        return QStringLiteral("Слишком много попыток. Подождите и повторите.");
    case 503:
        return QStringLiteral("Сервер временно недоступен. Повторите позже.");
    case 507:
        return QStringLiteral("На сервере недостаточно места в хранилище.");
    default:
        if (status >= 500)
            return QStringLiteral("Внутренняя ошибка сервера. Повторите позже.");
        break;
    }
    return QString();
}

QString ApiClient::networkErrorMessage(QNetworkReply::NetworkError error)
{
    switch (error) {
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral("Сервер отклонил подключение. Проверьте адрес и порт.");
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("Сервер неожиданно закрыл соединение. Повторите попытку.");
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("Сервер не найден. Проверьте имя или IP-адрес.");
    case QNetworkReply::TimeoutError:
        return QStringLiteral("Сервер не ответил вовремя. Проверьте сеть и повторите попытку.");
    case QNetworkReply::SslHandshakeFailedError:
        return QStringLiteral("Не удалось установить защищённое соединение (TLS). "
                              "Проверьте сертификат сервера и обновления Windows.");
    case QNetworkReply::OperationCanceledError:
        return QStringLiteral("Запрос прерван или сервер не ответил вовремя.");
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
        return QStringLiteral("Соединение с локальной сетью прервано. Проверьте кабель или Wi-Fi.");
    default:
        return QString();
    }
}

bool ApiClient::isHexFingerprint(const QString &value)
{
    if (value.size() != 64)
        return false;
    for (const QChar character : value) {
        const bool digit = character >= QLatin1Char('0') && character <= QLatin1Char('9');
        const bool lower = character >= QLatin1Char('a') && character <= QLatin1Char('f');
        const bool upper = character >= QLatin1Char('A') && character <= QLatin1Char('F');
        if (!digit && !lower && !upper)
            return false;
    }
    return true;
}

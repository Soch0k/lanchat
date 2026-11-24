#include "apiclient.h"
#include "appconfig.h"
#include "cache.h"
#include "chatutils.h"
#include "models.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSharedPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

namespace {

const char *kRetentionNotice =
    "Сервис для пересылки, не для хранения. "
    "Файлы могут быть удалены автоочисткой.";

QString isoNow()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QJsonObject attachmentJson(const QString &filename, qint64 size,
                           const QString &sha256)
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("att-1")},
        {QStringLiteral("message_id"), QStringLiteral("msg-1")},
        {QStringLiteral("filename"), filename},
        {QStringLiteral("mime"), QStringLiteral("application/octet-stream")},
        {QStringLiteral("size"), static_cast<double>(size)},
        {QStringLiteral("sha256"), sha256},
        {QStringLiteral("kind"), QStringLiteral("file")},
        {QStringLiteral("thumbnail_available"), false},
        {QStringLiteral("uploaded_by"), QStringLiteral("user-1")},
        {QStringLiteral("created_at"), isoNow()},
        {QStringLiteral("protected"), false},
        {QStringLiteral("saved_reference"), false},
    };
}

QJsonObject messageJson()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("msg-1")},
        {QStringLiteral("chat_id"), QStringLiteral("chat-1")},
        {QStringLiteral("seq"), 1},
        {QStringLiteral("sender_id"), QStringLiteral("user-1")},
        {QStringLiteral("type"), QStringLiteral("file")},
        {QStringLiteral("text"), QStringLiteral("файл")},
        {QStringLiteral("attachments"),
         QJsonArray{attachmentJson(QStringLiteral("file.bin"), 8,
                                   QString(64, QLatin1Char('a')))}},
        {QStringLiteral("client_msg_id"), QStringLiteral("cmid-1")},
        {QStringLiteral("created_at"), isoNow()},
    };
}

QJsonObject savedItemJson()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("saved-1")},
        {QStringLiteral("user_id"), QStringLiteral("user-1")},
        {QStringLiteral("message_id"), QStringLiteral("msg-1")},
        {QStringLiteral("attachment_id"), QStringLiteral("att-1")},
        {QStringLiteral("created_at"), isoNow()},
        {QStringLiteral("protected"), false},
        {QStringLiteral("retention_notice"), QString::fromUtf8(kRetentionNotice)},
        {QStringLiteral("message"), messageJson()},
        {QStringLiteral("attachment"),
         attachmentJson(QStringLiteral("file.bin"), 8,
                        QString(64, QLatin1Char('a')))},
    };
}

class MockServer
{
public:
    bool start()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server,
                         [this]() {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                QObject::connect(socket, &QTcpSocket::readyRead, socket,
                                 [this, socket, buffer]() {
                            if (socket->property("handled").toBool()) {
                                socket->readAll();
                                return;
                            }
                            buffer->append(socket->readAll());
                            const int headerEnd = buffer->indexOf("\r\n\r\n");
                            if (headerEnd < 0) {
                                return;
                            }
                            const QByteArray header = buffer->left(headerEnd);
                            const QList<QByteArray> lines = header.split('\n');
                            if (lines.isEmpty()) {
                                return;
                            }
                            const QList<QByteArray> requestLine =
                                lines.first().trimmed().split(' ');
                            if (requestLine.size() < 2) {
                                return;
                            }
                            QHash<QByteArray, QByteArray> headers;
                            for (int index = 1; index < lines.size(); ++index) {
                                const QByteArray line = lines.at(index).trimmed();
                                const int colon = line.indexOf(':');
                                if (colon > 0) {
                                    headers.insert(line.left(colon).trimmed().toLower(),
                                                   line.mid(colon + 1).trimmed());
                                }
                            }
                            const int contentLength =
                                headers.value("content-length").toInt();
                            if (buffer->size()
                                < headerEnd + 4 + contentLength) {
                                return;
                            }
                            const QByteArray body = buffer->mid(
                                headerEnd + 4, contentLength);
                            socket->setProperty("handled", true);
                            handleRequest(socket, requestLine.at(0),
                                          requestLine.at(1), headers, body);
                        });
                QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                 &QObject::deleteLater);
            }
        });
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const { return m_server.serverPort(); }

    QByteArray lastMessageBody;
    QByteArray lastPasswordBody;
    QByteArray lastUpdateQuery;
    int chunkCount = 0;
    qint64 receivedBytes = 0;

private:
    void respond(QTcpSocket *socket, int status, const QByteArray &body,
                 const QByteArray &contentType = "application/json",
                 const QList<QPair<QByteArray, QByteArray>> &extraHeaders = {})
    {
        QByteArray reason;
        switch (status) {
        case 200: reason = "OK"; break;
        case 201: reason = "Created"; break;
        case 204: reason = "No Content"; break;
        case 400: reason = "Bad Request"; break;
        case 401: reason = "Unauthorized"; break;
        case 404: reason = "Not Found"; break;
        case 409: reason = "Conflict"; break;
        case 410: reason = "Gone"; break;
        case 422: reason = "Unprocessable Entity"; break;
        case 503: reason = "Service Unavailable"; break;
        case 507: reason = "Insufficient Storage"; break;
        default: reason = "Error"; break;
        }
        QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " "
            + reason + "\r\n";
        response += "Content-Length: " + QByteArray::number(body.size())
            + "\r\n";
        response += "Connection: close\r\n";
        if (!contentType.isEmpty()) {
            response += "Content-Type: " + contentType + "\r\n";
        }
        for (const auto &header : extraHeaders) {
            response += header.first + ": " + header.second + "\r\n";
        }
        response += "\r\n";
        response += body;
        socket->write(response);
        socket->disconnectFromHost();
    }

    void respondJson(QTcpSocket *socket, int status, const QJsonObject &object)
    {
        respond(socket, status,
                QJsonDocument(object).toJson(QJsonDocument::Compact));
    }

    void respondError(QTcpSocket *socket, int status, const QString &code,
                      const QString &message,
                      const QJsonObject &details = QJsonObject())
    {
        respondJson(socket, status,
                    QJsonObject{
                        {QStringLiteral("code"), code},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("details"), details},
                        {QStringLiteral("request_id"), QStringLiteral("test")},
                    });
    }

    void handleRequest(QTcpSocket *socket, const QByteArray &method,
                       const QByteArray &rawTarget,
                       const QHash<QByteArray, QByteArray> &headers,
                       const QByteArray &body)
    {
        const int queryIndex = rawTarget.indexOf('?');
        const QByteArray path = queryIndex >= 0 ? rawTarget.left(queryIndex)
                                                : rawTarget;
        const QJsonObject payload =
            QJsonDocument::fromJson(body).object();

        if (method == "POST" && path == "/api/v1/auth/login") {
            const bool temporary =
                payload.value(QStringLiteral("username")).toString()
                == QStringLiteral("temp");
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("access_token"),
                             QStringLiteral("test-access")},
                            {QStringLiteral("refresh_token"),
                             QStringLiteral("test-refresh")},
                            {QStringLiteral("access_expires_in"), 3600},
                            {QStringLiteral("must_change_password"), temporary},
                            {QStringLiteral("user"),
                             QJsonObject{
                                 {QStringLiteral("id"),
                                  QStringLiteral("user-1")},
                                 {QStringLiteral("username"),
                                  temporary ? QStringLiteral("temp")
                                            : QStringLiteral("tester")},
                                 {QStringLiteral("full_name"),
                                  QStringLiteral("Тестовый пользователь")},
                             }},
                            {QStringLiteral("server"), QJsonObject{}},
                        });
            return;
        }

        if (method == "POST" && path == "/api/v1/me/password") {
            lastPasswordBody = body;
            if (payload.value(QStringLiteral("current_password")).toString()
                == QStringLiteral("bad")) {
                respondError(socket, 401, QStringLiteral("AUTH_INVALID"),
                             QStringLiteral("Неверный текущий пароль"));
                return;
            }
            respond(socket, 204, QByteArray(), QByteArray());
            return;
        }

        if (method == "GET" && path == "/api/v1/client/update") {
            lastUpdateQuery = rawTarget.mid(queryIndex + 1);
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("update_available"), true},
                            {QStringLiteral("latest_version"),
                             QStringLiteral("9.9.9")},
                            {QStringLiteral("download_url"),
                             QStringLiteral(
                                 "/api/v1/client/update/file/linux")},
                            {QStringLiteral("sha256"), QString(64, QLatin1Char('b'))},
                            {QStringLiteral("mandatory"), false},
                            {QStringLiteral("notes"),
                             QStringLiteral("Тестовое обновление")},
                        });
            return;
        }

        if (method == "POST" && path == "/api/v1/uploads") {
            const QString filename =
                payload.value(QStringLiteral("filename")).toString();
            if (filename == QStringLiteral("quota.bin")) {
                respondError(
                    socket, 507, QStringLiteral("QUOTA_EXCEEDED"),
                    QStringLiteral("Недостаточно места в хранилище"),
                    QJsonObject{
                        {QStringLiteral("quota_effective_today"),
                         13958643712.0},
                        {QStringLiteral("used_bytes"), 13950000000.0},
                        {QStringLiteral("reserved_bytes"), 104857600.0},
                        {QStringLiteral("requested_bytes"), 104857600.0},
                    });
                return;
            }
            if (filename == QStringLiteral("disk.bin")) {
                respondError(
                    socket, 507, QStringLiteral("DISK_FULL"),
                    QStringLiteral("Недостаточно свободного места на диске"),
                    QJsonObject{
                        {QStringLiteral("disk_free_bytes"), 524288000.0},
                        {QStringLiteral("disk_reserve_bytes"), 1073741824.0},
                    });
                return;
            }
            if (filename == QStringLiteral("cleanup.bin")) {
                respondError(
                    socket, 503, QStringLiteral("CLEANUP_IN_PROGRESS"),
                    QStringLiteral("Идёт очистка хранилища"),
                    QJsonObject{
                        {QStringLiteral("retry_after_seconds"), 3},
                    });
                return;
            }

            const qint64 size =
                static_cast<qint64>(payload.value(QStringLiteral("size"))
                                        .toDouble());
            const QString sha256 =
                payload.value(QStringLiteral("sha256")).toString();
            receivedBytes = 0;
            respondJson(
                socket, 201,
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("up-1")},
                    {QStringLiteral("user_id"), QStringLiteral("user-1")},
                    {QStringLiteral("filename"), filename},
                    {QStringLiteral("size"), static_cast<double>(size)},
                    {QStringLiteral("sha256"), sha256},
                    {QStringLiteral("mime"),
                     payload.value(QStringLiteral("mime")).toString()},
                    {QStringLiteral("chunk_size"), 4},
                    {QStringLiteral("received_bytes"), 0},
                    {QStringLiteral("reserved_bytes"),
                     static_cast<double>(size)},
                    {QStringLiteral("status"), QStringLiteral("active")},
                    {QStringLiteral("created_at"), isoNow()},
                    {QStringLiteral("expires_at"),
                     QDateTime::currentDateTimeUtc()
                         .addSecs(3600)
                         .toString(Qt::ISODate)},
                });
            return;
        }

        if (method == "PUT" && path == "/api/v1/uploads/up-1") {
            const QByteArray contentRange = headers.value("content-range");
            const QList<QByteArray> parts = contentRange.split(' ');
            if (parts.size() != 2) {
                respondError(socket, 400, QStringLiteral("VALIDATION"),
                             QStringLiteral("Нет Content-Range"));
                return;
            }
            const QList<QByteArray> range = parts.at(1).split('/');
            const QList<QByteArray> offsets = range.value(0).split('-');
            const qint64 start = offsets.value(0).toLongLong();
            const qint64 end = offsets.value(1).toLongLong();
            if (start != receivedBytes) {
                respondError(
                    socket, 409, QStringLiteral("OFFSET_MISMATCH"),
                    QStringLiteral("Неверный offset чанка"),
                    QJsonObject{
                        {QStringLiteral("expected_offset"),
                         static_cast<double>(receivedBytes)},
                        {QStringLiteral("received_offset"),
                         static_cast<double>(start)},
                    });
                return;
            }
            receivedBytes = end + 1;
            ++chunkCount;
            respond(socket, 204, QByteArray(), QByteArray(),
                    {{"X-Upload-Received",
                      QByteArray::number(receivedBytes)}});
            return;
        }

        if (method == "POST" && path == "/api/v1/uploads/up-1/complete") {
            const QString sha256 =
                payload.value(QStringLiteral("sha256")).toString();
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("upload"),
                     QJsonObject{
                         {QStringLiteral("id"), QStringLiteral("up-1")},
                         {QStringLiteral("user_id"),
                          QStringLiteral("user-1")},
                         {QStringLiteral("filename"),
                          QStringLiteral("file.bin")},
                         {QStringLiteral("size"), 8},
                         {QStringLiteral("sha256"), sha256},
                         {QStringLiteral("mime"),
                          QStringLiteral("application/octet-stream")},
                         {QStringLiteral("chunk_size"), 4},
                         {QStringLiteral("received_bytes"), 8},
                         {QStringLiteral("reserved_bytes"), 8},
                         {QStringLiteral("status"),
                          QStringLiteral("completed")},
                         {QStringLiteral("attachment_id"),
                          QStringLiteral("att-1")},
                         {QStringLiteral("created_at"), isoNow()},
                         {QStringLiteral("expires_at"), isoNow()},
                     }},
                    {QStringLiteral("attachment"),
                     attachmentJson(QStringLiteral("file.bin"), 8, sha256)},
                    {QStringLiteral("reservation_retained_until"),
                     QDateTime::currentDateTimeUtc()
                         .addSecs(3600)
                         .toString(Qt::ISODate)},
                });
            return;
        }

        if (method == "POST" && path == "/api/v1/chats/chat-1/messages") {
            lastMessageBody = body;
            respondJson(socket, 201, messageJson());
            return;
        }

        if (method == "POST" && path == "/api/v1/messages/msg-1/save") {
            respondJson(
                socket, 201,
                QJsonObject{
                    {QStringLiteral("items"), QJsonArray{savedItemJson()}},
                    {QStringLiteral("retention_notice"),
                     QString::fromUtf8(kRetentionNotice)},
                });
            return;
        }

        if (method == "GET" && path == "/api/v1/saved") {
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("items"), QJsonArray{savedItemJson()}},
                    {QStringLiteral("has_more"), false},
                    {QStringLiteral("next_cursor"), QString()},
                    {QStringLiteral("retention_notice"),
                     QString::fromUtf8(kRetentionNotice)},
                });
            return;
        }

        if (method == "DELETE" && path == "/api/v1/saved/saved-1") {
            respond(socket, 204, QByteArray(), QByteArray());
            return;
        }

        if (method == "GET" && path == "/api/v1/files/att-1") {
            respond(socket, 200, QByteArrayLiteral("hello-file"),
                    QByteArrayLiteral("application/octet-stream"));
            return;
        }

        respondError(socket, 404, QStringLiteral("NOT_FOUND"),
                     QStringLiteral("Не найдено"));
    }

    QTcpServer m_server;
};

} // namespace

class FilesApiTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_directory.isValid());
        QVERIFY(m_server.start());

        m_api = new ApiClient(this);
        QVERIFY(m_api->setServerUrl(
            QStringLiteral("http://127.0.0.1:%1").arg(m_server.port())));
        m_api->setTimeoutMs(5000);

        QSignalSpy loginSpy(m_api, &ApiClient::loginSucceeded);
        m_api->login(QStringLiteral("tester"), QStringLiteral("secret"));
        QTRY_COMPARE_WITH_TIMEOUT(loginSpy.count(), 1, 5000);
        QVERIFY(m_api->hasSession());
    }

    void cleanupTestCase()
    {
        delete m_api;
        m_api = nullptr;
    }

    void loginWithTemporaryPasswordAndChange()
    {
        ApiClient client;
        QVERIFY(client.setServerUrl(
            QStringLiteral("http://127.0.0.1:%1").arg(m_server.port())));
        client.setTimeoutMs(5000);

        QSignalSpy login(&client, &ApiClient::loginSucceeded);
        client.login(QStringLiteral("temp"), QStringLiteral("11111111"));
        QTRY_COMPARE_WITH_TIMEOUT(login.count(), 1, 5000);
        QCOMPARE(login.at(0).at(2).toBool(), true);
        QCOMPARE(login.at(0).at(0).value<QJsonObject>()
                     .value(QStringLiteral("username")).toString(),
                 QStringLiteral("temp"));

        QSignalSpy changed(&client, &ApiClient::passwordChanged);
        client.changePassword(QStringLiteral("11111111"),
                              QStringLiteral("new-password-1"));
        QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 1, 5000);
        QCOMPARE(QJsonDocument::fromJson(m_server.lastPasswordBody)
                     .object()
                     .value(QStringLiteral("current_password")).toString(),
                 QStringLiteral("11111111"));
        QCOMPARE(QJsonDocument::fromJson(m_server.lastPasswordBody)
                     .object()
                     .value(QStringLiteral("new_password")).toString(),
                 QStringLiteral("new-password-1"));

        QSignalSpy failed(&client, &ApiClient::requestFailedDetailed);
        QSignalSpy unauthorized(&client, &ApiClient::unauthorized);
        client.changePassword(QStringLiteral("bad"),
                              QStringLiteral("new-password-2"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(unauthorized.count(), 0);
        QVERIFY(failed.at(0).at(1).toString().contains(
            QStringLiteral("Неверный текущий пароль")));
        QCOMPARE(failed.at(0).at(2).toString(),
                 QStringLiteral("AUTH_INVALID"));
    }

    void checkForUpdateParsesResponse()
    {
        QSignalSpy checked(m_api, &ApiClient::clientUpdateChecked);
        m_api->checkForUpdate();
        QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 5000);
        const QJsonObject info = checked.at(0).at(0).toJsonObject();
        QVERIFY(info.value(QStringLiteral("update_available")).toBool());
        QCOMPARE(info.value(QStringLiteral("latest_version")).toString(),
                 QStringLiteral("9.9.9"));
        QVERIFY(m_server.lastUpdateQuery.contains("platform="));
        QVERIFY(m_server.lastUpdateQuery.contains("version="));
    }

    void byteSizeUsesCyrillicUnits()
    {
        QCOMPARE(formatByteSize(10LL * 1024 * 1024 * 1024),
                 QStringLiteral("10,0 ГБ"));
        QCOMPARE(formatByteSize(512LL * 1024 * 1024),
                 QStringLiteral("512 МБ"));
        QVERIFY(!formatByteSize(1024LL * 1024).contains(
            QStringLiteral("Ð")));
    }

    void bundledCaCopiedOnFirstRun()
    {
        AppConfig config;
        config.setTlsCaFile(QString());
        const QString path = config.ensureBundledCa();
        QVERIFY(!path.isEmpty());
        QVERIFY(QFile::exists(path));
        QCOMPARE(config.tlsCaFile(), path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.read(27).startsWith("-----BEGIN CERTIFICATE"));
        QCOMPARE(AppConfig::defaultServerUrl(),
                 QStringLiteral("https://192.168.10.6:8443"));
    }

    void chatSearchAndNewChatCandidates()
    {
        Chat chat;
        chat.id = QStringLiteral("chat-1");
        chat.type = QStringLiteral("direct");
        ChatMember member;
        member.userId = QStringLiteral("user-2");
        chat.members.append(member);

        QVERIFY(ChatFilters::chatMatchesSearch(
            QStringLiteral("Иван Петров"), QStringLiteral("Отчёт готов"),
            QStringLiteral("петров")));
        QVERIFY(ChatFilters::chatMatchesSearch(
            QStringLiteral("Иван Петров"), QStringLiteral("Отчёт готов"),
            QStringLiteral("отчёт")));
        QVERIFY(!ChatFilters::chatMatchesSearch(
            QStringLiteral("Иван Петров"), QStringLiteral("Отчёт готов"),
            QStringLiteral("бухгалтерия")));
        QCOMPARE(ChatFilters::directPeerId(chat, QStringLiteral("user-1")),
                 QStringLiteral("user-2"));

        QVector<UserSummary> users;
        UserSummary existing;
        existing.id = QStringLiteral("user-2");
        existing.username = QStringLiteral("ivan");
        existing.fullName = QStringLiteral("Иван Петров");
        existing.status = QStringLiteral("active");
        users.append(existing);

        UserSummary fresh;
        fresh.id = QStringLiteral("user-3");
        fresh.username = QStringLiteral("anna");
        fresh.fullName = QStringLiteral("Анна Смирнова");
        fresh.status = QStringLiteral("active");
        users.append(fresh);

        UserSummary disabled;
        disabled.id = QStringLiteral("user-4");
        disabled.username = QStringLiteral("off");
        disabled.fullName = QStringLiteral("Отключённый");
        disabled.status = QStringLiteral("disabled");
        users.append(disabled);

        UserSummary self;
        self.id = QStringLiteral("user-1");
        self.username = QStringLiteral("me");
        self.fullName = QStringLiteral("Я");
        self.status = QStringLiteral("active");
        users.append(self);

        const QVector<UserSummary> candidates =
            ChatFilters::newChatCandidates(users, QVector<Chat>{chat},
                                           QStringLiteral("user-1"));
        QCOMPARE(candidates.size(), 1);
        QCOMPARE(candidates.first().id, QStringLiteral("user-3"));

        const QVector<UserSummary> filtered =
            ChatFilters::newChatCandidates(users, QVector<Chat>{chat},
                                           QStringLiteral("user-1"),
                                           QStringLiteral("анна"));
        QCOMPARE(filtered.size(), 1);
        QCOMPARE(filtered.first().id, QStringLiteral("user-3"));
    }

    void uploadChunkAndSend()
    {
        const QByteArray payload = QByteArrayLiteral("abcdefgh");
        const QString sha256 = QString::fromLatin1(
            QCryptographicHash::hash(payload, QCryptographicHash::Sha256)
                .toHex());

        QSignalSpy started(m_api, &ApiClient::uploadStarted);
        QSignalSpy chunkAccepted(m_api, &ApiClient::uploadChunkAccepted);
        QSignalSpy completed(m_api, &ApiClient::uploadCompleted);
        QSignalSpy sent(m_api, &ApiClient::messageSent);

        m_api->startUpload(QStringLiteral("file.bin"), payload.size(), sha256,
                           QStringLiteral("application/octet-stream"),
                           QStringLiteral("local-upload-1"));
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 5000);
        const UploadSession session =
            qvariant_cast<UploadSession>(started.at(0).at(1));
        QCOMPARE(session.id, QStringLiteral("up-1"));
        QCOMPARE(session.chunkSize, qint64(4));

        m_api->uploadChunk(QStringLiteral("local-upload-1"),
                           QStringLiteral("up-1"), 0, payload.left(4),
                           payload.size());
        QTRY_COMPARE_WITH_TIMEOUT(chunkAccepted.count(), 1, 5000);
        QCOMPARE(chunkAccepted.at(0).at(2).toLongLong(), qint64(4));

        m_api->uploadChunk(QStringLiteral("local-upload-1"),
                           QStringLiteral("up-1"), 4, payload.mid(4),
                           payload.size());
        QTRY_COMPARE_WITH_TIMEOUT(chunkAccepted.count(), 2, 5000);
        QCOMPARE(chunkAccepted.at(1).at(2).toLongLong(), qint64(8));
        QCOMPARE(m_server.chunkCount, 2);

        m_api->completeUpload(QStringLiteral("local-upload-1"),
                              QStringLiteral("up-1"), sha256);
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 5000);
        const Attachment attachment =
            qvariant_cast<Attachment>(completed.at(0).at(2));
        QCOMPARE(attachment.id, QStringLiteral("att-1"));
        QCOMPARE(attachment.size, qint64(8));

        m_api->sendMessage(QStringLiteral("chat-1"), QStringLiteral("файл"),
                           QStringLiteral("cmid-1"), QString(),
                           QStringList{QStringLiteral("att-1")});
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 5000);
        QVERIFY(m_server.lastMessageBody.contains("\"attachment_ids\""));
        QVERIFY(m_server.lastMessageBody.contains("att-1"));
    }

    void quotaDiskAndCleanupMessages()
    {
        const QString sha256(64, QLatin1Char('b'));
        QSignalSpy failed(m_api, &ApiClient::uploadFailed);

        m_api->startUpload(QStringLiteral("quota.bin"), 1024, sha256,
                           QStringLiteral("application/octet-stream"),
                           QStringLiteral("local-quota"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(3).toString(),
                 QStringLiteral("QUOTA_EXCEEDED"));
        const QString quotaMessage = failed.at(0).at(2).toString();
        QVERIFY2(quotaMessage.contains(QStringLiteral("квот")),
                 qPrintable(quotaMessage));
        QVERIFY2(quotaMessage.contains(QStringLiteral("Файл не загружен")),
                 qPrintable(quotaMessage));

        failed.clear();
        m_api->startUpload(QStringLiteral("disk.bin"), 1024, sha256,
                           QStringLiteral("application/octet-stream"),
                           QStringLiteral("local-disk"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(3).toString(),
                 QStringLiteral("DISK_FULL"));
        const QString diskMessage = failed.at(0).at(2).toString();
        QVERIFY2(diskMessage.contains(QStringLiteral("диск")),
                 qPrintable(diskMessage));

        failed.clear();
        m_api->startUpload(QStringLiteral("cleanup.bin"), 1024, sha256,
                           QStringLiteral("application/octet-stream"),
                           QStringLiteral("local-cleanup"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(3).toString(),
                 QStringLiteral("CLEANUP_IN_PROGRESS"));
        const QString cleanupMessage = failed.at(0).at(2).toString();
        QVERIFY2(cleanupMessage.contains(QStringLiteral("очистк")),
                 qPrintable(cleanupMessage));
        QVERIFY(failed.at(0).at(4).toBool());
    }

    void savedItemsFlow()
    {
        QSignalSpy saved(m_api, &ApiClient::messageSaved);
        QSignalSpy savedList(m_api, &ApiClient::savedItemsReceived);
        QSignalSpy removed(m_api, &ApiClient::savedRemoved);

        m_api->saveMessage(QStringLiteral("msg-1"),
                           QStringList{QStringLiteral("att-1")});
        QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 5000);
        const QVector<SavedItem> items =
            qvariant_cast<QVector<SavedItem>>(saved.at(0).at(1));
        QCOMPARE(items.size(), 1);
        QCOMPARE(items.first().id, QStringLiteral("saved-1"));
        QCOMPARE(items.first().messageId, QStringLiteral("msg-1"));
        QVERIFY(!items.first().protectedFlag);
        QVERIFY(items.first().retentionNotice.contains(
            QStringLiteral("не для хранения")));

        m_api->listSaved(50);
        QTRY_COMPARE_WITH_TIMEOUT(savedList.count(), 1, 5000);
        const QVector<SavedItem> listed =
            qvariant_cast<QVector<SavedItem>>(savedList.at(0).at(0));
        QCOMPARE(listed.size(), 1);
        const QString notice = savedList.at(0).at(3).toString();
        QVERIFY2(notice.contains(QStringLiteral("Сервис для пересылки")),
                 qPrintable(notice));
        QVERIFY2(notice.contains(QStringLiteral("автоочисткой")),
                 qPrintable(notice));

        m_api->unsave(QStringLiteral("saved-1"));
        QTRY_COMPARE_WITH_TIMEOUT(removed.count(), 1, 5000);
        QCOMPARE(removed.at(0).at(0).toString(),
                 QStringLiteral("saved-1"));
    }

    void downloadFileWithProgress()
    {
        const QString path = m_directory.filePath(QStringLiteral("download.bin"));
        QFile::remove(path);

        QSignalSpy progress(m_api, &ApiClient::downloadProgress);
        QSignalSpy finished(m_api, &ApiClient::downloadFinished);
        QSignalSpy failed(m_api, &ApiClient::downloadFailed);
        m_api->downloadFile(QStringLiteral("att-1"), path,
                            QStringLiteral("local-download"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
        QCOMPARE(failed.count(), 0);
        QVERIFY(progress.count() > 0);
        QCOMPARE(progress.last().at(2).toLongLong(), qint64(10));
        QCOMPARE(finished.at(0).at(2).toString(), path);

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArrayLiteral("hello-file"));
    }

    void cacheStoresAttachmentMetadataAndSavedRefs()
    {
        Cache cache;
        const QString path = m_directory.filePath(QStringLiteral("cache.sqlite"));
        QVERIFY2(cache.open(path), qPrintable(cache.lastError()));

        Attachment attachment;
        attachment.id = QStringLiteral("att-1");
        attachment.filename = QStringLiteral("отчёт.pdf");
        attachment.mime = QStringLiteral("application/pdf");
        attachment.size = 4096;
        attachment.sha256 = QString(64, QLatin1Char('c'));
        attachment.kind = QStringLiteral("document");

        Message message;
        message.id = QStringLiteral("msg-1");
        message.chatId = QStringLiteral("chat-1");
        message.seq = 7;
        message.senderId = QStringLiteral("user-1");
        message.type = QStringLiteral("file");
        message.text = QStringLiteral("отчёт");
        message.createdAtMs = QDateTime::currentMSecsSinceEpoch();
        message.attachments = {attachment};
        message.attachmentCount = 1;
        QVERIFY2(cache.saveMessage(message), qPrintable(cache.lastError()));

        const QVector<Message> loaded =
            cache.loadMessages(QStringLiteral("chat-1"));
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded.first().attachments.size(), 1);
        QCOMPARE(loaded.first().attachments.first().filename,
                 QStringLiteral("отчёт.pdf"));
        QCOMPARE(loaded.first().attachments.first().size, qint64(4096));
        QCOMPARE(loaded.first().attachmentCount, 1);

        SavedItem item;
        item.id = QStringLiteral("saved-1");
        item.userId = QStringLiteral("user-1");
        item.messageId = QStringLiteral("msg-1");
        item.attachmentId = QStringLiteral("att-1");
        item.createdAtMs = QDateTime::currentMSecsSinceEpoch();
        item.retentionNotice = QString::fromUtf8(kRetentionNotice);
        item.message = message;
        item.hasMessage = true;
        item.attachment = attachment;
        item.hasAttachment = true;
        QVERIFY2(cache.saveSavedItems({item}), qPrintable(cache.lastError()));

        const QVector<SavedItem> saved = cache.loadSavedItems();
        QCOMPARE(saved.size(), 1);
        QCOMPARE(saved.first().id, QStringLiteral("saved-1"));
        QVERIFY(saved.first().hasMessage);
        QVERIFY(saved.first().hasAttachment);
        QVERIFY(saved.first().retentionNotice.contains(
            QStringLiteral("не для хранения")));

        QVERIFY(cache.removeSavedItem(QStringLiteral("saved-1")));
        QCOMPARE(cache.loadSavedItems().size(), 0);
        QVERIFY(cache.removeMessage(QStringLiteral("msg-1")));
        QCOMPARE(cache.loadMessages(QStringLiteral("chat-1")).size(), 0);
    }

    void cachePrunesHistoryToLatestTen()
    {
        Cache cache;
        const QString path =
            m_directory.filePath(QStringLiteral("cache-prune.sqlite"));
        QVERIFY2(cache.open(path), qPrintable(cache.lastError()));

        QVector<Message> messages;
        for (int index = 1; index <= 15; ++index) {
            Message message;
            message.id = QStringLiteral("msg-%1").arg(index);
            message.chatId = QStringLiteral("chat-prune");
            message.seq = index;
            message.senderId = QStringLiteral("user-1");
            message.text = QStringLiteral("message %1").arg(index);
            message.createdAtMs = 1767225600000 + index * 1000;
            messages.append(message);
        }
        QVERIFY2(cache.saveMessages(messages), qPrintable(cache.lastError()));

        const QStringList removed =
            cache.pruneMessages(QStringLiteral("chat-prune"));
        QCOMPARE(removed.size(), 5);
        const QSet<QString> removedSet(removed.cbegin(), removed.cend());
        for (int index = 1; index <= 5; ++index) {
            QVERIFY(removedSet.contains(
                QStringLiteral("msg-%1").arg(index)));
        }
        QVERIFY(!removedSet.contains(QStringLiteral("msg-6")));

        const QVector<Message> remaining =
            cache.loadMessages(QStringLiteral("chat-prune"));
        QCOMPARE(remaining.size(), 10);
        QCOMPARE(remaining.first().seq, qint64(6));
        QCOMPARE(remaining.last().seq, qint64(15));

        // Повторное применение события идемпотентно.
        QCOMPARE(cache.pruneMessages(QStringLiteral("chat-prune")).size(), 0);
        QCOMPARE(cache.loadMessages(QStringLiteral("chat-prune")).size(), 10);
    }

private:
    MockServer m_server;
    ApiClient *m_api = nullptr;
    QTemporaryDir m_directory;
};

QTEST_GUILESS_MAIN(FilesApiTest)

#include "tst_files.moc"

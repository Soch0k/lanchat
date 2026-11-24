#include "adminpage.h"
#include "adminutils.h"
#include "apiclient.h"
#include "models.h"

#include <QDateTime>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QRegularExpression>
#include <QSharedPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

namespace {

constexpr qint64 kGiB = 1024LL * 1024LL * 1024LL;

QString isoNow()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QJsonObject adminUserJson(const QString &status = QStringLiteral("active"),
                          const QString &role = QStringLiteral("employee"),
                          const QString &fullName =
                              QStringLiteral("Иван Петров"))
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("user-2")},
        {QStringLiteral("username"), QStringLiteral("ivan")},
        {QStringLiteral("full_name"), fullName},
        {QStringLiteral("position"), QStringLiteral("Инженер")},
        {QStringLiteral("role"), role},
        {QStringLiteral("status"), status},
        {QStringLiteral("workplace"),
         QJsonObject{{QStringLiteral("id"), QStringLiteral("wp-1")},
                     {QStringLiteral("name"), QStringLiteral("Офис")}}},
        {QStringLiteral("department"),
         QJsonObject{{QStringLiteral("id"), QStringLiteral("dep-1")},
                     {QStringLiteral("name"),
                      QStringLiteral("Разработка")}}},
        {QStringLiteral("manager_id"), QStringLiteral("user-1")},
        {QStringLiteral("email"), QStringLiteral("ivan@example.local")},
        {QStringLiteral("phone"), QStringLiteral("+7 900 000-00-00")},
        {QStringLiteral("created_at"), isoNow()},
        {QStringLiteral("updated_at"), isoNow()},
        {QStringLiteral("last_seen_at"), isoNow()},
    };
}

QJsonObject storageSettingsJson(qint64 quota = 10 * kGiB,
                                qint64 extra = 3 * kGiB,
                                qint64 cleanup = 1 * kGiB)
{
    return QJsonObject{
        {QStringLiteral("quota_bytes"), static_cast<double>(quota)},
        {QStringLiteral("daily_extra_quota_bytes"),
         static_cast<double>(extra)},
        {QStringLiteral("quota_effective_today"),
         static_cast<double>(quota + extra)},
        {QStringLiteral("cleanup_bytes"), static_cast<double>(cleanup)},
        {QStringLiteral("timezone"), QStringLiteral("Europe/Moscow")},
        {QStringLiteral("disk_pressure_cleanup"), true},
        {QStringLiteral("protect_active_tasks"), true},
        {QStringLiteral("task_grace_days"), 0},
        {QStringLiteral("task_protection_max_days"), 30},
        {QStringLiteral("max_file_bytes"),
         static_cast<double>(2 * kGiB)},
        {QStringLiteral("max_reserved_bytes_per_user"),
         static_cast<double>(5 * kGiB)},
        {QStringLiteral("upload_session_ttl_seconds"), 86400},
        {QStringLiteral("disk_reserve_mode"), QStringLiteral("auto")},
        {QStringLiteral("disk_reserve_bytes"),
         static_cast<double>(kGiB)},
        {QStringLiteral("blocked_extensions"),
         QJsonArray{QStringLiteral(".exe")}},
        {QStringLiteral("clamav_enabled"), false},
        {QStringLiteral("volume_bytes"),
         static_cast<double>(100 * kGiB)},
        {QStringLiteral("q_plus_e_volume_ratio"), 0.13},
        {QStringLiteral("uploads_blocked"), false},
        {QStringLiteral("warnings"), QJsonArray()},
        {QStringLiteral("updated_at"), isoNow()},
    };
}

QJsonObject storageUsageJson()
{
    return QJsonObject{
        {QStringLiteral("quota_bytes"), static_cast<double>(10 * kGiB)},
        {QStringLiteral("daily_extra_quota_bytes"),
         static_cast<double>(3 * kGiB)},
        {QStringLiteral("quota_effective_today"),
         static_cast<double>(13 * kGiB)},
        {QStringLiteral("cleanup_bytes"), static_cast<double>(kGiB)},
        {QStringLiteral("used_bytes"), static_cast<double>(4 * kGiB)},
        {QStringLiteral("reserved_bytes"), static_cast<double>(256 * 1024)},
        {QStringLiteral("effective_used_bytes"),
         static_cast<double>(4 * kGiB + 256 * 1024)},
        {QStringLiteral("protected_bytes"), static_cast<double>(kGiB)},
        {QStringLiteral("saved_bytes"), static_cast<double>(512 * 1024)},
        {QStringLiteral("disk_total_bytes"),
         static_cast<double>(100 * kGiB)},
        {QStringLiteral("disk_free_bytes"),
         static_cast<double>(70 * kGiB)},
        {QStringLiteral("disk_reserve_bytes"),
         static_cast<double>(kGiB)},
        {QStringLiteral("volume_used_ratio"), 0.30},
        {QStringLiteral("q_plus_e_volume_ratio"), 0.13},
        {QStringLiteral("uploads_blocked"), false},
        {QStringLiteral("block_reason"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("protected_over_quota"), false},
        {QStringLiteral("cleanup_running"), false},
        {QStringLiteral("last_cleanup_at"), isoNow()},
        {QStringLiteral("next_cleanup_at"), isoNow()},
        {QStringLiteral("checked_at"), isoNow()},
    };
}

QJsonObject auditEntryJson()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("audit-1")},
        // Текущий сервер: created_at + ip; OpenAPI: ts + ip_address.
        {QStringLiteral("created_at"), isoNow()},
        {QStringLiteral("actor_id"), QStringLiteral("user-1")},
        {QStringLiteral("actor_username"), QStringLiteral("admin")},
        {QStringLiteral("action"), QStringLiteral("admin.user_created")},
        {QStringLiteral("target_type"), QStringLiteral("user")},
        {QStringLiteral("target_id"), QStringLiteral("user-2")},
        {QStringLiteral("ip"), QStringLiteral("192.168.1.10")},
        {QStringLiteral("request_id"), QStringLiteral("req-1")},
        {QStringLiteral("details"),
         QJsonObject{{QStringLiteral("role"), QStringLiteral("employee")}}},
    };
}

class AdminMockServer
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
                    if (buffer->size() < headerEnd + 4 + contentLength) {
                        return;
                    }
                    const QByteArray body =
                        buffer->mid(headerEnd + 4, contentLength);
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

    QByteArray lastUsersQuery;
    QByteArray lastCreateBody;
    QByteArray lastCreateIdempotency;
    QByteArray lastPatchBody;
    QByteArray lastResetBody;
    QByteArray lastRevokeBody;
    QByteArray lastDisableBody;
    QByteArray lastStoragePutBody;
    QByteArray lastStorageIdempotency;
    QByteArray lastCleanupBody;
    QByteArray lastCleanupIdempotency;
    QByteArray lastAuditQuery;
    QByteArray lastRevokeSessionPath;

private:
    void respond(QTcpSocket *socket, int status, const QByteArray &body,
                 const QByteArray &contentType = "application/json")
    {
        QByteArray reason;
        switch (status) {
        case 200: reason = "OK"; break;
        case 201: reason = "Created"; break;
        case 202: reason = "Accepted"; break;
        case 204: reason = "No Content"; break;
        case 403: reason = "Forbidden"; break;
        case 404: reason = "Not Found"; break;
        case 409: reason = "Conflict"; break;
        case 422: reason = "Unprocessable Entity"; break;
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
                      const QString &message)
    {
        respondJson(socket, status,
                    QJsonObject{
                        {QStringLiteral("code"), code},
                        {QStringLiteral("message"), message},
                        {QStringLiteral("details"), QJsonObject()},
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
        const QJsonObject payload = QJsonDocument::fromJson(body).object();

        if (method == "POST" && path == "/api/v1/auth/login") {
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("access_token"),
                             QStringLiteral("test-access")},
                            {QStringLiteral("refresh_token"),
                             QStringLiteral("test-refresh")},
                            {QStringLiteral("access_expires_in"), 3600},
                            {QStringLiteral("user"),
                             QJsonObject{
                                 {QStringLiteral("id"),
                                  QStringLiteral("user-1")},
                                 {QStringLiteral("username"),
                                  QStringLiteral("admin")},
                                 {QStringLiteral("full_name"),
                                  QStringLiteral("Администратор")},
                                 {QStringLiteral("role"),
                                  QStringLiteral("admin")},
                             }},
                            {QStringLiteral("server"), QJsonObject{}},
                        });
            return;
        }

        if (method == "GET" && path == "/api/v1/admin/users") {
            lastUsersQuery = rawTarget;
            QJsonObject second = adminUserJson(
                QStringLiteral("disabled"), QStringLiteral("manager"),
                QStringLiteral("Пётр Сидоров"));
            second.insert(QStringLiteral("id"), QStringLiteral("user-5"));
            second.insert(QStringLiteral("username"), QStringLiteral("petr"));
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("users"),
                             QJsonArray{adminUserJson(), second}},
                            {QStringLiteral("total"), 5},
                            {QStringLiteral("limit"), 25},
                            {QStringLiteral("offset"), 2},
                        });
            return;
        }

        if (method == "POST" && path == "/api/v1/admin/users") {
            lastCreateBody = body;
            lastCreateIdempotency = headers.value("idempotency-key");
            QJsonObject created = adminUserJson();
            created.insert(QStringLiteral("id"), QStringLiteral("user-3"));
            created.insert(QStringLiteral("username"),
                           QStringLiteral("new.user"));
            created.insert(QStringLiteral("full_name"),
                           QStringLiteral("Новый Сотрудник"));
            respondJson(socket, 201,
                        QJsonObject{
                            {QStringLiteral("user"), created},
                            {QStringLiteral("temporary_password"),
                             QStringLiteral("Temp#Pass12345")},
                            {QStringLiteral("must_change_password"), true},
                        });
            return;
        }

        if (method == "PATCH" && path == "/api/v1/admin/users/user-2") {
            lastPatchBody = body;
            const QString status =
                payload.value(QStringLiteral("status")).toString();
            const QString name =
                payload.value(QStringLiteral("full_name")).toString();
            respondJson(socket, 200,
                        adminUserJson(
                            status.isEmpty() ? QStringLiteral("active")
                                             : status,
                            QStringLiteral("employee"),
                            name.isEmpty() ? QStringLiteral("Иван Петров")
                                           : name));
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-2/reset-password") {
            lastResetBody = body;
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("temporary_password"),
                             QStringLiteral("Reset#Pass12345")},
                            {QStringLiteral("must_change_password"), true},
                        });
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-404/reset-password") {
            respondError(socket, 404, QStringLiteral("NOT_FOUND"),
                         QStringLiteral("Пользователь не найден"));
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-2/revoke-sessions") {
            lastRevokeBody = body;
            respondJson(socket, 200,
                        QJsonObject{{QStringLiteral("revoked_count"), 2}});
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-5/revoke-sessions") {
            respond(socket, 204, QByteArray(), QByteArray());
            return;
        }

        if (method == "POST"
            && path == "/api/v1/admin/users/user-2/disable") {
            lastDisableBody = body;
            respondJson(socket, 200,
                        adminUserJson(QStringLiteral("disabled")));
            return;
        }

        if (method == "GET" && path == "/api/v1/admin/storage") {
            respondJson(socket, 200, storageSettingsJson());
            return;
        }

        if (method == "PUT" && path == "/api/v1/admin/storage") {
            lastStoragePutBody = body;
            lastStorageIdempotency = headers.value("idempotency-key");
            respondJson(
                socket, 200,
                storageSettingsJson(
                    static_cast<qint64>(
                        payload.value(QStringLiteral("quota_bytes"))
                            .toDouble()),
                    static_cast<qint64>(
                        payload.value(
                                   QStringLiteral("daily_extra_quota_bytes"))
                            .toDouble()),
                    static_cast<qint64>(
                        payload.value(QStringLiteral("cleanup_bytes"))
                            .toDouble())));
            return;
        }

        if (method == "GET" && path == "/api/v1/admin/storage/usage") {
            respondJson(socket, 200, storageUsageJson());
            return;
        }

        if (method == "POST" && path == "/api/v1/admin/storage/cleanup") {
            lastCleanupBody = body;
            lastCleanupIdempotency = headers.value("idempotency-key");
            respondJson(socket, 202,
                        QJsonObject{
                            {QStringLiteral("id"), QStringLiteral("run-1")},
                            {QStringLiteral("trigger"),
                             QStringLiteral("manual")},
                            {QStringLiteral("status"),
                             QStringLiteral("completed")},
                            {QStringLiteral("started_at"), isoNow()},
                            {QStringLiteral("finished_at"), isoNow()},
                            {QStringLiteral("usage_before_bytes"),
                             static_cast<double>(4 * kGiB)},
                            {QStringLiteral("usage_after_bytes"),
                             static_cast<double>(3 * kGiB)},
                            {QStringLiteral("freed_bytes"),
                             static_cast<double>(kGiB)},
                            {QStringLiteral("deleted_blobs"), 3},
                            {QStringLiteral("deleted_attachments"), 3},
                            {QStringLiteral("skipped_protected_bytes"),
                             static_cast<double>(kGiB)},
                            {QStringLiteral("error"),
                             QJsonValue(QJsonValue::Null)},
                        });
            return;
        }

        if (method == "GET" && path == "/api/v1/admin/audit") {
            lastAuditQuery = rawTarget;
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("items"),
                             QJsonArray{auditEntryJson()}},
                            {QStringLiteral("has_more"), false},
                            {QStringLiteral("next_cursor"), QString()},
                        });
            return;
        }

        if (method == "GET" && path == "/api/v1/admin/status") {
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("status"), QStringLiteral("ok")},
                    {QStringLiteral("version"), QStringLiteral("2.0.0-test")},
                    {QStringLiteral("protocol"), 2},
                    {QStringLiteral("server_epoch"),
                     QStringLiteral("epoch-1")},
                    {QStringLiteral("uptime_seconds"), 3661},
                    {QStringLiteral("time"), isoNow()},
                    {QStringLiteral("db"), QStringLiteral("ok")},
                    {QStringLiteral("storage"),
                     QStringLiteral("warning")},
                    {QStringLiteral("disk"),
                     QJsonObject{
                         {QStringLiteral("free_bytes"),
                          static_cast<double>(70 * kGiB)},
                         {QStringLiteral("total_bytes"),
                          static_cast<double>(100 * kGiB)},
                         {QStringLiteral("used_bytes"),
                          static_cast<double>(30 * kGiB)},
                     }},
                });
            return;
        }

        if (method == "GET"
            && path == "/api/v1/admin/users/user-2/sessions") {
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("user_id"), QStringLiteral("user-2")},
                    {QStringLiteral("items"),
                     QJsonArray{
                         QJsonObject{
                             {QStringLiteral("id"),
                              QStringLiteral("session-1")},
                             {QStringLiteral("user_id"),
                              QStringLiteral("user-2")},
                             {QStringLiteral("device_name"),
                              QStringLiteral("DESKTOP-1")},
                             {QStringLiteral("platform"),
                              QStringLiteral("windows")},
                             {QStringLiteral("ip_address"),
                              QStringLiteral("192.168.1.20")},
                             {QStringLiteral("created_at"), isoNow()},
                             {QStringLiteral("last_seen_at"), isoNow()},
                             {QStringLiteral("expires_at"), isoNow()},
                             {QStringLiteral("current"), false},
                         },
                         QJsonObject{
                             {QStringLiteral("id"),
                              QStringLiteral("session-2")},
                             {QStringLiteral("user_id"),
                              QStringLiteral("user-2")},
                             {QStringLiteral("device_name"),
                              QStringLiteral("PHONE-1")},
                             {QStringLiteral("platform"),
                              QStringLiteral("android")},
                             {QStringLiteral("created_at"), isoNow()},
                             {QStringLiteral("expires_at"), isoNow()},
                             {QStringLiteral("revoked_at"), isoNow()},
                             {QStringLiteral("revoked_reason"),
                              QStringLiteral("admin_revoked")},
                             {QStringLiteral("current"), false},
                         },
                     }},
                });
            return;
        }

        if (method == "DELETE"
            && path == "/api/v1/admin/users/user-2/sessions/session-1") {
            lastRevokeSessionPath = path;
            respond(socket, 204, QByteArray(), QByteArray());
            return;
        }

        if (method == "GET" && path == "/api/v1/health") {
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("status"), QStringLiteral("ok")},
                    {QStringLiteral("version"), QStringLiteral("2.0.0-test")},
                    {QStringLiteral("time"), isoNow()},
                    {QStringLiteral("uptime_seconds"), 3661},
                    {QStringLiteral("db"), QStringLiteral("ok")},
                    {QStringLiteral("storage"),
                     QStringLiteral("warning")},
                    {QStringLiteral("websocket_connections"), 3},
                    {QStringLiteral("disk_free_bytes"),
                     static_cast<double>(70 * kGiB)},
                    {QStringLiteral("server"),
                     QJsonObject{
                         {QStringLiteral("name"),
                          QStringLiteral("LAN Test")},
                         {QStringLiteral("protocol"), 2},
                         {QStringLiteral("server_epoch"),
                          QStringLiteral("epoch-1")},
                     }},
                });
            return;
        }

        if (method == "GET" && path == "/api/v1/server/info") {
            respondJson(
                socket, 200,
                QJsonObject{
                    {QStringLiteral("name"), QStringLiteral("LAN Test")},
                    {QStringLiteral("version"),
                     QStringLiteral("2.0.0-test")},
                    {QStringLiteral("protocol"), 2},
                    {QStringLiteral("server_epoch"),
                     QStringLiteral("epoch-1")},
                    {QStringLiteral("epoch"), QStringLiteral("epoch-1")},
                    {QStringLiteral("timezone"),
                     QStringLiteral("Europe/Moscow")},
                    {QStringLiteral("time"), isoNow()},
                    {QStringLiteral("quota"), QJsonObject{}},
                });
            return;
        }

        respondError(socket, 404, QStringLiteral("NOT_FOUND"),
                     QStringLiteral("Не найдено"));
    }

    QTcpServer m_server;
};

} // namespace

class AdminTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qRegisterMetaType<AdminUser>();
        qRegisterMetaType<QVector<AdminUser>>();
        qRegisterMetaType<StorageSettings>();
        qRegisterMetaType<StorageUsage>();
        qRegisterMetaType<CleanupRun>();
        qRegisterMetaType<AuditEntry>();
        qRegisterMetaType<QVector<AuditEntry>>();
        qRegisterMetaType<AdminSession>();
        qRegisterMetaType<QVector<AdminSession>>();
        qRegisterMetaType<AdminServerStatus>();

        QVERIFY(m_server.start());
        m_api = new ApiClient(this);
        QVERIFY(m_api->setServerUrl(
            QStringLiteral("http://127.0.0.1:%1").arg(m_server.port())));
        m_api->setTimeoutMs(5000);

        QSignalSpy loginSpy(m_api, &ApiClient::loginSucceeded);
        m_api->login(QStringLiteral("admin"), QStringLiteral("secret"));
        QTRY_COMPARE_WITH_TIMEOUT(loginSpy.count(), 1, 5000);
        QVERIFY(m_api->hasSession());
    }

    void cleanupTestCase()
    {
        delete m_api;
        m_api = nullptr;
    }

    void adminRulesValidationAndPasswordGeneration()
    {
        AdminUserDraft draft;
        draft.fullName = QStringLiteral("Иван Петров");
        draft.username = QStringLiteral("ivan");
        draft.role = QStringLiteral("employee");
        QVERIFY(AdminRules::validateDraft(draft, true, true, QString())
                    .isEmpty());

        draft.username = QStringLiteral("Ivan Petrov");
        QVERIFY(AdminRules::validateDraft(draft, true, true, QString())
                    .contains(QStringLiteral("Логин")));
        draft.username = QStringLiteral("ivan");

        QVERIFY(AdminRules::validateDraft(draft, true, false,
                                          QStringLiteral("short"))
                    .contains(QStringLiteral("10")));

        draft.workplace = QString(201, QLatin1Char('x'));
        QVERIFY(AdminRules::validateDraft(draft, true, true, QString())
                    .contains(QStringLiteral("Место работы")));
        draft.workplace = QStringLiteral("Москва");

        draft.department = QStringLiteral("Разработка");
        QVERIFY(AdminRules::validateDraft(draft, true, true, QString())
                    .isEmpty());

        draft.email = QStringLiteral("bad-email");
        QVERIFY(AdminRules::validateDraft(draft, true, true, QString())
                    .contains(QStringLiteral("почт")));
        draft.email = QStringLiteral("ivan@example.local");
        QVERIFY(AdminRules::validateDraft(draft, true, true, QString())
                    .isEmpty());

        const QString password = AdminRules::generateTemporaryPassword();
        QCOMPARE(password.size(), 16);
        QVERIFY(password.contains(QRegularExpression(
            QStringLiteral("[A-Z]"))));
        QVERIFY(password.contains(QRegularExpression(
            QStringLiteral("[a-z]"))));
        QVERIFY(password.contains(QRegularExpression(
            QStringLiteral("[0-9]"))));
        QVERIFY(password.contains(QRegularExpression(
            QStringLiteral("[^A-Za-z0-9]"))));
        QVERIFY(password != AdminRules::generateTemporaryPassword());

        QCOMPARE(AdminRules::roleLabel(QStringLiteral("admin")),
                 QStringLiteral("Администратор"));
        QCOMPARE(AdminRules::statusLabel(QStringLiteral("disabled")),
                 QStringLiteral("Отключён"));
        QCOMPARE(AdminRules::auditActionLabel(
                     QStringLiteral("admin.storage_updated")),
                 QStringLiteral("Изменены настройки хранилища"));

        const qint64 volume = 100 * kGiB;
        QVERIFY(AdminRules::validateStorage(10 * kGiB, 3 * kGiB, kGiB,
                                            volume)
                    .isEmpty());
        QVERIFY(!AdminRules::quotaVolumeWarning(10 * kGiB, 3 * kGiB, volume));
        QVERIFY(AdminRules::quotaVolumeWarning(75 * kGiB, 10 * kGiB, volume));
        QVERIFY(AdminRules::validateStorage(75 * kGiB, 10 * kGiB, kGiB,
                                            volume)
                    .contains(QStringLiteral("80%")));
        QVERIFY(!AdminRules::validateStorage(kGiB, 0, 2 * kGiB, volume)
                     .isEmpty());
        QCOMPARE(AdminRules::gibToBytes(1.0), kGiB);
        QCOMPARE(AdminRules::bytesToGib(kGiB), 1.0);

        const QJsonObject details{
            {QStringLiteral("role"), QStringLiteral("employee")}};
        QVERIFY(AdminRules::auditDetailsSummary(details)
                    .contains(QStringLiteral("employee")));
    }

    void adminUsersApiLifecycle()
    {
        QSignalSpy usersSpy(m_api, &ApiClient::adminUsersReceived);
        m_api->adminListUsers(QStringLiteral("Иван"),
                              QStringLiteral("active"),
                              QStringLiteral("employee"), 25,
                              QStringLiteral("cursor-1"), 2);
        QTRY_COMPARE_WITH_TIMEOUT(usersSpy.count(), 1, 5000);
        const QVector<AdminUser> users =
            usersSpy.at(0).at(0).value<QVector<AdminUser>>();
        QCOMPARE(users.size(), 2);
        QCOMPARE(users.first().id, QStringLiteral("user-2"));
        QCOMPARE(users.first().workplaceName, QStringLiteral("Офис"));
        QCOMPARE(users.first().departmentName,
                 QStringLiteral("Разработка"));
        QCOMPARE(users.first().email, QStringLiteral("ivan@example.local"));
        QVERIFY(usersSpy.at(0).at(1).toBool());
        QVERIFY(usersSpy.at(0).at(2).toString().isEmpty());
        QCOMPARE(usersSpy.at(0).at(3).toInt(), 4);
        QVERIFY(m_server.lastUsersQuery.contains("status=active"));
        QVERIFY(m_server.lastUsersQuery.contains("role=employee"));
        QVERIFY(m_server.lastUsersQuery.contains("limit=25"));
        QVERIFY(m_server.lastUsersQuery.contains("cursor=cursor-1"));
        QVERIFY(m_server.lastUsersQuery.contains("offset=2"));

        QJsonObject stringWorkplace = adminUserJson();
        stringWorkplace.insert(QStringLiteral("workplace"),
                               QStringLiteral("Москва"));
        stringWorkplace.insert(QStringLiteral("department"),
                               QStringLiteral("Разработка"));
        const AdminUser parsedString = AdminUser::fromJson(stringWorkplace);
        QCOMPARE(parsedString.workplaceName, QStringLiteral("Москва"));
        QCOMPARE(parsedString.departmentName,
                 QStringLiteral("Разработка"));

        AdminUserDraft clearDraft;
        clearDraft.fullName = parsedString.fullName;
        clearDraft.role = parsedString.role;
        clearDraft.workplace.clear();
        clearDraft.department.clear();
        clearDraft.position.clear();
        clearDraft.managerId.clear();
        clearDraft.email.clear();
        clearDraft.phone.clear();
        const QJsonObject clearPatch = clearDraft.toPatch(parsedString);
        QCOMPARE(clearPatch.value(QStringLiteral("workplace")).toString(),
                 QString());
        QVERIFY(clearPatch.value(QStringLiteral("workplace_id")).isNull());
        QCOMPARE(clearPatch.value(QStringLiteral("manager_id")).toString(),
                 QString());
        QCOMPARE(clearPatch.value(QStringLiteral("email")).toString(),
                 QString());

        AdminUserDraft draft;
        draft.username = QStringLiteral("new.user");
        draft.fullName = QStringLiteral("Новый Сотрудник");
        draft.position = QStringLiteral("Инженер");
        draft.workplace = QStringLiteral("Москва");
        draft.department = QStringLiteral("Разработка");
        draft.role = QStringLiteral("employee");
        draft.email = QStringLiteral("new@example.local");
        draft.phone = QStringLiteral("+7 900 111-22-33");

        QSignalSpy created(m_api, &ApiClient::adminUserCreated);
        m_api->adminCreateUser(draft, true, QString(),
                               QStringLiteral("req-admin-1"));
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        QCOMPARE(created.at(0).at(0).value<AdminUser>().username,
                 QStringLiteral("new.user"));
        QCOMPARE(created.at(0).at(1).toString(),
                 QStringLiteral("Temp#Pass12345"));
        QVERIFY(created.at(0).at(2).toBool());
        QCOMPARE(created.at(0).at(3).toString(),
                 QStringLiteral("req-admin-1"));
        QCOMPARE(m_server.lastCreateIdempotency,
                 QByteArrayLiteral("req-admin-1"));
        const QJsonObject createBody =
            QJsonDocument::fromJson(m_server.lastCreateBody).object();
        QCOMPARE(createBody.value(QStringLiteral("server_generated")).toBool(),
                 true);
        QVERIFY(!createBody.contains(QStringLiteral("temporary_password")));
        QCOMPARE(createBody.value(QStringLiteral("username")).toString(),
                 QStringLiteral("new.user"));
        QCOMPARE(createBody.value(QStringLiteral("workplace")).toString(),
                 QStringLiteral("Москва"));
        QCOMPARE(createBody.value(QStringLiteral("department")).toString(),
                 QStringLiteral("Разработка"));
        QVERIFY(!createBody.contains(QStringLiteral("workplace_id")));

        QSignalSpy validationFailed(m_api, &ApiClient::requestFailedDetailed);
        m_api->adminCreateUser(draft, false, QStringLiteral("short"),
                               QStringLiteral("req-short"));
        QTRY_COMPARE_WITH_TIMEOUT(validationFailed.count(), 1, 5000);
        QCOMPARE(validationFailed.at(0).at(2).toString(),
                 QStringLiteral("VALIDATION"));

        QSignalSpy updated(m_api, &ApiClient::adminUserUpdated);
        m_api->adminUpdateUser(
            QStringLiteral("user-2"),
            QJsonObject{{QStringLiteral("full_name"),
                         QStringLiteral("Иван Петров-2")}});
        QTRY_COMPARE_WITH_TIMEOUT(updated.count(), 1, 5000);
        QCOMPARE(updated.at(0).at(0).value<AdminUser>().fullName,
                 QStringLiteral("Иван Петров-2"));
        const QJsonObject patchBody =
            QJsonDocument::fromJson(m_server.lastPatchBody).object();
        QVERIFY(!patchBody.contains(QStringLiteral("password")));
        QVERIFY(!patchBody.contains(QStringLiteral("status")));

        QSignalSpy reset(m_api, &ApiClient::adminPasswordReset);
        m_api->adminResetPassword(QStringLiteral("user-2"), true);
        QTRY_COMPARE_WITH_TIMEOUT(reset.count(), 1, 5000);
        QCOMPARE(reset.at(0).at(0).toString(), QStringLiteral("user-2"));
        QCOMPARE(reset.at(0).at(1).toString(),
                 QStringLiteral("Reset#Pass12345"));
        QVERIFY(reset.at(0).at(2).toBool());
        QCOMPARE(QJsonDocument::fromJson(m_server.lastResetBody)
                     .object()
                     .value(QStringLiteral("generate"))
                     .toBool(),
                 true);

        QSignalSpy revoked(m_api, &ApiClient::adminSessionsRevoked);
        m_api->adminRevokeSessions(QStringLiteral("user-2"),
                                   QStringLiteral("потеря устройства"));
        QTRY_COMPARE_WITH_TIMEOUT(revoked.count(), 1, 5000);
        QCOMPARE(revoked.at(0).at(1).toInt(), 2);
        QCOMPARE(QJsonDocument::fromJson(m_server.lastRevokeBody)
                     .object()
                     .value(QStringLiteral("reason"))
                     .toString(),
                 QStringLiteral("потеря устройства"));

        QSignalSpy disabled(m_api, &ApiClient::adminUserDisabled);
        m_api->adminDisableUser(QStringLiteral("user-2"),
                                QStringLiteral("увольнение"));
        QTRY_COMPARE_WITH_TIMEOUT(disabled.count(), 1, 5000);
        QCOMPARE(disabled.at(0).at(0).value<AdminUser>().status,
                 QStringLiteral("disabled"));
        QCOMPARE(QJsonDocument::fromJson(m_server.lastDisableBody)
                     .object()
                     .value(QStringLiteral("reason"))
                     .toString(),
                 QStringLiteral("увольнение"));

        QSignalSpy enabled(m_api, &ApiClient::adminUserEnabled);
        m_api->adminEnableUser(QStringLiteral("user-2"));
        QTRY_COMPARE_WITH_TIMEOUT(enabled.count(), 1, 5000);
        QCOMPARE(enabled.at(0).at(0).value<AdminUser>().status,
                 QStringLiteral("active"));
        QCOMPARE(QJsonDocument::fromJson(m_server.lastPatchBody)
                     .object()
                     .value(QStringLiteral("status"))
                     .toString(),
                 QStringLiteral("active"));

        QSignalSpy revokedNoContent(m_api, &ApiClient::adminSessionsRevoked);
        m_api->adminRevokeSessions(QStringLiteral("user-5"));
        QTRY_COMPARE_WITH_TIMEOUT(revokedNoContent.count(), 1, 5000);
        QCOMPARE(revokedNoContent.at(0).at(1).toInt(), -1);

        QSignalSpy notFound(m_api, &ApiClient::requestFailedDetailed);
        m_api->adminResetPassword(QStringLiteral("user-404"), true);
        QTRY_COMPARE_WITH_TIMEOUT(notFound.count(), 1, 5000);
        QCOMPARE(notFound.at(0).at(2).toString(),
                 QStringLiteral("NOT_FOUND"));
        QCOMPARE(notFound.at(0).at(3).toInt(), 404);
    }

    void adminSessionsApi()
    {
        QSignalSpy sessionsSpy(m_api, &ApiClient::adminSessionsReceived);
        m_api->adminListUserSessions(QStringLiteral("user-2"));
        QTRY_COMPARE_WITH_TIMEOUT(sessionsSpy.count(), 1, 5000);
        QCOMPARE(sessionsSpy.at(0).at(0).toString(),
                 QStringLiteral("user-2"));
        const QVector<AdminSession> sessions =
            sessionsSpy.at(0).at(1).value<QVector<AdminSession>>();
        QCOMPARE(sessions.size(), 2);
        QCOMPARE(sessions.first().deviceName, QStringLiteral("DESKTOP-1"));
        QCOMPARE(sessions.first().platform, QStringLiteral("windows"));
        QVERIFY(!sessions.first().isRevoked());
        QVERIFY(sessions.at(1).isRevoked());
        QCOMPARE(sessions.at(1).statusLabel(),
                 QStringLiteral("Отозвана"));

        QSignalSpy revoked(m_api, &ApiClient::adminSessionRevoked);
        m_api->adminRevokeUserSession(QStringLiteral("user-2"),
                                      QStringLiteral("session-1"));
        QTRY_COMPARE_WITH_TIMEOUT(revoked.count(), 1, 5000);
        QCOMPARE(revoked.at(0).at(0).toString(), QStringLiteral("user-2"));
        QCOMPARE(revoked.at(0).at(1).toString(),
                 QStringLiteral("session-1"));
        QCOMPARE(m_server.lastRevokeSessionPath,
                 QByteArrayLiteral(
                     "/api/v1/admin/users/user-2/sessions/session-1"));
    }

    void adminStorageAuditAndStatusApi()
    {
        QSignalSpy settingsSpy(m_api,
                               &ApiClient::adminStorageSettingsReceived);
        m_api->adminGetStorageSettings();
        QTRY_COMPARE_WITH_TIMEOUT(settingsSpy.count(), 1, 5000);
        StorageSettings settings =
            settingsSpy.at(0).at(0).value<StorageSettings>();
        QCOMPARE(settings.quotaBytes, 10 * kGiB);
        QCOMPARE(settings.dailyExtraQuotaBytes, 3 * kGiB);
        QCOMPARE(settings.volumeBytes, 100 * kGiB);
        QCOMPARE(settings.timezone, QStringLiteral("Europe/Moscow"));

        settings.quotaBytes = 8 * kGiB;
        settings.dailyExtraQuotaBytes = 2 * kGiB;
        settings.cleanupBytes = kGiB;
        QSignalSpy updatedSpy(m_api,
                              &ApiClient::adminStorageSettingsUpdated);
        m_api->adminUpdateStorageSettings(settings,
                                          QStringLiteral("req-storage-1"));
        QTRY_COMPARE_WITH_TIMEOUT(updatedSpy.count(), 1, 5000);
        QCOMPARE(updatedSpy.at(0).at(0).value<StorageSettings>().quotaBytes,
                 8 * kGiB);
        QCOMPARE(m_server.lastStorageIdempotency,
                 QByteArrayLiteral("req-storage-1"));
        const QJsonObject putBody =
            QJsonDocument::fromJson(m_server.lastStoragePutBody).object();
        QCOMPARE(static_cast<qint64>(
                     putBody.value(QStringLiteral("quota_bytes")).toDouble()),
                 8 * kGiB);
        QCOMPARE(putBody.value(QStringLiteral("disk_pressure_cleanup"))
                     .toBool(),
                 true);
        QVERIFY(!putBody.contains(QStringLiteral("password")));

        QSignalSpy usageSpy(m_api, &ApiClient::adminStorageUsageReceived);
        m_api->adminGetStorageUsage();
        QTRY_COMPARE_WITH_TIMEOUT(usageSpy.count(), 1, 5000);
        const StorageUsage usage =
            usageSpy.at(0).at(0).value<StorageUsage>();
        QCOMPARE(usage.usedBytes, 4 * kGiB);
        QCOMPARE(usage.protectedBytes, kGiB);
        QCOMPARE(usage.diskFreeBytes, 70 * kGiB);
        QVERIFY(!usage.uploadsBlocked);

        QSignalSpy cleanupSpy(m_api, &ApiClient::adminCleanupStarted);
        m_api->adminCleanup(QStringLiteral("ручная проверка"), false,
                            QStringLiteral("req-cleanup-1"));
        QTRY_COMPARE_WITH_TIMEOUT(cleanupSpy.count(), 1, 5000);
        const CleanupRun run =
            cleanupSpy.at(0).at(0).value<CleanupRun>();
        QCOMPARE(run.id, QStringLiteral("run-1"));
        QCOMPARE(run.freedBytes, kGiB);
        QCOMPARE(run.deletedBlobs, 3);
        QCOMPARE(m_server.lastCleanupIdempotency,
                 QByteArrayLiteral("req-cleanup-1"));
        const QJsonObject cleanupBody =
            QJsonDocument::fromJson(m_server.lastCleanupBody).object();
        QCOMPARE(cleanupBody.value(QStringLiteral("dry_run")).toBool(),
                 false);
        QCOMPARE(cleanupBody.value(QStringLiteral("reason")).toString(),
                 QStringLiteral("ручная проверка"));

        QSignalSpy auditSpy(m_api, &ApiClient::adminAuditReceived);
        m_api->adminListAudit(QStringLiteral("admin.user_created"),
                              QStringLiteral("user-1"),
                              QStringLiteral("user-2"), QString(),
                              QString(), 100, QString());
        QTRY_COMPARE_WITH_TIMEOUT(auditSpy.count(), 1, 5000);
        const QVector<AuditEntry> audit =
            auditSpy.at(0).at(0).value<QVector<AuditEntry>>();
        QCOMPARE(audit.size(), 1);
        QCOMPARE(audit.first().action,
                 QStringLiteral("admin.user_created"));
        QCOMPARE(audit.first().actorUsername, QStringLiteral("admin"));
        QVERIFY(audit.first().tsMs > 0);
        QCOMPARE(audit.first().ipAddress, QStringLiteral("192.168.1.10"));
        QVERIFY(!auditSpy.at(0).at(1).toBool());
        QVERIFY(m_server.lastAuditQuery.contains("action=admin.user_created"));
        QVERIFY(m_server.lastAuditQuery.contains("actor_id=user-1"));
        QVERIFY(m_server.lastAuditQuery.contains("target_user_id=user-2"));
        QVERIFY(m_server.lastAuditQuery.contains("limit=100"));

        QSignalSpy statusSpy(m_api, &ApiClient::adminStatusReceived);
        m_api->adminFetchStatus();
        QTRY_VERIFY_WITH_TIMEOUT(statusSpy.count() >= 2, 5000);
        const AdminServerStatus status =
            statusSpy.last().at(0).value<AdminServerStatus>();
        QCOMPARE(status.name, QStringLiteral("LAN Test"));
        QCOMPARE(status.version, QStringLiteral("2.0.0-test"));
        QCOMPARE(status.protocol, 2);
        QCOMPARE(status.serverEpoch, QStringLiteral("epoch-1"));
        QCOMPARE(status.uptimeSeconds, 3661);
        QCOMPARE(status.db, QStringLiteral("ok"));
        QCOMPARE(status.storage, QStringLiteral("warning"));
        QCOMPARE(status.diskFreeBytes, 70 * kGiB);
        QCOMPARE(status.timezone, QStringLiteral("Europe/Moscow"));
    }

    void adminPageRoleGateAndOffscreenSmoke()
    {
        AdminPage page(m_api);
        QVERIFY(!page.isAdmin());

        QJsonObject admin{
            {QStringLiteral("id"), QStringLiteral("user-1")},
            {QStringLiteral("username"), QStringLiteral("admin")},
            {QStringLiteral("full_name"), QStringLiteral("Администратор")},
            {QStringLiteral("role"), QStringLiteral("admin")},
        };
        page.start(admin);
        QVERIFY(page.isAdmin());
        QCOMPARE(page.currentRole(), QStringLiteral("admin"));

        QSignalSpy usersSpy(m_api, &ApiClient::adminUsersReceived);
        page.openTab(AdminPage::UsersTab);
        QTRY_COMPARE_WITH_TIMEOUT(usersSpy.count(), 1, 5000);
        auto *usersTable = page.findChild<QTableWidget *>(
            QStringLiteral("adminUsersTable"));
        QVERIFY(usersTable);
        QTRY_COMPARE_WITH_TIMEOUT(usersTable->rowCount(), 2, 5000);
        QCOMPARE(usersTable->item(0, 1)->text(), QStringLiteral("ivan"));

        page.openTab(AdminPage::StorageTab);
        auto *quotaSpin = page.findChild<QDoubleSpinBox *>(
            QStringLiteral("adminStorageQuota"));
        QVERIFY(quotaSpin);
        QTRY_COMPARE_WITH_TIMEOUT(qRound(quotaSpin->value()), 10, 5000);
        auto *warning = page.findChild<QLabel *>(
            QStringLiteral("adminStorageWarning"));
        QVERIFY(warning);
        QVERIFY(warning->text().contains(QStringLiteral("13%")));

        QSignalSpy auditSpy(m_api, &ApiClient::adminAuditReceived);
        page.openTab(AdminPage::AuditTab);
        QTRY_COMPARE_WITH_TIMEOUT(auditSpy.count(), 1, 5000);
        auto *auditTable = page.findChild<QTableWidget *>(
            QStringLiteral("adminAuditTable"));
        QVERIFY(auditTable);
        QTRY_COMPARE_WITH_TIMEOUT(auditTable->rowCount(), 1, 5000);

        auto *statusState = page.findChild<QLabel *>(
            QStringLiteral("adminStatusState"));
        auto *statusVersion = page.findChild<QLabel *>(
            QStringLiteral("adminStatusVersion"));
        QVERIFY(statusState);
        QVERIFY(statusVersion);
        QTRY_COMPARE_WITH_TIMEOUT(statusState->text(),
                                  QStringLiteral("Сервер работает"), 5000);
        QCOMPARE(statusVersion->text(), QStringLiteral("2.0.0-test"));

        QJsonObject employee{
            {QStringLiteral("id"), QStringLiteral("user-2")},
            {QStringLiteral("role"), QStringLiteral("employee")},
        };
        page.start(employee);
        QVERIFY(!page.isAdmin());
        QCOMPARE(usersTable->rowCount(), 0);
        QCOMPARE(auditTable->rowCount(), 0);
    }

private:
    AdminMockServer m_server;
    ApiClient *m_api = nullptr;
};

QTEST_MAIN(AdminTest)

#include "tst_admin.moc"

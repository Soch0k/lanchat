#include "apiclient.h"
#include "rdpsettings.h"
#include "rdpsettingsdialog.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSharedPointer>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

namespace {

class RdpMockServer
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

    QByteArray lastPatchBody;
    QByteArray lastPatchPath;
    QByteArray lastPatchAuthorization;
    int patchCount = 0;
    bool rejectWithFieldError = false;
    QString rejectCode;
    QString rejectMessage;

private:
    static QJsonObject baseUser()
    {
        return QJsonObject{
            {QStringLiteral("id"), QStringLiteral("user-1")},
            {QStringLiteral("username"), QStringLiteral("tester")},
            {QStringLiteral("full_name"),
             QStringLiteral("Тестовый пользователь")},
            {QStringLiteral("role"), QStringLiteral("employee")},
            {QStringLiteral("status"), QStringLiteral("active")},
            {QStringLiteral("rdp_host"), QString()},
            {QStringLiteral("rdp_port"), 3389},
            {QStringLiteral("rdp_enabled"), false},
            {QStringLiteral("hostname"), QStringLiteral("OLD-PC")},
        };
    }

    void respond(QTcpSocket *socket, int status, const QByteArray &body)
    {
        QByteArray reason;
        switch (status) {
        case 200: reason = "OK"; break;
        case 422: reason = "Unprocessable Entity"; break;
        default: reason = "Error"; break;
        }
        QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " "
            + reason + "\r\n";
        response += "Content-Length: " + QByteArray::number(body.size())
            + "\r\n";
        response += "Connection: close\r\n";
        response += "Content-Type: application/json\r\n\r\n";
        response += body;
        socket->write(response);
        socket->disconnectFromHost();
    }

    void respondJson(QTcpSocket *socket, int status, const QJsonObject &object)
    {
        respond(socket, status,
                QJsonDocument(object).toJson(QJsonDocument::Compact));
    }

    void handleRequest(QTcpSocket *socket, const QByteArray &method,
                       const QByteArray &rawTarget,
                       const QHash<QByteArray, QByteArray> &headers,
                       const QByteArray &body)
    {
        const int queryIndex = rawTarget.indexOf('?');
        const QByteArray path =
            queryIndex >= 0 ? rawTarget.left(queryIndex) : rawTarget;
        const QJsonObject payload = QJsonDocument::fromJson(body).object();

        if (method == "POST" && path == "/api/v1/auth/login") {
            respondJson(socket, 200,
                        QJsonObject{
                            {QStringLiteral("access_token"),
                             QStringLiteral("test-access")},
                            {QStringLiteral("refresh_token"),
                             QStringLiteral("test-refresh")},
                            {QStringLiteral("access_expires_in"), 3600},
                            {QStringLiteral("user"), baseUser()},
                            {QStringLiteral("server"), QJsonObject{}},
                        });
            return;
        }

        if (method == "GET" && path == "/api/v1/me") {
            respondJson(socket, 200,
                        QJsonObject{{QStringLiteral("user"), baseUser()}});
            return;
        }

        if (method == "PATCH" && path == "/api/v1/me") {
            ++patchCount;
            lastPatchBody = body;
            lastPatchPath = path;
            lastPatchAuthorization =
                headers.value("authorization");

            if (!rejectCode.isEmpty()) {
                respondJson(
                    socket, 409,
                    QJsonObject{
                        {QStringLiteral("code"), rejectCode},
                        {QStringLiteral("message"), rejectMessage},
                        {QStringLiteral("details"), QJsonObject{}},
                        {QStringLiteral("request_id"), QStringLiteral("test")},
                    });
                return;
            }

            if (rejectWithFieldError) {
                respondJson(
                    socket, 422,
                    QJsonObject{
                        {QStringLiteral("code"), QStringLiteral("VALIDATION")},
                        {QStringLiteral("message"),
                         QStringLiteral("Ошибка валидации")},
                        {QStringLiteral("details"),
                         QJsonObject{
                             {QStringLiteral("fields"),
                              QJsonObject{
                                  {QStringLiteral("rdp_host"),
                                   QStringLiteral("для включения RDP укажите "
                                                  "rdp_host")},
                              }},
                         }},
                        {QStringLiteral("request_id"), QStringLiteral("test")},
                    });
                return;
            }

            QJsonObject user = baseUser();
            user.insert(QStringLiteral("rdp_host"),
                        payload.value(QStringLiteral("rdp_host")));
            user.insert(QStringLiteral("rdp_port"),
                        payload.value(QStringLiteral("rdp_port")));
            user.insert(QStringLiteral("rdp_enabled"),
                        payload.value(QStringLiteral("rdp_enabled")));
            user.insert(QStringLiteral("hostname"),
                        payload.value(QStringLiteral("hostname")));
            respondJson(socket, 200,
                        QJsonObject{{QStringLiteral("user"), user}});
            return;
        }

        respondJson(socket, 404,
                    QJsonObject{
                        {QStringLiteral("code"), QStringLiteral("NOT_FOUND")},
                        {QStringLiteral("message"),
                         QStringLiteral("Не найдено")},
                        {QStringLiteral("details"), QJsonObject{}},
                        {QStringLiteral("request_id"), QStringLiteral("test")},
                    });
    }

    QTcpServer m_server;
};

QJsonObject dialogUser()
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("user-1")},
        {QStringLiteral("username"), QStringLiteral("tester")},
        {QStringLiteral("full_name"), QStringLiteral("Тестовый пользователь")},
        {QStringLiteral("rdp_host"), QString()},
        {QStringLiteral("rdp_port"), 3389},
        {QStringLiteral("rdp_enabled"), false},
        {QStringLiteral("hostname"), QStringLiteral("OLD-PC")},
    };
}

} // namespace

class RdpTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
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

    void profileParsingAndValidation()
    {
        const QJsonObject user{
            {QStringLiteral("rdp_host"), QStringLiteral(" 10.0.0.5 ")},
            {QStringLiteral("rdp_port"), 3391},
            {QStringLiteral("rdp_enabled"), true},
            {QStringLiteral("hostname"), QStringLiteral(" PC-42 ")},
        };
        const RdpSettings::Profile parsed =
            RdpSettings::profileFromUser(user);
        QCOMPARE(parsed.host, QStringLiteral("10.0.0.5"));
        QCOMPARE(parsed.port, 3391);
        QVERIFY(parsed.enabled);
        QCOMPARE(parsed.hostname, QStringLiteral("PC-42"));

        const RdpSettings::Profile defaults =
            RdpSettings::profileFromUser(QJsonObject{});
        QCOMPARE(defaults.port, 3389);
        QVERIFY(!defaults.enabled);
        QVERIFY(defaults.host.isEmpty());

        QString error;
        QVERIFY(RdpSettings::validateHost(QStringLiteral("192.168.1.50"),
                                          &error));
        QVERIFY(error.isEmpty());
        QVERIFY(RdpSettings::validateHost(QStringLiteral("desktop-01.local")));
        QVERIFY(RdpSettings::validateHost(QStringLiteral("2001:db8::1")));
        QVERIFY(RdpSettings::validateHost(QStringLiteral("[2001:db8::1]")));

        QVERIFY(!RdpSettings::validateHost(QString(), &error));
        QVERIFY(error.contains(QStringLiteral("хост"), Qt::CaseInsensitive));
        QVERIFY(!RdpSettings::validateHost(
            QStringLiteral("http://192.168.1.5")));
        QVERIFY(!RdpSettings::validateHost(
            QStringLiteral("192.168.1.5:3389")));
        QVERIFY(!RdpSettings::validateHost(QStringLiteral("user@host")));
        QVERIFY(!RdpSettings::validateHost(QStringLiteral("bad host")));

        RdpSettings::Profile profile;
        profile.host.clear();
        profile.enabled = true;
        QVERIFY(!RdpSettings::validateProfile(profile, &error));
        QVERIFY(error.contains(QStringLiteral("RDP"), Qt::CaseInsensitive));

        profile.enabled = false;
        QVERIFY(RdpSettings::validateProfile(profile, &error));

        profile.host = QStringLiteral("desktop-01");
        profile.port = 0;
        QVERIFY(!RdpSettings::validateProfile(profile, &error));
        profile.port = 65536;
        QVERIFY(!RdpSettings::validateProfile(profile, &error));
        profile.port = 3389;
        profile.hostname = QStringLiteral("bad name");
        QVERIFY(!RdpSettings::validateProfile(profile, &error));
        profile.hostname = QStringLiteral("DESKTOP-01");
        QVERIFY(RdpSettings::validateProfile(profile, &error));

        profile.enabled = true;
        QVERIFY(RdpSettings::statusText(profile).contains(
            QStringLiteral("разрешён")));
        profile.enabled = false;
        QVERIFY(RdpSettings::statusText(profile).contains(
            QStringLiteral("запрещён")));

        QVERIFY(!RdpSettings::defaultHost().isEmpty());
        QVERIFY(!RdpSettings::detectedHost().isEmpty());
    }

    void apiSendsPatchMe()
    {
        m_server.rejectWithFieldError = false;
        m_server.rejectCode.clear();
        m_server.rejectMessage.clear();
        const int before = m_server.patchCount;
        m_server.lastPatchBody.clear();
        m_server.lastPatchPath.clear();
        m_server.lastPatchAuthorization.clear();

        QSignalSpy updated(m_api, &ApiClient::rdpProfileUpdated);
        QVERIFY(updated.isValid());
        m_api->updateRdpProfile(QStringLiteral("192.168.1.50"), 3390, true,
                                QStringLiteral("DESKTOP-01"));
        QTRY_COMPARE_WITH_TIMEOUT(updated.count(), 1, 5000);
        QCOMPARE(m_server.patchCount, before + 1);
        QCOMPARE(m_server.lastPatchPath, QByteArray("/api/v1/me"));
        QVERIFY(m_server.lastPatchAuthorization.startsWith("Bearer "));

        const QJsonObject body =
            QJsonDocument::fromJson(m_server.lastPatchBody).object();
        QCOMPARE(body.value(QStringLiteral("rdp_host")).toString(),
                 QStringLiteral("192.168.1.50"));
        QCOMPARE(body.value(QStringLiteral("rdp_port")).toInt(), 3390);
        QVERIFY(body.value(QStringLiteral("rdp_enabled")).toBool());
        QCOMPARE(body.value(QStringLiteral("hostname")).toString(),
                 QStringLiteral("DESKTOP-01"));
        QVERIFY(!m_server.lastPatchBody.contains("password"));
        QVERIFY(!m_server.lastPatchBody.contains("refresh_token"));

        const QJsonObject user = updated.at(0).at(0).value<QJsonObject>();
        QCOMPARE(user.value(QStringLiteral("rdp_host")).toString(),
                 QStringLiteral("192.168.1.50"));
        QCOMPARE(user.value(QStringLiteral("rdp_port")).toInt(), 3390);
        QVERIFY(user.value(QStringLiteral("rdp_enabled")).toBool());
        QCOMPARE(user.value(QStringLiteral("hostname")).toString(),
                 QStringLiteral("DESKTOP-01"));
    }

    void apiValidationAndServerErrors()
    {
        QSignalSpy failed(m_api, &ApiClient::requestFailedDetailed);
        QVERIFY(failed.isValid());
        const int before = m_server.patchCount;

        m_api->updateRdpProfile(QString(), 3389, true,
                                QStringLiteral("DESKTOP-01"));
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).toString(),
                 QStringLiteral("updateRdpProfile"));
        QCOMPARE(failed.at(0).at(2).toString(), QStringLiteral("VALIDATION"));
        QCOMPARE(failed.at(0).at(3).toInt(), 0);
        QVERIFY(failed.at(0).at(1).toString().contains(
            QStringLiteral("хост"), Qt::CaseInsensitive));
        QCOMPARE(m_server.patchCount, before);

        m_api->updateRdpProfile(QStringLiteral("http://desktop"), 3389, false,
                                QString());
        QCOMPARE(failed.count(), 2);
        QCOMPARE(failed.at(1).at(2).toString(), QStringLiteral("VALIDATION"));
        QCOMPARE(m_server.patchCount, before);

        m_api->updateRdpProfile(QStringLiteral("desktop-01"), 70000, false,
                                QString());
        QCOMPARE(failed.count(), 3);
        QVERIFY(failed.at(2).at(1).toString().contains(
            QStringLiteral("65535")));
        QCOMPARE(m_server.patchCount, before);

        m_server.rejectWithFieldError = true;
        failed.clear();
        m_api->updateRdpProfile(QStringLiteral("desktop-01"), 3389, true,
                                QStringLiteral("DESKTOP-01"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(2).toString(), QStringLiteral("VALIDATION"));
        QCOMPARE(failed.at(0).at(3).toInt(), 422);
        QVERIFY(failed.at(0).at(1).toString().contains(
            QStringLiteral("для включения RDP")));
        m_server.rejectWithFieldError = false;

        m_server.rejectCode = QStringLiteral("RDP_DISABLED");
        m_server.rejectMessage = QStringLiteral("RDP не разрешён пользователем");
        failed.clear();
        m_api->updateRdpProfile(QStringLiteral("desktop-01"), 3389, true,
                                QStringLiteral("DESKTOP-01"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(2).toString(),
                 QStringLiteral("RDP_DISABLED"));
        QVERIFY(failed.at(0).at(1).toString().contains(
            QStringLiteral("не разрешил"), Qt::CaseInsensitive));

        m_server.rejectCode = QStringLiteral("RDP_NOT_CONFIGURED");
        m_server.rejectMessage = QStringLiteral("Не задан rdp_host");
        failed.clear();
        m_api->updateRdpProfile(QStringLiteral("desktop-01"), 3389, true,
                                QStringLiteral("DESKTOP-01"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.at(0).at(2).toString(),
                 QStringLiteral("RDP_NOT_CONFIGURED"));
        QVERIFY(failed.at(0).at(1).toString().contains(
            QStringLiteral("не настроен"), Qt::CaseInsensitive));
        m_server.rejectCode.clear();
        m_server.rejectMessage.clear();
    }

    void dialogValidationDoesNotSendRequest()
    {
        RdpSettingsDialog dialog(m_api, dialogUser(), nullptr);
        auto *host = dialog.findChild<QLineEdit *>(
            QStringLiteral("rdpHostEdit"));
        auto *port = dialog.findChild<QSpinBox *>(
            QStringLiteral("rdpPortSpin"));
        auto *hostname = dialog.findChild<QLineEdit *>(
            QStringLiteral("rdpHostnameEdit"));
        auto *enabled = dialog.findChild<QCheckBox *>(
            QStringLiteral("rdpEnabledCheck"));
        auto *save = dialog.findChild<QPushButton *>(
            QStringLiteral("rdpSaveButton"));
        auto *error = dialog.findChild<QLabel *>(
            QStringLiteral("rdpErrorLabel"));
        QVERIFY(host);
        QVERIFY(port);
        QVERIFY(hostname);
        QVERIFY(enabled);
        QVERIFY(save);
        QVERIFY(error);
        QCOMPARE(port->minimum(), 1);
        QCOMPARE(port->maximum(), 65535);
        QCOMPARE(port->value(), 3389);
        QVERIFY(!enabled->isChecked());
        QVERIFY(!host->text().trimmed().isEmpty());

        QSignalSpy accepted(&dialog, &QDialog::accepted);
        QSignalSpy failed(m_api, &ApiClient::requestFailedDetailed);
        const int before = m_server.patchCount;

        host->clear();
        enabled->setChecked(true);
        save->click();
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(m_server.patchCount, before);
        QVERIFY(error->isVisible() || !error->text().isEmpty());
        QVERIFY(error->text().contains(QStringLiteral("хост"),
                                       Qt::CaseInsensitive));

        host->setText(QStringLiteral("http://desktop"));
        save->click();
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(m_server.patchCount, before);
        QVERIFY(error->text().contains(QStringLiteral("схем"),
                                       Qt::CaseInsensitive)
                || error->text().contains(QStringLiteral("порт"),
                                          Qt::CaseInsensitive));

        host->setText(QStringLiteral("desktop-01"));
        hostname->setText(QStringLiteral("bad name"));
        save->click();
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(m_server.patchCount, before);
        QVERIFY(error->text().contains(QStringLiteral("Hostname"),
                                       Qt::CaseInsensitive));

        port->setValue(70000);
        QCOMPARE(port->value(), 65535);
        port->setValue(0);
        QCOMPARE(port->value(), 1);
    }

    void dialogDetectsLocalAddress()
    {
        RdpSettingsDialog dialog(m_api, QJsonObject{}, nullptr);
        auto *host = dialog.findChild<QLineEdit *>(
            QStringLiteral("rdpHostEdit"));
        auto *hostname = dialog.findChild<QLineEdit *>(
            QStringLiteral("rdpHostnameEdit"));
        auto *detect = dialog.findChild<QPushButton *>(
            QStringLiteral("rdpDetectButton"));
        auto *result = dialog.findChild<QLabel *>(
            QStringLiteral("rdpDetectResultLabel"));
        QVERIFY(host);
        QVERIFY(hostname);
        QVERIFY(detect);
        QVERIFY(result);

        host->clear();
        hostname->clear();
        detect->click();
        QVERIFY(!host->text().trimmed().isEmpty());
        QCOMPARE(host->text().trimmed(), RdpSettings::detectedHost());
        QVERIFY(!result->text().isEmpty());
        if (!RdpSettings::machineHostname().isEmpty()) {
            QCOMPARE(hostname->text().trimmed(),
                     RdpSettings::machineHostname());
        }
    }

    void dialogSavesPatch()
    {
        m_server.rejectWithFieldError = false;
        m_server.rejectCode.clear();
        m_server.rejectMessage.clear();
        m_server.lastPatchBody.clear();
        const int before = m_server.patchCount;

        RdpSettingsDialog dialog(m_api, dialogUser(), nullptr);
        auto *host = dialog.findChild<QLineEdit *>(
            QStringLiteral("rdpHostEdit"));
        auto *port = dialog.findChild<QSpinBox *>(
            QStringLiteral("rdpPortSpin"));
        auto *hostname = dialog.findChild<QLineEdit *>(
            QStringLiteral("rdpHostnameEdit"));
        auto *enabled = dialog.findChild<QCheckBox *>(
            QStringLiteral("rdpEnabledCheck"));
        auto *save = dialog.findChild<QPushButton *>(
            QStringLiteral("rdpSaveButton"));
        auto *status = dialog.findChild<QLabel *>(
            QStringLiteral("rdpStatusLabel"));
        QVERIFY(host);
        QVERIFY(port);
        QVERIFY(hostname);
        QVERIFY(enabled);
        QVERIFY(save);
        QVERIFY(status);

        QSignalSpy accepted(&dialog, &QDialog::accepted);
        QSignalSpy updated(&dialog, &RdpSettingsDialog::profileUpdated);
        QSignalSpy failed(m_api, &ApiClient::requestFailedDetailed);

        host->setText(QStringLiteral("10.20.30.40"));
        port->setValue(3391);
        hostname->setText(QStringLiteral("PC-42"));
        enabled->setChecked(true);
        save->click();

        QTRY_COMPARE_WITH_TIMEOUT(accepted.count(), 1, 5000);
        QCOMPARE(updated.count(), 1);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(m_server.patchCount, before + 1);

        const QJsonObject body =
            QJsonDocument::fromJson(m_server.lastPatchBody).object();
        QCOMPARE(body.value(QStringLiteral("rdp_host")).toString(),
                 QStringLiteral("10.20.30.40"));
        QCOMPARE(body.value(QStringLiteral("rdp_port")).toInt(), 3391);
        QVERIFY(body.value(QStringLiteral("rdp_enabled")).toBool());
        QCOMPARE(body.value(QStringLiteral("hostname")).toString(),
                 QStringLiteral("PC-42"));

        const RdpSettings::Profile current = dialog.currentProfile();
        QCOMPARE(current.host, QStringLiteral("10.20.30.40"));
        QCOMPARE(current.port, 3391);
        QVERIFY(current.enabled);
        QCOMPARE(current.hostname, QStringLiteral("PC-42"));
        QVERIFY(status->text().contains(QStringLiteral("разрешён")));
    }

private:
    RdpMockServer m_server;
    ApiClient *m_api = nullptr;
};

QTEST_MAIN(RdpTest)

#include "tst_rdp.moc"

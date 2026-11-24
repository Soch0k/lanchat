#include "wsclient.h"

#include <QAbstractSocket>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslError>
#include <QSslSocket>
#include <QTimer>
#include <QWebSocket>
#include <QWebSocketProtocol>

namespace {

const int kReconnectDelaysSeconds[] = {1, 2, 5, 10, 30};

QString describeSslErrors(const QList<QSslError> &errors)
{
    QStringList details;
    for (const QSslError &error : errors) {
        const QString text = error.errorString().trimmed();
        if (!text.isEmpty())
            details.append(text);
    }
    if (details.isEmpty())
        return QStringLiteral("Ошибка TLS при подключении онлайн-обновлений.");
    return QStringLiteral("Не удалось установить защищённое соединение онлайн-обновлений: %1")
            .arg(details.join(QStringLiteral("; ")));
}

} // namespace

WsClient::WsClient(QObject *parent)
    : QObject(parent)
    , m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
    , m_reconnectTimer(new QTimer(this))
    , m_heartbeatTimer(new QTimer(this))
    , m_helloTimeout(new QTimer(this))
    , m_sslConfiguration(QSslConfiguration::defaultConfiguration())
    , m_serverSeq(0)
    , m_state(State::Disconnected)
    , m_reconnectAttempt(0)
    , m_heartbeatSeconds(30)
    , m_pongTimeoutSeconds(90)
    , m_lastPingMs(0)
    , m_pingOutstanding(false)
    , m_manualClose(false)
    , m_authFailed(false)
    , m_tlsFailed(false)
    , m_helloReceived(false)
{
    m_sslConfiguration.setPeerVerifyMode(QSslSocket::VerifyPeer);
    m_sslConfiguration.setProtocol(QSsl::TlsV1_2OrLater);

    m_reconnectTimer->setSingleShot(true);
    m_helloTimeout->setSingleShot(true);
    m_helloTimeout->setInterval(12000);

    connect(m_reconnectTimer, &QTimer::timeout, this, &WsClient::openInternal);
    connect(m_heartbeatTimer, &QTimer::timeout, this, [this]() {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (m_pingOutstanding
                && now - m_lastPingMs
                   > static_cast<qint64>(m_pongTimeoutSeconds) * 1000) {
            m_lastError = QStringLiteral(
                        "Сервер не ответил на heartbeat. Переподключение…");
            emit errorOccurred(m_lastError);
            m_socket->abort();
            return;
        }
        sendPing();
    });
    connect(m_helloTimeout, &QTimer::timeout, this, [this]() {
        if (!m_helloReceived
                && m_socket->state() == QAbstractSocket::ConnectedState) {
            m_lastError = QStringLiteral("Сервер не прислал hello. Переподключение…");
            emit errorOccurred(m_lastError);
            m_socket->abort();
        }
    });

    connect(m_socket, &QWebSocket::connected, this, [this]() {
        m_lastError.clear();

        if (webSocketUrl().scheme() == QStringLiteral("wss")
                && !m_tlsFingerprint.isEmpty()) {
            QString fingerprintError;
            if (!verifyFingerprint(&fingerprintError)) {
                m_lastError = fingerprintError;
                m_tlsFailed = true;
                emit errorOccurred(m_lastError);
                m_socket->abort();
                setState(State::Disconnected);
                return;
            }
        }

        setState(State::Connecting);
        m_helloReceived = false;
        m_helloTimeout->start();
    });
    connect(m_socket, &QWebSocket::sslErrors, this,
            [this](const QList<QSslError> &errors) {
        // TLS verification is never disabled: ignoreSslErrors() is not called.
        m_tlsFailed = true;
        m_lastError = describeSslErrors(errors);
        emit errorOccurred(m_lastError);
    });
    connect(m_socket, &QWebSocket::textMessageReceived, this,
            &WsClient::handleTextMessage);
    connect(m_socket, &QWebSocket::disconnected, this,
            &WsClient::handleDisconnected);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(m_socket, &QWebSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
#else
    connect(m_socket,
            QOverload<QAbstractSocket::SocketError>::of(&QWebSocket::error),
            this, [this](QAbstractSocket::SocketError) {
#endif
        m_lastError = m_socket->errorString();
        if (m_lastError.isEmpty())
            m_lastError = QStringLiteral("Ошибка соединения онлайн-обновлений.");
        emit errorOccurred(m_lastError);
    });
}

WsClient::~WsClient()
{
    m_manualClose = true;
    stopTimers();
    // Do not deliver state/error signals while the owning window is being
    // destroyed; QWebSocket can emit from abort().
    disconnect(m_socket, nullptr, this, nullptr);
    if (m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->abort();
}

void WsClient::setServerUrl(const QString &url)
{
    m_serverUrl = url.trimmed();
}

QString WsClient::serverUrl() const
{
    return m_serverUrl;
}

void WsClient::setTlsConfiguration(const QSslConfiguration &configuration,
                                   const QByteArray &fingerprint)
{
    m_sslConfiguration = configuration;
    m_tlsFingerprint = fingerprint;
}

void WsClient::open(const QString &accessToken)
{
    m_accessToken = accessToken;
    m_manualClose = false;
    m_authFailed = false;
    m_tlsFailed = false;
    m_reconnectAttempt = 0;
    m_lastError.clear();
    m_helloReceived = false;
    m_reconnectTimer->stop();
    stopTimers();

    if (m_serverUrl.isEmpty()) {
        m_lastError = QStringLiteral("Адрес сервера не задан.");
        emit errorOccurred(m_lastError);
        setState(State::Disconnected);
        return;
    }
    if (m_accessToken.isEmpty()) {
        m_lastError = QStringLiteral("Нет токена для онлайн-обновлений.");
        emit errorOccurred(m_lastError);
        emit tokenExpired();
        setState(State::Disconnected);
        return;
    }

    // Restarting on an existing socket must not start a parallel reconnect
    // from the old disconnected signal.
    if (m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_manualClose = true;
        m_socket->abort();
        m_manualClose = false;
    }

    openInternal();
}

void WsClient::setAccessToken(const QString &accessToken)
{
    m_accessToken = accessToken;
}

void WsClient::close()
{
    m_manualClose = true;
    m_reconnectTimer->stop();
    stopTimers();
    if (m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->close();
    setState(State::Disconnected);
}

WsClient::State WsClient::state() const
{
    return m_state;
}

bool WsClient::isOnline() const
{
    return m_state == State::Online;
}

QString WsClient::lastError() const
{
    return m_lastError;
}

qint64 WsClient::serverSeq() const
{
    return m_serverSeq;
}

QString WsClient::serverEpoch() const
{
    return m_serverEpoch;
}

void WsClient::openInternal()
{
    if (m_manualClose || m_authFailed)
        return;
    if (m_accessToken.isEmpty()) {
        m_lastError = QStringLiteral("Нет токена для онлайн-обновлений.");
        emit tokenExpired();
        setState(State::Disconnected);
        return;
    }

    const QUrl url = webSocketUrl();
    if (!url.isValid() || url.host().isEmpty()) {
        m_lastError = QStringLiteral("Некорректный адрес сервера для онлайн-обновлений.");
        emit errorOccurred(m_lastError);
        setState(State::Disconnected);
        return;
    }

    QNetworkRequest request(url);
    request.setRawHeader("Authorization",
                         "Bearer " + m_accessToken.toUtf8());
    request.setRawHeader("X-Protocol-Version", "2");
    request.setRawHeader("X-Client-Version",
                         QCoreApplication::applicationVersion().toUtf8());
    request.setRawHeader("Accept", "application/json");
    if (url.scheme() == QStringLiteral("wss")) {
        // QWebSocket uses the socket-level configuration for the handshake.
        m_socket->setSslConfiguration(m_sslConfiguration);
        request.setSslConfiguration(m_sslConfiguration);
    }

    setState(State::Connecting);
    m_socket->open(request);
}

void WsClient::scheduleReconnect()
{
    if (m_manualClose || m_authFailed || m_tlsFailed) {
        setState(State::Disconnected);
        return;
    }
    if (m_reconnectTimer->isActive())
        return;

    const int lastIndex = static_cast<int>(sizeof(kReconnectDelaysSeconds)
                                           / sizeof(kReconnectDelaysSeconds[0])) - 1;
    const int index = qBound(0, m_reconnectAttempt, lastIndex);
    const int delaySeconds = kReconnectDelaysSeconds[index];
    if (m_reconnectAttempt <= lastIndex)
        ++m_reconnectAttempt;

    setState(State::Reconnecting);
    m_reconnectTimer->start(delaySeconds * 1000);
}

void WsClient::setState(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(m_state);
}

void WsClient::startHeartbeat(int seconds)
{
    m_heartbeatSeconds = qBound(5, seconds, 300);
    m_pongTimeoutSeconds = qBound(m_heartbeatSeconds * 2, 90, 600);
    m_pingOutstanding = false;
    m_heartbeatTimer->start(m_heartbeatSeconds * 1000);
    sendPing();
}

void WsClient::stopTimers()
{
    m_heartbeatTimer->stop();
    m_helloTimeout->stop();
    m_pingOutstanding = false;
}

void WsClient::handleTextMessage(const QString &message)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(message.toUtf8(),
                                                           &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        qWarning() << "WS: некорректный JSON-кадр";
        return;
    }

    const QJsonObject object = document.object();
    const QString type = object.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("hello")) {
        handleHello(object);
        return;
    }

    if (type == QStringLiteral("event")) {
        const QString eventType =
                object.value(QStringLiteral("event_type")).toString();
        const qint64 seq = static_cast<qint64>(
                    object.value(QStringLiteral("seq")).toDouble());
        if (eventType.isEmpty())
            return;
        if (m_serverSeq > 0 && seq > m_serverSeq + 1)
            emit eventGapDetected(m_serverSeq + 1, seq);
        if (seq > m_serverSeq)
            m_serverSeq = seq;
        emit eventReceived(eventType, seq,
                           object.value(QStringLiteral("data")).toObject(),
                           object.value(QStringLiteral("ts")).toString());
        return;
    }

    if (type == QStringLiteral("ping")) {
        m_pingOutstanding = false;
        sendPong(object.value(QStringLiteral("ts")).toString());
        return;
    }

    if (type == QStringLiteral("pong")) {
        m_pingOutstanding = false;
        return;
    }

    // subscribe/subscribed/error and unknown frames do not break the socket.
}

void WsClient::handleHello(const QJsonObject &object)
{
    const int serverProtocol =
            object.value(QStringLiteral("protocol")).toInt(2);
    const int minProtocol =
            object.value(QStringLiteral("min_protocol")).toInt(0);
    const int heartbeatSeconds =
            object.value(QStringLiteral("heartbeat_seconds")).toInt(30);
    const int pongTimeout =
            object.value(QStringLiteral("pong_timeout_seconds")).toInt(90);

    if ((serverProtocol > 0 && serverProtocol < 2) || minProtocol > 2) {
        m_lastError = QStringLiteral(
                    "Версия протокола сервера не поддерживается этим клиентом.");
        m_manualClose = true;
        m_helloTimeout->stop();
        emit protocolUnsupported(serverProtocol);
        m_socket->close();
        setState(State::Disconnected);
        return;
    }

    m_helloReceived = true;
    m_helloTimeout->stop();
    m_lastError.clear();
    m_serverSeq = static_cast<qint64>(
                object.value(QStringLiteral("seq")).toDouble());
    m_serverEpoch = object.value(QStringLiteral("server_epoch")).toString();
    m_reconnectAttempt = 0;
    startHeartbeat(heartbeatSeconds > 0 ? heartbeatSeconds : 30);
    if (pongTimeout > 0)
        m_pongTimeoutSeconds = qBound(m_heartbeatSeconds, pongTimeout, 600);
    setState(State::Online);
    emit helloReceived(m_serverSeq, m_serverEpoch,
                       object.value(QStringLiteral("server_time")).toString());
}

void WsClient::handleDisconnected()
{
    const int closeCode = static_cast<int>(m_socket->closeCode());
    const QString closeReason = m_socket->closeReason();
    stopTimers();
    m_helloReceived = false;

    if (m_manualClose || m_tlsFailed) {
        setState(State::Disconnected);
        return;
    }

    if (closeCode == 4401) {
        m_authFailed = true;
        m_lastError = QStringLiteral(
                    "Access-токен истёк. Требуется обновление сессии.");
        setState(State::Disconnected);
        emit tokenExpired();
        return;
    }
    if (closeCode == 4403) {
        m_authFailed = true;
        m_lastError = QStringLiteral(
                    "Сессия отозвана или пользователь отключён.");
        setState(State::Disconnected);
        emit sessionRevoked();
        return;
    }
    if (closeCode == 4426) {
        m_authFailed = true;
        m_lastError = QStringLiteral(
                    "Сервер отклонил версию протокола. Обновите клиент.");
        setState(State::Disconnected);
        emit protocolUnsupported(0);
        return;
    }

    if (closeReason.trimmed().isEmpty() && m_lastError.isEmpty())
        m_lastError = QStringLiteral("Соединение с сервером потеряно.");
    scheduleReconnect();
}

void WsClient::sendJson(const QJsonObject &object)
{
    if (m_socket->state() != QAbstractSocket::ConnectedState)
        return;
    m_socket->sendTextMessage(
                QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)));
}

void WsClient::sendPing()
{
    if (m_socket->state() != QAbstractSocket::ConnectedState)
        return;
    QJsonObject object;
    object.insert(QStringLiteral("type"), QStringLiteral("ping"));
    object.insert(QStringLiteral("ts"), nowIso());
    sendJson(object);
    m_lastPingMs = QDateTime::currentMSecsSinceEpoch();
    m_pingOutstanding = true;
}

void WsClient::sendPong(const QString &ts)
{
    QJsonObject object;
    object.insert(QStringLiteral("type"), QStringLiteral("pong"));
    object.insert(QStringLiteral("ts"), ts.isEmpty() ? nowIso() : ts);
    object.insert(QStringLiteral("server_time"), nowIso());
    sendJson(object);
}

QUrl WsClient::webSocketUrl() const
{
    QUrl base(m_serverUrl);
    if (!base.isValid() || base.host().isEmpty())
        return QUrl();

    const QString scheme = base.scheme().toLower();
    if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https"))
        return QUrl();

    QString path = base.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    if (path.endsWith(QStringLiteral("/api/v1")))
        path.chop(7);
    path += QStringLiteral("/api/v1/ws");

    QUrl url;
    url.setScheme(scheme == QStringLiteral("https") ? QStringLiteral("wss")
                                                    : QStringLiteral("ws"));
    url.setHost(base.host());
    if (base.port() != -1)
        url.setPort(base.port());
    url.setPath(path);
    return url;
}

bool WsClient::verifyFingerprint(QString *errorMessage) const
{
    if (m_tlsFingerprint.isEmpty())
        return true;

    // A CA fingerprint is already the trust anchor of the SSL configuration.
    for (const QSslCertificate &certificate : m_sslConfiguration.caCertificates()) {
        if (certificate.digest(QCryptographicHash::Sha256).toHex() == m_tlsFingerprint)
            return true;
    }

    const QSslConfiguration configuration = m_socket->sslConfiguration();
    QList<QSslCertificate> chain = configuration.peerCertificateChain();
    const QSslCertificate peer = configuration.peerCertificate();
    if (!peer.isNull() && !chain.contains(peer))
        chain.append(peer);

    for (const QSslCertificate &certificate : chain) {
        if (certificate.digest(QCryptographicHash::Sha256).toHex() == m_tlsFingerprint)
            return true;
    }

    if (errorMessage) {
        *errorMessage = QStringLiteral(
                    "Отпечаток TLS-сертификата WebSocket не совпадает с ожидаемым. "
                    "Соединение отклонено.");
    }
    return false;
}

QString WsClient::nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

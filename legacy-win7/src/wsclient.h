#ifndef WSCLIENT_H
#define WSCLIENT_H

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QSslConfiguration>
#include <QString>
#include <QUrl>

class QTimer;
class QWebSocket;

// Realtime client for protocol v2: hello/event/ping/pong, Authorization Bearer,
// reconnect with backoff 1/2/5/10/30 seconds and 30/90-second heartbeat.
// Qt 5.15 compatible (QWebSocket from the websockets module).
class WsClient : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Disconnected,
        Connecting,
        Online,
        Reconnecting,
    };
    Q_ENUM(State)

    explicit WsClient(QObject *parent = nullptr);
    ~WsClient() override;

    void setServerUrl(const QString &url);
    QString serverUrl() const;

    // TLS for wss://. Chain and host name verification stay enabled; the
    // fingerprint pins a CA or leaf certificate.
    void setTlsConfiguration(const QSslConfiguration &configuration,
                             const QByteArray &fingerprint);

    void open(const QString &accessToken);
    void setAccessToken(const QString &accessToken);
    void close();

    State state() const;
    bool isOnline() const;
    QString lastError() const;
    qint64 serverSeq() const;
    QString serverEpoch() const;

signals:
    void stateChanged(WsClient::State state);
    void helloReceived(qint64 serverSeq, const QString &serverEpoch,
                       const QString &serverTime);
    void eventReceived(const QString &eventType, qint64 seq,
                       const QJsonObject &data, const QString &ts);
    void eventGapDetected(qint64 expectedSeq, qint64 receivedSeq);
    void tokenExpired();
    void sessionRevoked();
    void protocolUnsupported(int serverProtocol);
    void errorOccurred(const QString &message);

private:
    void openInternal();
    void scheduleReconnect();
    void setState(State state);
    void startHeartbeat(int seconds);
    void stopTimers();
    void handleTextMessage(const QString &message);
    void handleHello(const QJsonObject &object);
    void handleDisconnected();
    void sendJson(const QJsonObject &object);
    void sendPing();
    void sendPong(const QString &ts);
    QUrl webSocketUrl() const;
    bool verifyFingerprint(QString *errorMessage) const;
    static QString nowIso();

    QWebSocket *m_socket;
    QTimer *m_reconnectTimer;
    QTimer *m_heartbeatTimer;
    QTimer *m_helloTimeout;

    QString m_serverUrl;
    QString m_accessToken;
    QString m_lastError;
    QString m_serverEpoch;
    QSslConfiguration m_sslConfiguration;
    QByteArray m_tlsFingerprint;
    qint64 m_serverSeq;
    State m_state;
    int m_reconnectAttempt;
    int m_heartbeatSeconds;
    int m_pongTimeoutSeconds;
    qint64 m_lastPingMs;
    bool m_pingOutstanding;
    bool m_manualClose;
    bool m_authFailed;
    bool m_tlsFailed;
    bool m_helloReceived;
};

Q_DECLARE_METATYPE(WsClient::State)

#endif // WSCLIENT_H

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QSslConfiguration>
#include <QString>
#include <QUrl>

class QTimer;
class QWebSocket;

// Realtime-клиент протокола v2: hello/event/ping/pong, Authorization Bearer.
// Переподключение с backoff 1/2/5/10/30 секунд, heartbeat 30/90 секунд.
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

    // TLS для wss://: системные CA + собственный CA и/или SHA-256 leaf.
    // Проверка цепочки/имени хоста не отключается.
    void setTlsConfiguration(const QSslConfiguration &configuration,
                             const QByteArray &fingerprint);

    // Открыть соединение. Повторный вызов перезапускает его.
    void open(const QString &accessToken);
    // Обновить токен для будущих переподключений без разрыва текущего WS.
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
    static QString nowIso();

    QWebSocket *m_socket = nullptr;
    QTimer *m_reconnectTimer = nullptr;
    QTimer *m_heartbeatTimer = nullptr;
    QTimer *m_helloTimeout = nullptr;

    QString m_serverUrl;
    QString m_accessToken;
    QString m_lastError;
    QString m_serverEpoch;
    QSslConfiguration m_sslConfiguration;
    QByteArray m_tlsFingerprint;
    qint64 m_serverSeq = 0;
    State m_state = State::Disconnected;
    int m_reconnectAttempt = 0;
    int m_heartbeatSeconds = 30;
    int m_pongTimeoutSeconds = 90;
    qint64 m_lastPingMs = 0;
    bool m_pingOutstanding = false;
    bool m_manualClose = false;
    bool m_authFailed = false;
    bool m_tlsFailed = false;
    bool m_helloReceived = false;
};

Q_DECLARE_METATYPE(WsClient::State)

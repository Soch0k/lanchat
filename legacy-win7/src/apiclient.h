#ifndef APICLIENT_H
#define APICLIENT_H

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;

// Minimal asynchronous REST client for the LanChat protocol v2.
// Only login, logout and the read-only chat list are implemented in the
// legacy skeleton. Tokens live in memory only; they are never written to
// QSettings or to disk.
class ApiClient : public QObject
{
    Q_OBJECT

public:
    explicit ApiClient(QObject *parent = nullptr);

    // Accepts "host", "host:8443", "https://host:8443" and normalizes the
    // result to "https://host:8443/api/v1". Returns an invalid URL and fills
    // errorMessage on failure.
    static QUrl normalizeBaseUrl(const QString &input, QString *errorMessage = nullptr);

    void login(const QString &serverUrl, const QString &username, const QString &password);
    void fetchChats();
    void logout();

    bool isAuthenticated() const;
    QUrl baseUrl() const;
    QJsonObject currentUser() const;
    QJsonObject serverInfo() const;

signals:
    void loginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void loginFailed(const QString &message);
    void chatsReceived(const QJsonArray &chats);
    void chatsFailed(const QString &message);
    void authenticationLost(const QString &message);

private:
    QNetworkRequest makeRequest(const QString &path) const;
    void applyTls(QNetworkRequest &request) const;
    bool checkReply(QNetworkReply *reply, QString *errorMessage) const;
    bool verifyPinnedChain(QNetworkReply *reply) const;
    bool loadCaCertificateFile(const QString &path);
    void loadTlsSettings();
    static QString replyErrorMessage(QNetworkReply *reply);
    static bool isHexFingerprint(const QString &value);

    QNetworkAccessManager *m_network;
    QUrl m_baseUrl;
    QString m_accessToken;
    QString m_refreshToken;
    QJsonObject m_user;
    QJsonObject m_server;
    QList<QSslCertificate> m_caCertificates;
    QByteArray m_pinnedFingerprint;
    bool m_loginInFlight;
};

#endif // APICLIENT_H

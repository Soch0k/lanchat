#pragma once

#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;

// Асинхронный REST-клиент. Токены живут только в памяти процесса.
class ApiClient : public QObject
{
    Q_OBJECT

public:
    explicit ApiClient(QObject *parent = nullptr);

    // Возвращает false, если URL пустой/некорректный. Допустимы http и https.
    bool setServerUrl(const QString &url);
    QString serverUrl() const;

    void setTimeoutMs(int ms);
    int timeoutMs() const;

    void checkHealth();
    void login(const QString &username, const QString &password);
    void fetchMe();
    void logout();

    void clearSession();
    bool hasSession() const;

    static QString normalizeServerUrl(const QString &raw);

signals:
    void healthSucceeded(const QJsonObject &info);
    void loginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void meReceived(const QJsonObject &user);
    void logoutSucceeded();
    void requestFailed(const QString &operation, const QString &message);

private:
    QUrl endpointUrl(const QString &path) const;
    QNetworkRequest buildRequest(const QString &path, bool authenticated) const;
    void send(QNetworkReply *reply, const QString &operation);
    void handleReply(QNetworkReply *reply, const QString &operation);

    static QString serverErrorMessage(int httpStatus, const QByteArray &body);
    static QString networkErrorMessage(QNetworkReply::NetworkError error);

    QNetworkAccessManager *m_manager = nullptr;
    QString m_baseUrl;
    QString m_accessToken;
    QString m_refreshToken;
    int m_timeoutMs = 10000;
};

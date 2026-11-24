#pragma once

#include "models.h"

#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantMap>
#include <QVector>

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

    // Чаты и сообщения.
    void listChats(int limit = 100, const QString &cursor = QString());
    void createDirectChat(const QString &userId);
    void listMessages(const QString &chatId, const QString &beforeId = QString(),
                      int limit = 50);
    void sendMessage(const QString &chatId, const QString &text,
                     const QString &clientMsgId,
                     const QString &replyToId = QString());
    void markRead(const QString &chatId, qint64 lastReadSeq);
    void pinChat(const QString &chatId);
    void unpinChat(const QString &chatId);
    void sync(qint64 sinceSeq, const QString &serverEpoch = QString(),
              int limit = 500);
    void getUsers(const QString &query = QString(), int limit = 100);

    void clearSession();
    bool hasSession() const;
    QString accessToken() const;

    static QString normalizeServerUrl(const QString &raw);

signals:
    void healthSucceeded(const QJsonObject &info);
    void loginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void meReceived(const QJsonObject &user);
    void logoutSucceeded();

    void chatsReceived(const QVector<Chat> &chats, bool hasMore,
                       const QString &nextCursor);
    void chatCreated(const Chat &chat);
    void messagesReceived(const QString &chatId, const QString &beforeId,
                          const QVector<Message> &messages, bool hasMore);
    void messageSent(const QString &chatId, const Message &message,
                     const QString &clientMsgId);
    void chatRead(const QString &chatId, qint64 lastReadSeq);
    void chatPinned(const QString &chatId, qint64 pinnedAtMs, int position);
    void chatUnpinned(const QString &chatId);
    void usersReceived(const QVector<UserSummary> &users, bool hasMore);
    void syncReceived(const SyncResult &result);

    void sendMessageFailed(const QString &chatId, const QString &clientMsgId,
                           const QString &message, bool retryable);
    void unauthorized(const QString &operation);
    void requestFailedDetailed(const QString &operation, const QString &message,
                               const QString &code, int httpStatus);
    void requestFailed(const QString &operation, const QString &message);

private:
    QUrl endpointUrl(const QString &path) const;
    QNetworkRequest buildRequest(const QString &path, bool authenticated) const;
    void send(QNetworkReply *reply, const QString &operation,
              const QVariantMap &context = QVariantMap());
    void handleReply(QNetworkReply *reply, const QString &operation);
    void parseSuccess(const QString &operation, const QJsonObject &object,
                      const QVariantMap &context);
    bool ensureSession(const QString &operation);

    static QString serverErrorMessage(int httpStatus, const QByteArray &body,
                                      QString *codeOut = nullptr);
    static QString networkErrorMessage(QNetworkReply::NetworkError error);

    QNetworkAccessManager *m_manager = nullptr;
    QString m_baseUrl;
    QString m_accessToken;
    QString m_refreshToken;
    int m_timeoutMs = 10000;
};

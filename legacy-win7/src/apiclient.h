#ifndef APICLIENT_H
#define APICLIENT_H

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QNetworkReply>
#include <QObject>
#include <QPair>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTimer;

// Asynchronous REST client for the LanChat protocol v2, Qt 5.15 compatible.
// Tokens live in memory only; the legacy client never persists credentials or
// refresh tokens. TLS verification is never disabled: a configured CA replaces
// the system trust store and tls/fingerprint_sha256 pins the CA or leaf.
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
    // Смена временного пароля после login с must_change_password=true.
    void changePassword(const QString &currentPassword,
                        const QString &newPassword);
    void logout();
    void refreshSession();

    void fetchChats(int limit = 100, const QString &cursor = QString());
    void createDirectChat(const QString &userId);
    void fetchMessages(const QString &chatId, const QString &beforeId = QString(),
                       int limit = 50);
    void sendMessage(const QString &chatId, const QString &text,
                     const QString &clientMsgId,
                     const QString &replyToId = QString(),
                     const QStringList &attachmentIds = QStringList());
    void markRead(const QString &chatId, qint64 lastReadSeq);
    void pinChat(const QString &chatId);
    void unpinChat(const QString &chatId);
    void fetchUsers(const QString &query = QString(), int limit = 100);
    void sync(qint64 sinceSeq, const QString &serverEpoch = QString(), int limit = 500);

    // Files. localId correlates asynchronous signals; it is generated when
    // empty. Chunks are uploaded with Content-Range and the server's suggested
    // chunk size.
    void startUpload(const QString &filename, qint64 size, const QString &sha256,
                     const QString &mime, const QString &localId = QString());
    void uploadChunk(const QString &localId, const QString &uploadId, qint64 offset,
                     const QByteArray &data, qint64 totalSize);
    void completeUpload(const QString &localId, const QString &uploadId,
                        const QString &sha256 = QString());
    void cancelUpload(const QString &localId, const QString &uploadId);
    void downloadFile(const QString &attachmentId, const QString &destinationPath,
                      const QString &localId = QString());
    void cancelDownload(const QString &localId);

    // «Избранное» is forwarding, not archival storage. Files saved there may be
    // removed by automatic cleanup; the API returns a retention notice.
    void saveMessage(const QString &messageId,
                     const QStringList &attachmentIds = QStringList());
    void saveFile(const QString &attachmentId);
    void unsave(const QString &savedId);
    void listSaved(int limit = 50, const QString &cursor = QString());

    // Tasks. The assignee is chosen by the UI from context (message author,
    // direct-chat peer, selected user) and is read-only in the form.
    void listTasks(const QString &role = QStringLiteral("assignee"),
                   const QString &status = QString(),
                   const QString &priority = QString(), bool overdueOnly = false,
                   const QString &cursor = QString(), int limit = 50);
    void getTask(const QString &taskId);
    void createTask(const QString &chatId, const QString &sourceMessageId,
                    const QString &assigneeId, const QString &title,
                    const QString &description, const QString &priority,
                    const QString &dueDate,
                    const QString &requestId = QString());
    void changeTaskStatus(const QString &taskId, const QString &status,
                          const QString &comment = QString());
    void cancelTask(const QString &taskId, const QString &reason = QString());
    void reopenTask(const QString &taskId, const QString &comment = QString());

    // Admin RDP support. No RDP passwords are stored or proxied.
    void getSupportInfo(const QString &userId);
    void recordRdpAudit(const QString &userId, const QString &host, int port,
                        const QString &client, const QString &note = QString());

    bool isAuthenticated() const;
    QUrl baseUrl() const;
    QString accessToken() const;
    QJsonObject currentUser() const;
    QJsonObject serverInfo() const;
    QString currentUserId() const;
    QString currentUserRole() const;
    bool isAdmin() const;
    bool canCreateTasks() const;

    // Used by the WebSocket client to build an equivalent TLS configuration.
    QSslConfiguration sslConfiguration() const;
    QByteArray tlsFingerprint() const;

signals:
    void loginSucceeded(const QJsonObject &user, const QJsonObject &server);
    void loginFailed(const QString &message);
    void passwordChangeRequired(const QString &message);
    void passwordChanged();
    void passwordChangeFailed(const QString &message);
    void sessionRefreshed();
    void sessionExpired(const QString &message);

    void chatsReceived(const QJsonArray &chats, bool hasMore,
                       const QString &nextCursor);
    void chatsFailed(const QString &message);
    void directChatReady(const QString &userId, const QJsonObject &chat);
    void messagesReceived(const QString &chatId, const QString &beforeId,
                          const QJsonArray &messages, bool hasMore,
                          const QString &nextCursor);
    void messagesFailed(const QString &chatId, const QString &message);
    void messageSent(const QString &chatId, const QJsonObject &message,
                     const QString &clientMsgId);
    void sendMessageFailed(const QString &chatId, const QString &clientMsgId,
                           const QString &message, bool retryable);
    void chatRead(const QString &chatId, qint64 lastReadSeq);
    void chatPinned(const QString &chatId, qint64 pinnedAtMs, int position);
    void chatUnpinned(const QString &chatId);
    void usersReceived(const QJsonArray &users, bool hasMore,
                       const QString &nextCursor);
    void usersFailed(const QString &message);
    void syncReceived(const QJsonArray &events, qint64 nextSeq, bool hasMore,
                      const QString &serverEpoch, const QString &snapshotSeq,
                      const QString &serverTime);
    void syncFailed(const QString &message);

    void uploadStarted(const QString &localId, const QJsonObject &session);
    void uploadProgress(const QString &localId, const QString &uploadId,
                        qint64 receivedBytes, qint64 totalBytes);
    void uploadCompleted(const QString &localId, const QString &uploadId,
                         const QJsonObject &attachment);
    void uploadFailed(const QString &localId, const QString &uploadId,
                      const QString &message, const QString &code,
                      bool retryable);
    void uploadCanceled(const QString &localId, const QString &uploadId);

    void downloadProgress(const QString &localId, const QString &attachmentId,
                          qint64 receivedBytes, qint64 totalBytes);
    void downloadFinished(const QString &localId, const QString &attachmentId,
                          const QString &destinationPath);
    void downloadFailed(const QString &localId, const QString &attachmentId,
                        const QString &message, const QString &code);
    void downloadCanceled(const QString &localId, const QString &attachmentId);

    void savedItemsReceived(const QJsonArray &items, bool hasMore,
                            const QString &nextCursor,
                            const QString &retentionNotice);
    void savedFailed(const QString &message);
    void messageSaved(const QString &messageId, const QJsonArray &items,
                      const QString &retentionNotice);
    void fileSaved(const QString &attachmentId, const QJsonObject &item,
                   const QString &retentionNotice);
    void savedRemoved(const QString &savedId);

    void tasksReceived(const QString &role, const QJsonArray &tasks, bool hasMore,
                       const QString &nextCursor);
    void tasksFailed(const QString &role, const QString &message);
    void taskCreated(const QString &requestId, const QJsonObject &task,
                     const QJsonObject &card, qint64 seq);
    void taskFetched(const QJsonObject &task);
    void taskUpdated(const QJsonObject &task);
    void taskStatusChanged(const QJsonObject &task);
    void taskCancelled(const QJsonObject &task);
    void taskReopened(const QJsonObject &task);
    void taskActionFailed(const QString &operation, const QString &message);

    void supportInfoReceived(const QString &userId, const QJsonObject &info);
    void supportInfoFailed(const QString &userId, const QString &message);
    void rdpAuditRecorded(const QString &userId, const QJsonObject &entry);
    void rdpAuditFailed(const QString &userId, const QString &message);

    void requestFailed(const QString &operation, const QString &message,
                       const QString &code, int httpStatus);

private:
    struct PendingRequest
    {
        QString method;
        QString path;
        QUrlQuery query;
        QByteArray body;
        QByteArray contentType;
        QString operation;
        QVariantMap context;
        QList<QPair<QByteArray, QByteArray>> headers;
        bool authenticated = true;
        bool retried = false;
    };

    void submit(const PendingRequest &request);
    QNetworkReply *sendNow(const PendingRequest &request);
    QNetworkRequest makeRequest(const PendingRequest &request) const;
    void handleReply(QNetworkReply *reply);
    void dispatchSuccess(const PendingRequest &request, const QJsonObject &object,
                         int status);
    void emitFailure(const PendingRequest &request, const QString &message,
                     const QString &code, int status, bool retryable);
    void replayPendingRequests();
    void failQueuedRequests(const QString &message, const QString &code);
    void expireSession(const QString &message);
    void abortInFlight();
    void abortDownloads();
    void applyTls(QNetworkRequest &request) const;
    bool verifyPinnedChain(QNetworkReply *reply) const;
    bool loadCaCertificateFile(const QString &path);
    void loadTlsSettings();
    void scheduleRefresh();
    void stopRefreshTimer();
    static QString replyErrorMessage(QNetworkReply *reply, int status,
                                     const QByteArray &body, QString *code,
                                     QString *requestId = nullptr);
    static QString statusErrorMessage(int status, const QString &code);
    static QString networkErrorMessage(QNetworkReply::NetworkError error);
    static bool isHexFingerprint(const QString &value);

    QNetworkAccessManager *m_network;
    QTimer *m_refreshTimer;
    QUrl m_baseUrl;
    QString m_accessToken;
    QString m_refreshToken;
    QJsonObject m_user;
    QJsonObject m_server;
    QList<QSslCertificate> m_caCertificates;
    QByteArray m_pinnedFingerprint;
    QSslConfiguration m_sslConfiguration;
    QString m_tlsError;
    qint64 m_accessExpiresAtMs;
    bool m_refreshing;
    QList<PendingRequest> m_pendingRequests;
    QHash<QNetworkReply *, PendingRequest> m_inFlight;
    QHash<QString, QNetworkReply *> m_downloads;
};

#endif // APICLIENT_H

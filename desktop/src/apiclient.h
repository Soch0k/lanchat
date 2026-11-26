#pragma once

#include "models.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QSslConfiguration>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <QVector>

class QNetworkAccessManager;
class QTimer;

// Асинхронный REST-клиент. Access-токен живёт только в памяти процесса;
// refresh-токен сохраняется в SecureStore (DPAPI/0600) и ротируется.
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

    // CA-файл (PEM/DER) и/или SHA-256 fingerprint leaf-сертификата.
    // Если CA задан, ротация leaf обновляет pin автоматически; проверка
    // цепочки TLS при этом не отключается. Возвращает false при ошибке чтения CA или
    // некорректном fingerprint; в этом случае используется системный набор CA.
    bool setTlsOptions(const QString &caFile, const QString &fingerprint,
                       QString *errorMessage = nullptr);
    QSslConfiguration sslConfiguration() const;
    QByteArray tlsFingerprint() const;
    static QString normalizeFingerprint(const QString &fingerprint);

    void checkHealth();
    void login(const QString &username, const QString &password);
    void fetchMe();
    // POST /me/password. current_password/new_password уходят только в теле
    // запроса по TLS; пароль не пишется в журналы и настройки.
    void changePassword(const QString &currentPassword,
                        const QString &newPassword);
    // Пользовательский opt-in RDP: PATCH /me. hostname — необязательное
    // отображаемое имя компьютера; пароль не передаётся и не хранится.
    void updateRdpProfile(const QString &rdpHost, int rdpPort, bool rdpEnabled,
                          const QString &hostname);
    void logout();

    // Обновление access/refresh-токена. Повторные вызовы во время запроса
    // объединяются (single-flight). При отказе сервера сессия очищается.
    void refreshSession();
    bool hasRefreshToken() const;

    // Подставить refresh-токен, загруженный из SecureStore при старте.
    void setRestoredSession(const QString &refreshToken, const QString &userId,
                            const QString &username);

    // Android pairing: POST /auth/pairing/start. Требует активной сессии.
    void startPairing();

    // Чаты и сообщения.
    void listChats(int limit = 100, const QString &cursor = QString());
    void createDirectChat(const QString &userId);
    void createGroupChat(const QString &title, const QStringList &memberIds);
    void listMessages(const QString &chatId, const QString &beforeId = QString(),
                      int limit = 50);
    void sendMessage(const QString &chatId, const QString &text,
                     const QString &clientMsgId,
                     const QString &replyToId = QString(),
                     const QStringList &attachmentIds = QStringList());
    void markRead(const QString &chatId, qint64 lastReadSeq);
    void pinChat(const QString &chatId);
    void unpinChat(const QString &chatId);
    void sync(qint64 sinceSeq, const QString &serverEpoch = QString(),
              int limit = 500);
    void getUsers(const QString &query = QString(), int limit = 100);

    // Файлы. localId — клиентский идентификатор операции для корреляции
    // сигналов (несколько параллельных загрузок/скачиваний).
    void startUpload(const QString &filename, qint64 size,
                     const QString &sha256, const QString &mime,
                     const QString &localId = QString());
    void uploadChunk(const QString &localId, const QString &uploadId,
                     qint64 offset, const QByteArray &data, qint64 totalSize);
    // Упрощённые перегрузки для одной загрузки: total size запоминается из
    // ответа startUpload.
    void uploadChunk(const QString &uploadId, qint64 offset,
                     const QByteArray &data);
    void completeUpload(const QString &localId, const QString &uploadId,
                        const QString &sha256 = QString());
    void completeUpload(const QString &uploadId);
    void cancelUpload(const QString &localId, const QString &uploadId);
    void cancelUpload(const QString &uploadId);
    void downloadFile(const QString &attachmentId, const QString &destinationPath,
                      const QString &localId = QString());
    void cancelDownload(const QString &localId);
    // Превью изображения. SVG/HTML не принимаются и не рендерятся.
    void fetchThumbnail(const QString &attachmentId,
                        const QString &localId = QString());

    // «Избранное» — пересылка, не архив. Файлы не protected.
    void saveMessage(const QString &messageId,
                     const QStringList &attachmentIds = QStringList());
    void saveFile(const QString &attachmentId);
    void unsave(const QString &savedId);
    void listSaved(int limit = 50, const QString &cursor = QString());

    // Задания. Список не кэшируется: при ошибке UI показывает сообщение.
    void listTasks(const QString &role = QStringLiteral("assignee"),
                   const QString &status = QString(),
                   const QString &priority = QString(),
                   bool overdueOnly = false, const QString &cursor = QString(),
                   int limit = 50);
    void createTask(const QString &chatId, const QString &sourceMessageId,
                    const QString &assigneeId, const QString &title,
                    const QString &description, const QString &priority,
                    const QString &dueDate,
                    const QString &requestId = QString(),
                    const QStringList &attachmentIds = QStringList());
    void updateTask(const QString &taskId, const QJsonObject &patch);
    void changeTaskStatus(const QString &taskId, const QString &status,
                          const QString &comment = QString());
    void cancelTask(const QString &taskId, const QString &reason = QString());
    void reopenTask(const QString &taskId, const QString &comment = QString());

    // Проверка обновлений: GET /client/update?platform=windows10|linux&version=…
    // 204/пустой ответ означает «обновлений нет». Работа не блокируется;
    // автоматическая установка не выполняется.
    void checkForUpdate();

    // RDP-поддержка (admin): данные пользователя и аудит запуска.
    void getSupportInfo(const QString &userId);
    void recordRdpAudit(const QString &userId, const QString &host, int port,
                        const QString &client, const QString &note = QString());

    // Администрирование. Все методы требуют активной сессии; сервер
    // дополнительно проверяет роль admin и вернёт 403.
    // cursor — контракт v2; offset — совместимость с текущим сервером,
    // который отдаёт users/total/offset вместо items/has_more/next_cursor.
    void adminListUsers(const QString &query = QString(),
                        const QString &status = QString(),
                        const QString &role = QString(), int limit = 50,
                        const QString &cursor = QString(), int offset = 0);
    // generatePassword=true — пароль генерирует сервер и возвращает один раз.
    // Иначе temporaryPassword должен быть не короче 10 символов.
    void adminCreateUser(const AdminUserDraft &draft, bool generatePassword,
                         const QString &temporaryPassword = QString(),
                         const QString &requestId = QString());
    void adminUpdateUser(const QString &userId, const QJsonObject &patch);
    void adminResetPassword(const QString &userId, bool generatePassword = true,
                            const QString &temporaryPassword = QString());
    void adminRevokeSessions(const QString &userId,
                             const QString &reason = QString());
    void adminDisableUser(const QString &userId,
                          const QString &reason = QString());
    // Включение — PATCH /admin/users/{id} {"status":"active"}: отдельного
    // enable-endpoint в контракте нет.
    void adminEnableUser(const QString &userId);
    // Мягкое удаление: история сохраняется, вход/сессии блокируются.
    void adminDeleteUser(const QString &userId);

    void adminGetStorageSettings();
    void adminUpdateStorageSettings(const StorageSettings &settings,
                                    const QString &requestId = QString());
    void adminGetStorageUsage();
    void adminCleanup(const QString &reason = QString(),
                      bool dryRun = false,
                      const QString &requestId = QString());
    void adminListAudit(const QString &action = QString(),
                        const QString &actorId = QString(),
                        const QString &targetUserId = QString(),
                        const QString &fromIso = QString(),
                        const QString &toIso = QString(), int limit = 50,
                        const QString &cursor = QString(), int offset = 0);
    // Сессии пользователя: GET /admin/users/{id}/sessions и отзыв одной.
    void adminListUserSessions(const QString &userId);
    void adminRevokeUserSession(const QString &userId,
                                const QString &sessionId);
    // GET /admin/status (если есть) + GET /server/info; сигнал приходит по
    // мере ответов. Для старого сервера — резервный GET /health.
    void adminFetchStatus();

    void clearSession();
    bool hasSession() const;
    QString accessToken() const;

    static QString normalizeServerUrl(const QString &raw);

signals:
    void healthSucceeded(const QJsonObject &info);
    // mustChangePassword=true — сервер выдал временный пароль; чаты не
    // открываются, пока POST /me/password не завершится успешно.
    void loginSucceeded(const QJsonObject &user, const QJsonObject &server,
                        bool mustChangePassword);
    void meReceived(const QJsonObject &user);
    void passwordChangeRequired();
    void passwordChanged();
    void clientUpdateChecked(const QJsonObject &info);
    void rdpProfileUpdated(const QJsonObject &user);
    void logoutSucceeded();

    // Токены обновлены; WS можно переподключить с новым access-токеном.
    void sessionRefreshed();
    // sessionRejected=true — refresh-токен отвергнут, сессия очищена.
    void refreshFailed(const QString &message, bool sessionRejected);
    void pairingStarted(const QJsonObject &pairing);
    // Сервер перевыпустил leaf-сертификат, но он всё ещё подписан доверенным
    // CA. UI должен сохранить новый fingerprint, чтобы pin не ломался после
    // ротации сертификата.
    void tlsFingerprintRotated(const QString &fingerprint);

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

    // Загрузка файлов.
    void uploadStarted(const QString &localId, const UploadSession &session);
    void uploadChunkAccepted(const QString &localId, const QString &uploadId,
                             qint64 receivedBytes);
    void uploadCompleted(const QString &localId, const UploadSession &session,
                         const Attachment &attachment);
    void uploadFailed(const QString &localId, const QString &uploadId,
                      const QString &message, const QString &code,
                      bool retryable);
    void uploadCanceled(const QString &localId, const QString &uploadId);

    // Скачивание/превью.
    void downloadProgress(const QString &localId, const QString &attachmentId,
                          qint64 receivedBytes, qint64 totalBytes);
    void downloadFinished(const QString &localId, const QString &attachmentId,
                          const QString &destinationPath);
    void downloadFailed(const QString &localId, const QString &attachmentId,
                        const QString &message, const QString &code);
    void downloadCanceled(const QString &localId, const QString &attachmentId);
    void thumbnailFetched(const QString &localId, const QString &attachmentId,
                          const QByteArray &data, const QString &mime);
    void thumbnailFailed(const QString &localId, const QString &attachmentId,
                         const QString &message);

    // «Избранное».
    void savedItemsReceived(const QVector<SavedItem> &items, bool hasMore,
                            const QString &nextCursor,
                            const QString &retentionNotice);
    void messageSaved(const QString &messageId,
                      const QVector<SavedItem> &items);
    void fileSaved(const QString &attachmentId, const SavedItem &item);
    void savedRemoved(const QString &savedId);

    // Задания. requestId помогает форме отличить ответ на свой POST от
    // чужого задания, пришедшего по WebSocket.
    void tasksReceived(const QString &role, const QVector<Task> &tasks,
                       bool hasMore, const QString &nextCursor);
    void taskCreated(const QString &requestId, const Task &task,
                     const Message &card, qint64 seq);
    void taskUpdated(const Task &task);
    void taskStatusChanged(const Task &task);
    void taskCancelled(const Task &task);
    void taskReopened(const Task &task);

    // RDP-поддержка.
    void supportInfoReceived(const QString &userId,
                             const QJsonObject &supportInfo);
    void rdpAuditRecorded(const QString &userId, const QJsonObject &entry);

    // Администрирование. Пароль передаётся отдельным аргументом и не
    // дублируется в объекте пользователя; UI показывает его один раз.
    void adminUsersReceived(const QVector<AdminUser> &users, bool hasMore,
                            const QString &nextCursor, int nextOffset);
    void adminUserCreated(const AdminUser &user,
                          const QString &temporaryPassword,
                          bool mustChangePassword,
                          const QString &requestId);
    void adminUserUpdated(const AdminUser &user);
    void adminPasswordReset(const QString &userId,
                            const QString &temporaryPassword,
                            bool mustChangePassword);
    // revokedCount = -1 — сервер ответил 204 без количества.
    void adminSessionsRevoked(const QString &userId, int revokedCount);
    void adminUserDisabled(const AdminUser &user);
    void adminUserEnabled(const AdminUser &user);
    void adminUserDeleted(const QString &userId);

    void adminSessionsReceived(const QString &userId,
                               const QVector<AdminSession> &sessions);
    void adminSessionRevoked(const QString &userId,
                             const QString &sessionId);

    void adminStorageSettingsReceived(const StorageSettings &settings);
    void adminStorageSettingsUpdated(const StorageSettings &settings);
    void adminStorageUsageReceived(const StorageUsage &usage);
    void adminCleanupStarted(const CleanupRun &run);

    void adminAuditReceived(const QVector<AuditEntry> &entries, bool hasMore,
                            const QString &nextCursor, int nextOffset);
    void adminStatusReceived(const AdminServerStatus &status);

    void sendMessageFailed(const QString &chatId, const QString &clientMsgId,
                           const QString &message, bool retryable);
    void unauthorized(const QString &operation);
    void requestFailedDetailed(const QString &operation, const QString &message,
                               const QString &code, int httpStatus);
    void requestFailed(const QString &operation, const QString &message);

private:
    struct PendingRequest
    {
        QString method;
        QString path;
        QByteArray body;
        bool authenticated = true;
        QString operation;
        QVariantMap context;
        QByteArray contentType;
        QList<QPair<QByteArray, QByteArray>> extraHeaders;
    };

    QUrl endpointUrl(const QString &path) const;
    QNetworkRequest buildRequest(const QString &path, bool authenticated) const;
    QNetworkReply *sendRequest(
        const QString &method, const QString &path, const QByteArray &body,
        bool authenticated, const QString &operation,
        const QVariantMap &context = QVariantMap(),
        const QByteArray &contentType = QByteArray(),
        const QList<QPair<QByteArray, QByteArray>> &extraHeaders =
            QList<QPair<QByteArray, QByteArray>>());
    void handleReply(QNetworkReply *reply, const QString &operation);
    void parseSuccess(const QString &operation, const QJsonObject &object,
                      const QVariantMap &context);
    bool ensureSession(const QString &operation);
    void emitFailureFor(const QString &operation, const QVariantMap &context,
                        const QString &message, const QString &code,
                        int httpStatus, bool retryable);
    void queuePendingRequest(
        const QString &method, const QString &path, const QByteArray &body,
        const QString &operation, const QVariantMap &context,
        const QByteArray &contentType = QByteArray(),
        const QList<QPair<QByteArray, QByteArray>> &extraHeaders =
            QList<QPair<QByteArray, QByteArray>>());
    void replayPendingRequests();
    void finishRefreshFailure(const QString &message, bool sessionRejected);
    void scheduleProactiveRefresh();
    void scheduleRefreshRetry(int delayMs = 60000);
    void persistSession();
    void clearPersistedSession();
    QString tlsVerificationError(const QUrl &url,
                                 QNetworkReply::NetworkError networkError,
                                 const QSslConfiguration &configuration,
                                 const QString &sslErrorsDetail) const;

    static QString serverErrorMessage(int httpStatus, const QByteArray &body,
                                      QString *codeOut = nullptr);
    static QString networkErrorMessage(QNetworkReply::NetworkError error);

    QNetworkAccessManager *m_manager = nullptr;
    QTimer *m_refreshTimer = nullptr;
    QPointer<QNetworkReply> m_refreshReply;
    QSslConfiguration m_sslConfiguration;
    QByteArray m_tlsFingerprint;
    bool m_hasCustomCa = false;

    QString m_baseUrl;
    QString m_accessToken;
    QString m_refreshToken;
    QString m_userId;
    QString m_username;
    qint64 m_accessExpiresAtMs = 0;
    int m_timeoutMs = 10000;
    bool m_refreshing = false;
    bool m_mustChangePassword = false;
    QVector<PendingRequest> m_pendingRequests;
    QHash<QString, QPointer<QNetworkReply>> m_downloads;
    QHash<QString, QPair<QString, qint64>> m_uploadTotals;
    AdminServerStatus m_adminStatus;
};

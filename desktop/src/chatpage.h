#pragma once

#include "models.h"
#include "rdpcontroller.h"
#include "wsclient.h"

#include <QHash>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTextEdit;
class QTimer;
class QVBoxLayout;

class ApiClient;
class Cache;

// Рабочая страница чатов: список, лента сообщений, composer, pins, outbox.
class ChatPage : public QWidget
{
    Q_OBJECT

public:
    explicit ChatPage(ApiClient *api, Cache *cache, WsClient *ws,
                      QWidget *parent = nullptr);

    void start(const QJsonObject &user);
    void stop();
    void refresh();
    void createNewChat();
    void openSavedChat();
    void openChatById(const QString &chatId);
    // Обновление роли/ФИО после фонового /me (при восстановлении сессии).
    void updateCurrentUser(const QJsonObject &user);

    bool isActive() const;
    QString currentChatId() const;

signals:
    void logoutRequested(const QString &reason);
    void statusMessage(const QString &message, int timeoutMs);
    void connectionStateChanged(const QString &text);
    void taskOpenRequested(const Task &task);
    // Задание изменилось по WS-событию; TasksPage обновляет список/детали.
    void taskChanged(const Task &task);
    // Уведомление о задании: MainWindow показывает tray showMessage, ChatPage —
    // in-app баннер и статус. Дубли отсекаются по seq/ID задания.
    void taskNotification(const QString &title, const QString &text,
                          bool urgent);
    void taskBadgeChanged(int count);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct UploadTask
    {
        QString localId;
        QString chatId;
        QString filePath;
        QString fileName;
        QString mime;
        QString sha256;
        QString uploadId;
        QString error;
        qint64 size = 0;
        qint64 chunkSize = 4 * 1024 * 1024;
        qint64 sentBytes = 0;
        qint64 receivedBytes = 0;
        bool hashing = false;
        bool inFlight = false;
        bool ready = false;
        bool failed = false;
        bool canceled = false;
        bool queued = false;
        bool slotReserved = false;
        Attachment attachment;
    };

    struct RdpIntent
    {
        QString userName;
        QString host;
        QString client;
        int port = 3389;
        RdpController::Launch launch;
    };

    void setupUi();
    QWidget *createSidebar();
    QWidget *createConversationArea();
    QWidget *createEmptyArea();
    void updateChatList();
    void updateChatHeader();
    void updateConnectionUi();
    void updateReplyBanner();
    void updateComposerState();
    void toggleChatSearch();
    void showChatSearch();
    void hideChatSearch();
    bool chatMatchesFilter(const Chat &chat) const;
    void openNewChatDialog(const QVector<UserSummary> &sourceUsers);
    void openNewChatDialog();

    void selectChat(const QString &chatId);
    void loadOlderMessages();
    void renderMessages(bool scrollToBottom = false, bool preserveScroll = false);
    QWidget *createMessageBubble(const Message &message, bool pending,
                                 const PendingMessage *pendingMessage,
                                 bool isLastOwn);
    void showReplyFor(const Message &message);
    void copyMessageText(const QString &text);
    void sendComposerText();

    // Задания: контекстное меню, форма, карточка, события и уведомления.
    bool canCreateTasks() const;
    bool isAdmin() const;
    void addTaskActionsToMenu(QMenu *menu, const QString &chatId,
                              const QString &assigneeId,
                              const QString &sourceMessageId,
                              const QString &assigneeName);
    void startTaskCreationForMessage(const Message &message);
    void startTaskCreationForUser(const QString &userId,
                                  const QString &userName);
    void startTaskDialog(const QString &chatId, const QString &sourceMessageId,
                         const QString &assigneeId,
                         const QString &assigneeName);
    QWidget *createTaskCard(const Message &message, bool pending);
    Task taskForMessage(const Message &message) const;
    void handleTasksReceived(const QString &role, const QVector<Task> &tasks,
                             bool hasMore, const QString &nextCursor);
    void handleTaskCreated(const QString &requestId, const Task &task,
                           const Message &card, qint64 seq);
    void handleTaskUpdated(const Task &task);
    void applyTaskCreated(const QJsonObject &data, qint64 seq);
    void applyTaskUpdated(const QJsonObject &data);
    void applyTaskStatusChanged(const QJsonObject &data, qint64 seq);
    void applyTaskCancelled(const QJsonObject &data, qint64 seq);
    void mergeTask(const Task &task);
    void updateTaskCardMessages(const Task &task);
    void updateTaskBadge();
    void showTaskNotice(const QString &title, const QString &text,
                        bool urgent);
    void notifyTask(const QString &key, const QString &title,
                    const QString &text, bool urgent);
    void scheduleTaskBadgeRefresh();

    // RDP: только admin, только после GET support и POST rdp-audit.
    void showMembersMenu();
    void requestRdp(const QString &userId, const QString &userName);
    void handleSupportInfoReceived(const QString &userId,
                                   const QJsonObject &info);
    void handleRdpAuditRecorded(const QString &userId,
                                const QJsonObject &entry);
    void addRdpActionToMenu(QMenu *menu, const QString &userId,
                            const QString &userName);
    QString userDisplayName(const QString &userId) const;
    QString directPeerId(const Chat &chat) const;

    // Файлы: выбор, SHA-256, чанкованная загрузка, отмена, превью.
    void attachFiles(const QStringList &paths);
    void pickFiles();
    void startUploadForTask(const QString &localId);
    void startQueuedUploads();
    int activeUploadSlots() const;
    void uploadNextChunk(const QString &localId);
    void cancelUploadTask(const QString &localId);
    void retryUploadTask(const QString &localId);
    void removeUploadTask(const QString &localId);
    void updateAttachmentBar();
    UploadTask *findUpload(const QString &localId);
    const UploadTask *findUpload(const QString &localId) const;
    int uploadingCount(const QString &chatId) const;
    int readyAttachmentCount(const QString &chatId) const;
    QVector<Attachment> readyAttachments(const QString &chatId) const;
    void clearReadyAttachments(const QString &chatId);
    void requestThumbnail(const Attachment &attachment);
    void downloadAttachment(const Attachment &attachment, bool saveAs);
    QWidget *createAttachmentWidget(const Attachment &attachment,
                                    QWidget *parent);
    QString savedIdForMessage(const QString &messageId) const;
    void saveMessageToFavorites(const Message &message);
    void saveAttachmentToFavorites(const Attachment &attachment);
    void unsaveItem(const QString &savedId);

    void updateSavedNotice();
    void ensureSavedItemsRequested();
    void mergeSavedItems(const QVector<SavedItem> &items);

    void requestChats();
    void requestUsers();
    void requestSync();
    void saveSyncState();

    void handleChatsReceived(const QVector<Chat> &chats, bool hasMore,
                             const QString &nextCursor);
    void handleChatCreated(const Chat &chat);
    void handleMessagesReceived(const QString &chatId, const QString &beforeId,
                                const QVector<Message> &messages, bool hasMore);
    void handleMessageSent(const QString &chatId, const Message &message,
                           const QString &clientMsgId);
    void handleChatRead(const QString &chatId, qint64 lastReadSeq);
    void handleChatPinned(const QString &chatId, qint64 pinnedAtMs, int position);
    void handleChatUnpinned(const QString &chatId);
    void handleUsersReceived(const QVector<UserSummary> &users, bool hasMore);
    void handleSyncReceived(const SyncResult &result);
    void handleSendMessageFailed(const QString &chatId,
                                 const QString &clientMsgId,
                                 const QString &message, bool retryable);
    void handleRequestFailed(const QString &operation, const QString &message,
                             const QString &code, int httpStatus);
    void handleUnauthorized(const QString &operation);

    void handleUploadStarted(const QString &localId,
                             const UploadSession &session);
    void handleUploadChunkAccepted(const QString &localId,
                                   const QString &uploadId,
                                   qint64 receivedBytes);
    void handleUploadCompleted(const QString &localId,
                               const UploadSession &session,
                               const Attachment &attachment);
    void handleUploadFailed(const QString &localId, const QString &uploadId,
                            const QString &message, const QString &code,
                            bool retryable);
    void handleUploadCanceled(const QString &localId, const QString &uploadId);
    void handleDownloadProgress(const QString &localId,
                                const QString &attachmentId,
                                qint64 receivedBytes, qint64 totalBytes);
    void handleDownloadFinished(const QString &localId,
                                const QString &attachmentId,
                                const QString &destinationPath);
    void handleDownloadFailed(const QString &localId,
                              const QString &attachmentId,
                              const QString &message, const QString &code);
    void handleDownloadCanceled(const QString &localId,
                                const QString &attachmentId);
    void handleThumbnailFetched(const QString &localId,
                                const QString &attachmentId,
                                const QByteArray &data, const QString &mime);
    void handleThumbnailFailed(const QString &localId,
                               const QString &attachmentId,
                               const QString &message);
    void handleSavedItemsReceived(const QVector<SavedItem> &items, bool hasMore,
                                  const QString &nextCursor,
                                  const QString &retentionNotice);
    void handleMessageSaved(const QString &messageId,
                            const QVector<SavedItem> &items);
    void handleFileSaved(const QString &attachmentId, const SavedItem &item);
    void handleSavedRemoved(const QString &savedId);

    void handleWsStateChanged(WsClient::State state);
    void handleWsHello(qint64 serverSeq, const QString &serverEpoch,
                       const QString &serverTime);
    void handleWsEvent(const QString &eventType, qint64 seq,
                       const QJsonObject &data, const QString &ts);
    void handleWsAuthFailure(const QString &reason, bool revoked);

    void applyEvent(const EventEnvelope &event, bool fromSync);
    void applyMessageCreated(const QJsonObject &data);
    void applyMessageUpdated(const QJsonObject &data);
    void applyMessageDeleted(const QJsonObject &data);
    void applyHistoryPruned(const QJsonObject &data);
    void applyAttachmentDeleted(const QJsonObject &data);
    void applyChatCreated(const QJsonObject &data);
    void applyChatUpdated(const QJsonObject &data);
    void applyChatMemberChanged(const QJsonObject &data, bool added);
    void applyChatPinned(const QJsonObject &data, bool pinned);
    void applyReadUpdated(const QJsonObject &data);
    void recoverFromSnapshotRequired();

    void queueMessage(const QString &text, const QString &replyToId,
                      const QStringList &attachmentIds = QStringList(),
                      const QVector<Attachment> &attachments = {});
    void attemptSend(const QString &clientMsgId);
    void processOutbox();
    void removePendingMessage(const QString &clientMsgId);
    void retryPendingMessage(const QString &clientMsgId);
    void deletePendingMessage(const QString &clientMsgId);

    void scheduleMarkRead(const QString &chatId, qint64 seq);
    void flushMarkRead();
    void markReadLocally(const QString &chatId, qint64 seq);
    bool isChatVisible(const QString &chatId) const;

    Chat *findChat(const QString &chatId);
    const Chat *findChat(const QString &chatId) const;
    int chatIndex(const QString &chatId) const;
    Chat &ensureChat(const QString &chatId);
    void upsertChat(const Chat &chat, bool mergeLocalState);
    void removeChat(const QString &chatId);
    Message *findMessage(const QString &chatId, const QString &messageId);
    const Message *findMessage(const QString &chatId,
                               const QString &messageId) const;
    void upsertMessage(const Message &message);
    qint64 latestSeq(const QString &chatId) const;
    const PendingMessage *lastPendingForChat(const QString &chatId) const;

    QString chatTitle(const Chat &chat) const;
    QString chatSubtitle(const Chat &chat) const;
    QString chatPreview(const Chat &chat) const;
    QString senderName(const QString &userId) const;
    QString formatListTime(qint64 timestampMs) const;
    QString formatMessageTime(qint64 timestampMs) const;
    QString messagePreviewText(const Message &message, int maxLength) const;
    QString readStateFor(const Chat &chat, const Message &message) const;
    QString participantsText(int count) const;
    void showStatus(const QString &message, int timeoutMs);

    ApiClient *m_api = nullptr;
    Cache *m_cache = nullptr;
    WsClient *m_ws = nullptr;

    bool m_active = false;
    bool m_logoutRequested = false;
    bool m_syncInFlight = false;
    bool m_snapshotRequired = false;
    bool m_newChatDialogPending = false;
    bool m_usersRequested = false;

    QString m_currentUserId;
    QString m_currentDisplayName;
    QString m_currentRole;
    QString m_currentChatId;
    QString m_replyToId;
    QString m_replyChatId;
    QString m_replySender;
    QString m_replyText;
    QString m_pendingTaskAssigneeId;
    QString m_pendingTaskAssigneeName;

    QVector<Chat> m_chats;
    QHash<QString, QVector<Message>> m_messages;
    QHash<QString, bool> m_hasMoreBefore;
    QHash<QString, UserSummary> m_users;
    QHash<QString, Task> m_tasks;
    QHash<QString, RdpIntent> m_rdpIntents;
    QSet<QString> m_taskNotifySeen;
    QHash<QString, qint64> m_lastTaskNotifyMs;
    QVector<PendingMessage> m_outbox;
    QSet<QString> m_inFlight;
    QHash<QString, qint64> m_pendingRead;
    SyncState m_syncState;

    QVector<UploadTask> m_uploads;
    QHash<QString, QPixmap> m_thumbnails;
    QSet<QString> m_thumbnailRequests;
    QHash<QString, int> m_downloadPercents;
    QHash<QString, QString> m_savedIdByMessage;
    QHash<QString, QString> m_savedIdByAttachment;
    QString m_retentionNotice;
    bool m_savedItemsRequested = false;
    bool m_openSavedAfterChats = false;

    QListWidget *m_chatList = nullptr;
    QLabel *m_emptyChatsLabel = nullptr;
    QLineEdit *m_chatSearchEdit = nullptr;
    QPushButton *m_searchButton = nullptr;
    QPushButton *m_refreshButton = nullptr;
    QPushButton *m_newChatButton = nullptr;
    QPushButton *m_savedButton = nullptr;
    QStackedWidget *m_contentStack = nullptr;
    QWidget *m_emptyPage = nullptr;
    QWidget *m_conversationPage = nullptr;
    QLabel *m_chatTitle = nullptr;
    QLabel *m_chatSubtitle = nullptr;
    QLabel *m_connectionLabel = nullptr;
    QPushButton *m_membersButton = nullptr;
    QLabel *m_savedNotice = nullptr;
    QWidget *m_savedNoticeRow = nullptr;
    QWidget *m_taskNoticeRow = nullptr;
    QLabel *m_taskNoticeLabel = nullptr;
    QPushButton *m_pinButton = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QWidget *m_messagesWidget = nullptr;
    QVBoxLayout *m_messagesLayout = nullptr;
    QTextEdit *m_composer = nullptr;
    QPushButton *m_sendButton = nullptr;
    QPushButton *m_attachButton = nullptr;
    QWidget *m_attachmentBar = nullptr;
    QVBoxLayout *m_attachmentLayout = nullptr;
    QWidget *m_replyBanner = nullptr;
    QLabel *m_replyLabel = nullptr;
    QTimer *m_retryTimer = nullptr;
    QTimer *m_readTimer = nullptr;
    QTimer *m_taskNoticeTimer = nullptr;
    QTimer *m_taskBadgeTimer = nullptr;
    int m_taskBadgeCount = 0;
};

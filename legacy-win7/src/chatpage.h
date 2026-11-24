#ifndef CHATPAGE_H
#define CHATPAGE_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QWidget>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class QEvent;
class QPoint;
class QResizeEvent;
class QShowEvent;

class ApiClient;

// Chat workspace: pinned/unread chat list, message feed, composer, attachments,
// «Избранное» save actions, task creation from context and admin RDP menu.
// All network operations are asynchronous; the page never blocks the UI thread.
class ChatPage : public QWidget
{
    Q_OBJECT

public:
    explicit ChatPage(ApiClient *api, QWidget *parent = nullptr);

    void start();
    void stop();
    void setCurrentUser(const QJsonObject &user);
    void setUsers(const QJsonArray &users);

    void refreshChats();
    void reloadCurrentChat();
    void openChat(const QString &chatId);
    QString currentChatId() const;
    QString chatTitle(const QString &chatId) const;
    int unreadTotal() const;

    // Called by MainWindow for WS events and REST /sync events.
    void handleWsEvent(const QString &eventType, const QJsonObject &data,
                       qint64 seq);
    void handleWsHello(qint64 serverSeq, const QString &serverEpoch,
                       const QString &serverTime);

signals:
    void unreadCountChanged(int unread);
    void notificationRequested(const QString &title, const QString &text,
                               bool urgent);
    void tasksPageRequested();
    void savedPageRequested();
    void taskOpenRequested(const QString &taskId);
    void tasksChanged();
    void statusMessage(const QString &message, int timeoutMs);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    struct PendingAttachment
    {
        QString localId;
        QString path;
        QString filename;
        QString mime;
        QString sha256;
        QString uploadId;
        QString attachmentId;
        qint64 size = 0;
        qint64 received = 0;
        qint64 chunkSize = 4 * 1024 * 1024;
        bool completed = false;
        bool completing = false;
        bool chunkInFlight = false;
        QWidget *row = nullptr;
        QLabel *statusLabel = nullptr;
        QProgressBar *progressBar = nullptr;
        QPushButton *cancelButton = nullptr;
    };

    void setupUi();
    QWidget *createSidebar();
    QWidget *createChatPanel();

    QJsonObject chatById(const QString &chatId) const;
    QJsonObject currentChat() const;
    int chatUnread(const QJsonObject &chat) const;
    bool isChatActive(const QString &chatId) const;
    void sortChats();
    void rebuildChatList();
    void rebuildChatItem(QListWidgetItem *item, const QJsonObject &chat);
    void updateChatHeader();
    void updatePinButton();
    void updateUnread();
    void mergeUsersFromChat(const QJsonObject &chat);
    QString userDisplayName(const QString &userId) const;

    void selectChat(const QString &chatId);
    void loadMessages(bool older);
    void clearFeed();
    void rebuildFeed(bool scrollToBottom, bool keepScroll);
    QWidget *createMessageWidget(const QJsonObject &message);
    void appendTaskCard(QWidget *bubble, const QJsonObject &task);
    void updateMessageInCurrent(const QJsonObject &message);
    void updateChatPreview(const QString &chatId, const QJsonObject &message,
                           bool incrementUnread);
    void markCurrentChatRead();

    void showChatMenu(const QPoint &globalPosition);
    void showMessageMenu(const QJsonObject &message, const QPoint &globalPosition);
    void showMembers();
    void showUserDirectory();
    void showTaskForMessage(const QJsonObject &message);
    void showTaskForUser(const QString &userId);
    void openTaskDialog(const QString &chatId, const QString &sourceMessageId,
                        const QString &assigneeId);
    void showRdpDialog(const QString &userId, const QJsonObject &supportInfo);
    void saveMessageToFavorites(const QJsonObject &message);
    void saveAttachmentToFavorites(const QJsonObject &attachment);
    void downloadAttachment(const QJsonObject &attachment);

    void sendCurrentMessage();
    void attachFiles();
    void addPendingFile(const QString &path);
    void updateAttachmentRow(int index);
    void updateSendState();
    void clearCompletedAttachments();
    void startNextUploadChunk(int index);
    void removePendingAttachment(int index, bool cancelRemote);
    int pendingIndex(const QString &localId) const;

    void handleChatsReceived(const QJsonArray &chats);
    void handleChatsFailed(const QString &message);
    void handleMessagesReceived(const QString &chatId, const QString &beforeId,
                                const QJsonArray &messages, bool hasMore);
    void handleMessagesFailed(const QString &chatId, const QString &message);
    void handleMessageSent(const QString &chatId, const QJsonObject &message,
                           const QString &clientMsgId);
    void handleSendFailed(const QString &chatId, const QString &clientMsgId,
                          const QString &message);
    void handleSyncReceived(const QJsonArray &events, qint64 nextSeq,
                            bool hasMore, const QString &serverEpoch);
    void handleTaskCreated(const QString &requestId, const QJsonObject &task,
                           const QJsonObject &card);
    void notifyIncoming(const QJsonObject &chat, const QJsonObject &message);

    ApiClient *m_api;
    QJsonObject m_self;
    QString m_selfId;
    QHash<QString, QJsonObject> m_users;
    QList<QJsonObject> m_chats;
    QString m_currentChatId;
    QList<QJsonObject> m_messages;
    QString m_oldestMessageId;
    bool m_loadingMore;
    bool m_hasMoreMessages;
    bool m_sending;
    qint64 m_lastWsSeq;
    QString m_serverEpoch;
    QString m_pendingOpenChatId;
    QHash<QString, QString> m_pendingTaskUsers;
    QSet<QString> m_pendingChatUsers;
    QSet<QString> m_notifiedTaskIds;
    QHash<QString, QJsonObject> m_taskCache;
    QSet<QString> m_taskFetchPending;

    QListWidget *m_chatList;
    QLabel *m_chatTitle;
    QLabel *m_chatDetails;
    QPushButton *m_pinButton;
    QPushButton *m_membersButton;
    QPushButton *m_loadOlderButton;
    QScrollArea *m_feedScroll;
    QWidget *m_feed;
    QVBoxLayout *m_feedLayout;
    QPlainTextEdit *m_composer;
    QPushButton *m_attachButton;
    QPushButton *m_sendButton;
    QWidget *m_attachmentBar;
    QVBoxLayout *m_attachmentLayout;
    QLabel *m_uploadHint;

    QList<PendingAttachment> m_pendingAttachments;
};

#endif // CHATPAGE_H

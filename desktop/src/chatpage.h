#pragma once

#include "models.h"
#include "wsclient.h"

#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

class QLabel;
class QListWidget;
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

    bool isActive() const;
    QString currentChatId() const;

signals:
    void logoutRequested(const QString &reason);
    void statusMessage(const QString &message, int timeoutMs);
    void connectionStateChanged(const QString &text);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void setupUi();
    QWidget *createSidebar();
    QWidget *createConversationArea();
    QWidget *createEmptyArea();
    void updateChatList();
    void updateChatHeader();
    void updateConnectionUi();
    void updateReplyBanner();
    void updateComposerState();

    void selectChat(const QString &chatId);
    void loadOlderMessages();
    void renderMessages(bool scrollToBottom = false, bool preserveScroll = false);
    QWidget *createMessageBubble(const Message &message, bool pending,
                                 const PendingMessage *pendingMessage,
                                 bool isLastOwn);
    void showReplyFor(const Message &message);
    void copyMessageText(const QString &text);
    void sendComposerText();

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
    void applyChatCreated(const QJsonObject &data);
    void applyChatUpdated(const QJsonObject &data);
    void applyChatMemberChanged(const QJsonObject &data, bool added);
    void applyChatPinned(const QJsonObject &data, bool pinned);
    void applyReadUpdated(const QJsonObject &data);
    void recoverFromSnapshotRequired();

    void queueMessage(const QString &text, const QString &replyToId);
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
    bool m_openNewChatAfterUsers = false;
    bool m_usersRequested = false;

    QString m_currentUserId;
    QString m_currentDisplayName;
    QString m_currentChatId;
    QString m_replyToId;
    QString m_replyChatId;
    QString m_replySender;
    QString m_replyText;

    QVector<Chat> m_chats;
    QHash<QString, QVector<Message>> m_messages;
    QHash<QString, bool> m_hasMoreBefore;
    QHash<QString, UserSummary> m_users;
    QVector<PendingMessage> m_outbox;
    QSet<QString> m_inFlight;
    QHash<QString, qint64> m_pendingRead;
    SyncState m_syncState;

    QListWidget *m_chatList = nullptr;
    QLabel *m_emptyChatsLabel = nullptr;
    QPushButton *m_newChatButton = nullptr;
    QStackedWidget *m_contentStack = nullptr;
    QWidget *m_emptyPage = nullptr;
    QWidget *m_conversationPage = nullptr;
    QLabel *m_chatTitle = nullptr;
    QLabel *m_chatSubtitle = nullptr;
    QLabel *m_connectionLabel = nullptr;
    QPushButton *m_pinButton = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QWidget *m_messagesWidget = nullptr;
    QVBoxLayout *m_messagesLayout = nullptr;
    QTextEdit *m_composer = nullptr;
    QPushButton *m_sendButton = nullptr;
    QWidget *m_replyBanner = nullptr;
    QLabel *m_replyLabel = nullptr;
    QTimer *m_retryTimer = nullptr;
    QTimer *m_readTimer = nullptr;
};

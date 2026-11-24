#pragma once

#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QVector>
#include <QtGlobal>

// Разбор ISO-8601 из протокола в миллисекунды UTC. 0 — дата отсутствует.
qint64 parseIsoTimestamp(const QString &text);

struct UserSummary
{
    QString id;
    QString username;
    QString fullName;
    QString position;
    QString role;
    QString status;

    bool isValid() const { return !id.isEmpty(); }
    QString displayName() const;

    static UserSummary fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct ChatMember
{
    QString userId;
    QString role;
    qint64 lastReadSeq = 0;
    UserSummary user;

    static ChatMember fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct Message
{
    QString id;
    QString chatId;
    qint64 seq = 0;
    QString senderId;
    QString type = QStringLiteral("text");
    QString text;
    QString replyToId;
    QString clientMsgId;
    qint64 createdAtMs = 0;
    qint64 editedAtMs = 0;
    qint64 deletedAtMs = 0;
    int attachmentCount = 0;

    bool isDeleted() const { return deletedAtMs > 0; }
    bool isPending() const { return seq <= 0; }

    static Message fromJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct Chat
{
    QString id;
    QString type;
    QString title;
    QString ownerId;
    QVector<ChatMember> members;
    Message lastMessage;
    bool hasLastMessage = false;
    qint64 lastMessageAtMs = 0;
    int unreadCount = 0;
    qint64 lastReadSeq = 0;
    bool pinned = false;
    qint64 pinnedAtMs = 0;
    qint64 createdAtMs = 0;
    qint64 updatedAtMs = 0;

    bool isValid() const { return !id.isEmpty(); }
    QString displayTitle(const QString &currentUserId) const;
    const ChatMember *memberFor(const QString &userId) const;
    qint64 sortTimestamp() const;

    static Chat fromJson(const QJsonObject &object);
    // Событие chat.created/chat.updated содержит неполный EventChat.
    static Chat fromEventJson(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct SyncState
{
    QString serverEpoch;
    qint64 lastSeq = 0;
};

struct EventEnvelope
{
    qint64 seq = 0;
    QString type;
    QString ts;
    QJsonObject data;

    static EventEnvelope fromJson(const QJsonObject &object);
};

struct SyncResult
{
    QVector<EventEnvelope> events;
    qint64 nextSeq = 0;
    bool hasMore = false;
    QString serverEpoch;
    qint64 snapshotSeq = 0;
    QString serverTime;
};

// Сообщение, ожидающее отправки. Outbox живёт в памяти процесса.
struct PendingMessage
{
    QString clientMsgId;
    QString chatId;
    QString text;
    QString replyToId;
    qint64 createdAtMs = 0;
    int attempts = 0;
    qint64 nextAttemptMs = 0;
    bool permanentFailure = false;
    QString lastError;
};

Q_DECLARE_METATYPE(UserSummary)
Q_DECLARE_METATYPE(Message)
Q_DECLARE_METATYPE(Chat)
Q_DECLARE_METATYPE(SyncResult)

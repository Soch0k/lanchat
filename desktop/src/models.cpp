#include "models.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>

namespace {

qint64 int64Value(const QJsonValue &value)
{
    return static_cast<qint64>(value.toDouble());
}

QString stringValue(const QJsonValue &value)
{
    return value.isString() ? value.toString() : QString();
}

} // namespace

qint64 parseIsoTimestamp(const QString &text)
{
    if (text.trimmed().isEmpty()) {
        return 0;
    }

    QDateTime dateTime = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!dateTime.isValid()) {
        dateTime = QDateTime::fromString(text, Qt::ISODate);
    }
    if (!dateTime.isValid()) {
        return 0;
    }
    return dateTime.toMSecsSinceEpoch();
}

QString UserSummary::displayName() const
{
    const QString trimmedName = fullName.trimmed();
    if (!trimmedName.isEmpty()) {
        return trimmedName;
    }
    const QString trimmedUsername = username.trimmed();
    if (!trimmedUsername.isEmpty()) {
        return trimmedUsername;
    }
    return QStringLiteral("Пользователь");
}

UserSummary UserSummary::fromJson(const QJsonObject &object)
{
    UserSummary user;
    user.id = stringValue(object.value(QStringLiteral("id")));
    user.username = stringValue(object.value(QStringLiteral("username")));
    user.fullName = stringValue(object.value(QStringLiteral("full_name")));
    user.position = stringValue(object.value(QStringLiteral("position")));
    user.role = stringValue(object.value(QStringLiteral("role")));
    user.status = stringValue(object.value(QStringLiteral("status")));
    return user;
}

QJsonObject UserSummary::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("username"), username);
    object.insert(QStringLiteral("full_name"), fullName);
    object.insert(QStringLiteral("position"), position);
    object.insert(QStringLiteral("role"), role);
    object.insert(QStringLiteral("status"), status);
    return object;
}

ChatMember ChatMember::fromJson(const QJsonObject &object)
{
    ChatMember member;
    member.userId = stringValue(object.value(QStringLiteral("user_id")));
    member.role = stringValue(object.value(QStringLiteral("role")));
    member.lastReadSeq =
        int64Value(object.value(QStringLiteral("last_read_seq")));
    if (object.value(QStringLiteral("user")).isObject()) {
        member.user = UserSummary::fromJson(
            object.value(QStringLiteral("user")).toObject());
    }
    return member;
}

QJsonObject ChatMember::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("user_id"), userId);
    object.insert(QStringLiteral("role"), role);
    object.insert(QStringLiteral("last_read_seq"),
                  static_cast<double>(lastReadSeq));
    if (user.isValid()) {
        object.insert(QStringLiteral("user"), user.toJson());
    }
    return object;
}

Message Message::fromJson(const QJsonObject &object)
{
    Message message;
    message.id = stringValue(object.value(QStringLiteral("id")));
    message.chatId = stringValue(object.value(QStringLiteral("chat_id")));
    message.seq = int64Value(object.value(QStringLiteral("seq")));
    message.senderId = stringValue(object.value(QStringLiteral("sender_id")));
    message.type = stringValue(object.value(QStringLiteral("type")));
    if (message.type.isEmpty()) {
        message.type = QStringLiteral("text");
    }
    message.text = stringValue(object.value(QStringLiteral("text")));
    message.replyToId = stringValue(object.value(QStringLiteral("reply_to_id")));
    message.clientMsgId =
        stringValue(object.value(QStringLiteral("client_msg_id")));
    message.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (message.createdAtMs == 0) {
        message.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    message.editedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("edited_at"))));
    if (message.editedAtMs == 0) {
        message.editedAtMs = int64Value(
            object.value(QStringLiteral("edited_at_ms")));
    }
    message.deletedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("deleted_at"))));
    if (message.deletedAtMs == 0) {
        message.deletedAtMs = int64Value(
            object.value(QStringLiteral("deleted_at_ms")));
    }

    const QJsonValue attachments = object.value(QStringLiteral("attachments"));
    if (attachments.isArray()) {
        message.attachmentCount = attachments.toArray().size();
    }
    return message;
}

QJsonObject Message::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("chat_id"), chatId);
    object.insert(QStringLiteral("seq"), static_cast<double>(seq));
    object.insert(QStringLiteral("sender_id"), senderId);
    object.insert(QStringLiteral("type"), type);
    object.insert(QStringLiteral("text"), text);
    object.insert(QStringLiteral("reply_to_id"), replyToId);
    object.insert(QStringLiteral("client_msg_id"), clientMsgId);
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("edited_at_ms"),
                  static_cast<double>(editedAtMs));
    object.insert(QStringLiteral("deleted_at_ms"),
                  static_cast<double>(deletedAtMs));
    object.insert(QStringLiteral("attachment_count"), attachmentCount);
    return object;
}

Chat Chat::fromJson(const QJsonObject &object)
{
    Chat chat;
    chat.id = stringValue(object.value(QStringLiteral("id")));
    chat.type = stringValue(object.value(QStringLiteral("type")));
    chat.title = stringValue(object.value(QStringLiteral("title")));
    chat.ownerId = stringValue(object.value(QStringLiteral("owner_id")));
    chat.unreadCount = object.value(QStringLiteral("unread_count")).toInt();
    chat.lastReadSeq =
        int64Value(object.value(QStringLiteral("last_read_seq")));
    chat.pinned = object.value(QStringLiteral("pinned")).toBool();
    chat.pinnedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("pinned_at"))));
    if (chat.pinnedAtMs == 0) {
        chat.pinnedAtMs = int64Value(
            object.value(QStringLiteral("pinned_at_ms")));
    }
    chat.lastMessageAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_message_at"))));
    if (chat.lastMessageAtMs == 0) {
        chat.lastMessageAtMs = int64Value(
            object.value(QStringLiteral("last_message_at_ms")));
    }
    chat.createdAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("created_at"))));
    if (chat.createdAtMs == 0) {
        chat.createdAtMs = int64Value(
            object.value(QStringLiteral("created_at_ms")));
    }
    chat.updatedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("updated_at"))));
    if (chat.updatedAtMs == 0) {
        chat.updatedAtMs = int64Value(
            object.value(QStringLiteral("updated_at_ms")));
    }

    const QJsonValue members = object.value(QStringLiteral("members"));
    if (members.isArray()) {
        const QJsonArray memberArray = members.toArray();
        chat.members.reserve(memberArray.size());
        for (const QJsonValue &value : memberArray) {
            if (value.isObject()) {
                chat.members.append(ChatMember::fromJson(value.toObject()));
            }
        }
    }

    const QJsonValue lastMessage = object.value(QStringLiteral("last_message"));
    if (lastMessage.isObject()) {
        chat.lastMessage = Message::fromJson(lastMessage.toObject());
        chat.hasLastMessage = true;
        if (chat.lastMessageAtMs == 0) {
            chat.lastMessageAtMs = chat.lastMessage.createdAtMs;
        }
    }
    return chat;
}

Chat Chat::fromEventJson(const QJsonObject &object)
{
    Chat chat;
    chat.id = stringValue(object.value(QStringLiteral("id")));
    chat.type = stringValue(object.value(QStringLiteral("type")));
    chat.title = stringValue(object.value(QStringLiteral("title")));
    chat.ownerId = stringValue(object.value(QStringLiteral("owner_id")));
    chat.pinned = object.value(QStringLiteral("pinned")).toBool();
    chat.lastMessageAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("last_message_at"))));
    chat.updatedAtMs = parseIsoTimestamp(
        stringValue(object.value(QStringLiteral("updated_at"))));

    const QJsonValue members = object.value(QStringLiteral("members"));
    if (members.isArray()) {
        const QJsonArray memberArray = members.toArray();
        chat.members.reserve(memberArray.size());
        for (const QJsonValue &value : memberArray) {
            if (value.isObject()) {
                chat.members.append(ChatMember::fromJson(value.toObject()));
            }
        }
    }
    return chat;
}

QJsonObject Chat::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("type"), type);
    object.insert(QStringLiteral("title"), title);
    object.insert(QStringLiteral("owner_id"), ownerId);

    QJsonArray memberArray;
    for (const ChatMember &member : members) {
        memberArray.append(member.toJson());
    }
    object.insert(QStringLiteral("members"), memberArray);
    if (hasLastMessage) {
        object.insert(QStringLiteral("last_message"), lastMessage.toJson());
    }
    object.insert(QStringLiteral("last_message_at_ms"),
                  static_cast<double>(lastMessageAtMs));
    object.insert(QStringLiteral("unread_count"), unreadCount);
    object.insert(QStringLiteral("last_read_seq"),
                  static_cast<double>(lastReadSeq));
    object.insert(QStringLiteral("pinned"), pinned);
    object.insert(QStringLiteral("pinned_at_ms"),
                  static_cast<double>(pinnedAtMs));
    object.insert(QStringLiteral("created_at_ms"),
                  static_cast<double>(createdAtMs));
    object.insert(QStringLiteral("updated_at_ms"),
                  static_cast<double>(updatedAtMs));
    return object;
}

QString Chat::displayTitle(const QString &currentUserId) const
{
    if (type == QStringLiteral("saved")) {
        return QStringLiteral("Избранное");
    }

    const QString trimmedTitle = title.trimmed();
    if (!trimmedTitle.isEmpty()) {
        return trimmedTitle;
    }

    if (type == QStringLiteral("direct")) {
        for (const ChatMember &member : members) {
            if (member.userId != currentUserId && member.user.isValid()) {
                return member.user.displayName();
            }
        }
        return QStringLiteral("Личный чат");
    }

    if (type == QStringLiteral("group")) {
        return QStringLiteral("Группа (%1)").arg(members.size());
    }
    return QStringLiteral("Чат");
}

const ChatMember *Chat::memberFor(const QString &userId) const
{
    for (const ChatMember &member : members) {
        if (member.userId == userId) {
            return &member;
        }
    }
    return nullptr;
}

qint64 Chat::sortTimestamp() const
{
    return qMax(lastMessageAtMs, updatedAtMs);
}

EventEnvelope EventEnvelope::fromJson(const QJsonObject &object)
{
    EventEnvelope event;
    event.seq = int64Value(object.value(QStringLiteral("seq")));
    event.type = stringValue(object.value(QStringLiteral("type")));
    event.ts = stringValue(object.value(QStringLiteral("ts")));
    event.data = object.value(QStringLiteral("data")).toObject();
    return event;
}

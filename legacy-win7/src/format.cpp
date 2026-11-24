#include "format.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <QStringList>

namespace {

QDateTime parseIso(const QString &value)
{
    QDateTime dateTime = QDateTime::fromString(value, Qt::ISODateWithMs);
    if (!dateTime.isValid())
        dateTime = QDateTime::fromString(value, Qt::ISODate);
    if (dateTime.isValid())
        return dateTime;

    // Qt 5 parsers are not equally tolerant of microsecond fractions. Keep
    // the first three fractional digits and retry.
    QString normalized = value;
    const int dot = normalized.indexOf(QLatin1Char('.'));
    if (dot >= 0) {
        int end = dot + 1;
        while (end < normalized.size()
               && normalized.at(end).isDigit()) {
            ++end;
        }
        if (end - dot - 1 > 3)
            normalized.remove(dot + 4, end - dot - 4);
        dateTime = QDateTime::fromString(normalized, Qt::ISODateWithMs);
        if (!dateTime.isValid())
            dateTime = QDateTime::fromString(normalized, Qt::ISODate);
    }
    return dateTime;
}

} // namespace

namespace Format {

qint64 int64Value(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (value.isString())
        return value.toString().toLongLong();
    return static_cast<qint64>(value.toDouble());
}

QString userDisplayName(const QJsonObject &user)
{
    QString name = user.value(QStringLiteral("full_name")).toString().trimmed();
    if (name.isEmpty())
        name = user.value(QStringLiteral("username")).toString().trimmed();
    if (name.isEmpty())
        name = QStringLiteral("Сотрудник");
    return name;
}

QString userLogin(const QJsonObject &user)
{
    return user.value(QStringLiteral("username")).toString().trimmed();
}

QString userName(const QString &userId,
                 const QHash<QString, QJsonObject> &users)
{
    if (userId.isEmpty())
        return QStringLiteral("Сотрудник");
    const auto it = users.constFind(userId);
    if (it == users.constEnd())
        return QStringLiteral("Сотрудник");
    return userDisplayName(it.value());
}

QString memberName(const QJsonObject &member,
                   const QHash<QString, QJsonObject> &users)
{
    const QJsonObject user = member.value(QStringLiteral("user")).toObject();
    if (!user.isEmpty())
        return userDisplayName(user);
    return userName(member.value(QStringLiteral("user_id")).toString(), users);
}

QString chatPeerId(const QJsonObject &chat, const QString &selfId)
{
    const QJsonArray members = chat.value(QStringLiteral("members")).toArray();
    for (const QJsonValue &value : members) {
        const QJsonObject member = value.toObject();
        const QString userId = member.value(QStringLiteral("user_id")).toString();
        if (!userId.isEmpty() && userId != selfId)
            return userId;
    }
    if (members.size() == 1) {
        const QString userId = members.first().toObject()
                .value(QStringLiteral("user_id")).toString();
        if (userId != selfId)
            return userId;
    }
    return QString();
}

QString chatTitle(const QJsonObject &chat, const QString &selfId,
                  const QHash<QString, QJsonObject> &users)
{
    QString title = chat.value(QStringLiteral("title")).toString().trimmed();
    if (title.isEmpty())
        title = chat.value(QStringLiteral("name")).toString().trimmed();
    if (!title.isEmpty())
        return title;

    const QString type = chat.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("saved"))
        return QStringLiteral("Избранное");

    if (type == QLatin1String("direct")) {
        const QJsonArray members = chat.value(QStringLiteral("members")).toArray();
        for (const QJsonValue &value : members) {
            const QJsonObject member = value.toObject();
            const QString userId = member.value(QStringLiteral("user_id")).toString();
            if (userId.isEmpty() || userId == selfId)
                continue;
            const QString name = memberName(member, users);
            if (!name.isEmpty() && name != QStringLiteral("Сотрудник"))
                return name;
            const auto it = users.constFind(userId);
            if (it != users.constEnd())
                return userDisplayName(it.value());
        }
        const QString peerId = chatPeerId(chat, selfId);
        if (!peerId.isEmpty())
            return userName(peerId, users);
        return QStringLiteral("Личный чат");
    }

    if (type == QLatin1String("group"))
        return QStringLiteral("Групповой чат");
    return QStringLiteral("Чат");
}

QString chatTypeLabel(const QString &type)
{
    if (type == QLatin1String("saved"))
        return QStringLiteral("Избранное");
    if (type == QLatin1String("group"))
        return QStringLiteral("Групповой чат");
    if (type == QLatin1String("direct"))
        return QStringLiteral("Личный чат");
    return QStringLiteral("Чат");
}

QString chatPreview(const QJsonObject &chat)
{
    const QJsonObject lastMessage =
            chat.value(QStringLiteral("last_message")).toObject();
    if (lastMessage.isEmpty())
        return QStringLiteral("Нет сообщений");
    return messagePreview(lastMessage);
}

QString messageSenderName(const QJsonObject &message, const QJsonObject &chat,
                          const QString &selfId,
                          const QHash<QString, QJsonObject> &users)
{
    const QString senderId =
            message.value(QStringLiteral("sender_id")).toString();
    if (senderId.isEmpty())
        return QStringLiteral("Система");
    if (senderId == selfId)
        return QStringLiteral("Вы");

    const QJsonArray members = chat.value(QStringLiteral("members")).toArray();
    for (const QJsonValue &value : members) {
        const QJsonObject member = value.toObject();
        if (member.value(QStringLiteral("user_id")).toString() != senderId)
            continue;
        const QString name = memberName(member, users);
        if (name != QStringLiteral("Сотрудник"))
            return name;
    }
    return userName(senderId, users);
}

QString messagePreview(const QJsonObject &message)
{
    if (messageIsDeleted(message))
        return QStringLiteral("Сообщение удалено");

    const QString type = message.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("task")) {
        const QJsonObject task = message.value(QStringLiteral("task")).toObject();
        QString title = task.value(QStringLiteral("title")).toString().trimmed();
        if (title.isEmpty())
            title = message.value(QStringLiteral("text")).toString().simplified();
        if (title.isEmpty())
            title = QStringLiteral("Задание");
        return QStringLiteral("Задание: %1").arg(title);
    }

    QString text = message.value(QStringLiteral("text")).toString().simplified();
    if (text.isEmpty()) {
        const QJsonArray attachments =
                message.value(QStringLiteral("attachments")).toArray();
        if (!attachments.isEmpty()) {
            const QJsonObject first = attachments.first().toObject();
            const QString name =
                    first.value(QStringLiteral("filename")).toString().trimmed();
            text = name.isEmpty() ? QStringLiteral("[файл]")
                                  : QStringLiteral("[файл] %1").arg(name);
        }
    }
    if (text.size() > 140)
        text = text.left(137) + QStringLiteral("...");
    return text;
}

QString messageTime(const QString &iso)
{
    const QDateTime dateTime = parseIso(iso);
    if (!dateTime.isValid())
        return QString();
    const QDateTime local = dateTime.toLocalTime();
    if (local.date() == QDate::currentDate())
        return local.toString(QStringLiteral("HH:mm"));
    return local.toString(QStringLiteral("dd.MM.yyyy HH:mm"));
}

QString dateTime(const QString &iso)
{
    const QDateTime dateTime = parseIso(iso);
    if (!dateTime.isValid())
        return iso;
    return dateTime.toLocalTime().toString(QStringLiteral("dd.MM.yyyy HH:mm"));
}

QString bytesLabel(qint64 bytes)
{
    if (bytes < 0)
        return QStringLiteral("—");
    if (bytes < 1024)
        return QStringLiteral("%1 Б").arg(bytes);
    const double kb = static_cast<double>(bytes) / 1024.0;
    if (kb < 1024.0)
        return QStringLiteral("%1 КБ").arg(kb, 0, 'f', kb < 10.0 ? 1 : 0);
    const double mb = kb / 1024.0;
    if (mb < 1024.0)
        return QStringLiteral("%1 МБ").arg(mb, 0, 'f', mb < 10.0 ? 1 : 0);
    const double gb = mb / 1024.0;
    return QStringLiteral("%1 ГБ").arg(gb, 0, 'f', 2);
}

QString attachmentName(const QJsonObject &attachment)
{
    const QString filename =
            attachment.value(QStringLiteral("filename")).toString().trimmed();
    return filename.isEmpty() ? QStringLiteral("Файл") : filename;
}

QString attachmentMeta(const QJsonObject &attachment)
{
    QStringList parts;
    const qint64 size = int64Value(attachment, QStringLiteral("size"));
    if (size > 0)
        parts.append(bytesLabel(size));
    const QString mime = attachment.value(QStringLiteral("mime")).toString();
    if (!mime.isEmpty())
        parts.append(mime);
    if (attachment.value(QStringLiteral("protected")).toBool())
        parts.append(QStringLiteral("защищён заданием"));
    return parts.join(QStringLiteral(" · "));
}

bool messageIsDeleted(const QJsonObject &message)
{
    return !message.value(QStringLiteral("deleted_at")).toString().isEmpty();
}

} // namespace Format

#ifndef FORMAT_H
#define FORMAT_H

#include <QHash>
#include <QJsonObject>
#include <QString>

// Small JSON/display helpers shared by the legacy UI pages.
namespace Format {

qint64 int64Value(const QJsonObject &object, const QString &key);
QString userDisplayName(const QJsonObject &user);
QString userLogin(const QJsonObject &user);
QString userName(const QString &userId,
                 const QHash<QString, QJsonObject> &users);
QString memberName(const QJsonObject &member,
                   const QHash<QString, QJsonObject> &users);

QString chatTitle(const QJsonObject &chat, const QString &selfId,
                  const QHash<QString, QJsonObject> &users);
QString chatTypeLabel(const QString &type);
QString chatPeerId(const QJsonObject &chat, const QString &selfId);
QString chatPreview(const QJsonObject &chat);

QString messageSenderName(const QJsonObject &message, const QJsonObject &chat,
                          const QString &selfId,
                          const QHash<QString, QJsonObject> &users);
QString messagePreview(const QJsonObject &message);
QString messageTime(const QString &iso);
QString dateTime(const QString &iso);
QString bytesLabel(qint64 bytes);
QString attachmentName(const QJsonObject &attachment);
QString attachmentMeta(const QJsonObject &attachment);
bool messageIsDeleted(const QJsonObject &message);

} // namespace Format

#endif // FORMAT_H

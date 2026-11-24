#include "chatutils.h"

#include <QSet>

#include <algorithm>

namespace ChatFilters {

bool chatMatchesSearch(const QString &title, const QString &preview,
                       const QString &query)
{
    const QString needle = query.trimmed().toLower();
    if (needle.isEmpty()) {
        return true;
    }
    const QString haystack =
        (title + QLatin1Char(' ') + preview).toLower();
    return haystack.contains(needle);
}

QString directPeerId(const Chat &chat, const QString &currentUserId)
{
    if (chat.type != QStringLiteral("direct")) {
        return QString();
    }
    for (const ChatMember &member : chat.members) {
        if (!member.userId.isEmpty() && member.userId != currentUserId) {
            return member.userId;
        }
    }
    return QString();
}

QVector<UserSummary> newChatCandidates(const QVector<UserSummary> &users,
                                       const QVector<Chat> &chats,
                                       const QString &currentUserId,
                                       const QString &query)
{
    QSet<QString> existingPeers;
    for (const Chat &chat : chats) {
        if (chat.type != QStringLiteral("direct")) {
            continue;
        }
        for (const ChatMember &member : chat.members) {
            if (!member.userId.isEmpty() && member.userId != currentUserId) {
                existingPeers.insert(member.userId);
            }
        }
    }

    const QString needle = query.trimmed().toLower();
    QVector<UserSummary> result;
    for (const UserSummary &user : users) {
        if (!user.isValid() || user.id == currentUserId) {
            continue;
        }
        if (user.status == QStringLiteral("disabled")) {
            continue;
        }
        if (existingPeers.contains(user.id)) {
            continue;
        }
        if (!needle.isEmpty()) {
            const QString haystack = (user.fullName + QLatin1Char(' ')
                                      + user.username + QLatin1Char(' ')
                                      + user.position)
                                         .toLower();
            if (!haystack.contains(needle)) {
                continue;
            }
        }
        result.append(user);
    }

    std::sort(result.begin(), result.end(),
              [](const UserSummary &left, const UserSummary &right) {
                  return left.displayName().localeAwareCompare(
                             right.displayName())
                      < 0;
              });
    return result;
}

} // namespace ChatFilters

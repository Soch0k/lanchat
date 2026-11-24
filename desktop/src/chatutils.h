#pragma once

#include "models.h"

#include <QString>
#include <QVector>

// Чистые функции для фильтрации списка чатов и выбора сотрудников в диалоге
// «Новый чат». Вынесены из ChatPage, чтобы покрывать их тестами без сети и UI.
namespace ChatFilters {

// Поиск по уже загруженному списку чатов. title/preview вычисляет ChatPage
// (там доступны имена участников и локальные превью).
bool chatMatchesSearch(const QString &title, const QString &preview,
                       const QString &query);

// Сотрудники, с которыми ещё нет direct-чата. Себя исключаем; отключённых
// (status=disabled) не показываем. Пустой status считается активным — так
// отвечают старые версии /users.
QVector<UserSummary> newChatCandidates(const QVector<UserSummary> &users,
                                       const QVector<Chat> &chats,
                                       const QString &currentUserId,
                                       const QString &query = QString());

// id собеседника в direct-чате; пустая строка для групп/saved.
QString directPeerId(const Chat &chat, const QString &currentUserId);

} // namespace ChatFilters

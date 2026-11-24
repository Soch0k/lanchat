#pragma once

#include "models.h"

#include <QObject>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>

// Локальный SQLite-кэш данных чатов. Токены сюда не попадают.
class Cache : public QObject
{
public:
    explicit Cache(QObject *parent = nullptr);
    ~Cache() override;

    bool open(const QString &path = QString());
    void close();
    bool isOpen() const;

    static QString defaultDatabasePath();

    QString databasePath() const;
    QString lastError() const;

    bool saveChat(const Chat &chat);
    bool saveChats(const QVector<Chat> &chats);
    QVector<Chat> loadChats();
    bool removeChat(const QString &chatId);

    bool saveMessage(const Message &message);
    bool saveMessages(const QVector<Message> &messages);
    QVector<Message> loadMessages(const QString &chatId, int limit = 50,
                                  qint64 beforeSeq = 0);
    // Ежегодная очистка истории: удаляет все сообщения чата, кроме
    // keepCount последних по seq/created_at_ms. Локальные записи с seq <= 0
    // (например, карточки «Избранного») не являются серверной историей и
    // сохраняются. Возвращает id удалённых сообщений; при ошибке — пустой
    // список и lastError().
    QStringList pruneMessages(const QString &chatId,
                              int keepCount = kHistoryKeepMessages);
    bool tombstoneMessage(const QString &messageId, qint64 deletedAtMs);
    bool removeMessage(const QString &messageId);

    // Метаданные «Избранного» (без файлов). Файлы на диск кэша не пишутся.
    bool saveSavedItems(const QVector<SavedItem> &items);
    QVector<SavedItem> loadSavedItems();
    bool removeSavedItem(const QString &savedId);

    bool saveUsers(const QVector<UserSummary> &users);
    QVector<UserSummary> loadUsers();

    bool saveSyncState(const SyncState &state);
    SyncState loadSyncState();

    // Полный сброс данных чатов (например, при смене server_epoch).
    bool clearChatData();
    // Сброс чатов, сообщений, справочника и sync_state (смена сервера/аккаунта).
    bool clearAll();

private:
    bool migrate();
    bool saveChatInternal(const Chat &chat);
    void setError(const QString &message);

    QSqlDatabase m_database;
    QString m_path;
    QString m_lastError;
};

#include "cache.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>
#include <algorithm>

namespace {

constexpr int kSchemaVersion = 3;

QString attachmentsToJson(const QVector<Attachment> &attachments)
{
    QJsonArray array;
    for (const Attachment &attachment : attachments) {
        array.append(attachment.toJson());
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QVector<Attachment> attachmentsFromJson(const QString &json)
{
    QVector<Attachment> attachments;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray()) {
        return attachments;
    }
    const QJsonArray array = document.array();
    attachments.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (value.isObject()) {
            const Attachment attachment = Attachment::fromJson(value.toObject());
            if (attachment.isValid()) {
                attachments.append(attachment);
            }
        }
    }
    return attachments;
}

QString membersToJson(const QVector<ChatMember> &members)
{
    QJsonArray array;
    for (const ChatMember &member : members) {
        array.append(member.toJson());
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QVector<ChatMember> membersFromJson(const QString &json)
{
    QVector<ChatMember> members;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray()) {
        return members;
    }
    const QJsonArray array = document.array();
    members.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (value.isObject()) {
            members.append(ChatMember::fromJson(value.toObject()));
        }
    }
    return members;
}

} // namespace

Cache::Cache(QObject *parent)
    : QObject(parent)
{
}

Cache::~Cache()
{
    close();
}

QString Cache::defaultDatabasePath()
{
    const QString overridePath = qEnvironmentVariable("LANCHAT_CACHE_PATH").trimmed();
    if (!overridePath.isEmpty()) {
        return overridePath;
    }

    QString directory =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath() + QStringLiteral("/.lanchat");
    }
    return directory + QStringLiteral("/cache.sqlite");
}

bool Cache::open(const QString &path)
{
    close();
    m_lastError.clear();

    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        setError(QStringLiteral("Драйвер QSQLITE не установлен."));
        return false;
    }

    m_path = path.isEmpty() ? defaultDatabasePath() : path;
    const QFileInfo fileInfo(m_path);
    if (!QDir().mkpath(fileInfo.absolutePath())) {
        setError(QStringLiteral("Не удалось создать каталог кэша: %1")
                     .arg(fileInfo.absolutePath()));
        return false;
    }
    // The cache contains plaintext message history. Keep it private even on a
    // shared workstation; QSettings/OS keyring are not a substitute here.
    QFile::setPermissions(fileInfo.absolutePath(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner
                              | QFileDevice::ExeOwner);

    m_database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                           QStringLiteral("lanchat_cache"));
    m_database.setDatabaseName(m_path);
    m_database.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=5000"));

    if (!m_database.open()) {
        setError(QStringLiteral("Не удалось открыть кэш %1: %2")
                     .arg(m_path, m_database.lastError().text()));
        close();
        return false;
    }
    QFile::setPermissions(m_path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QFile::setPermissions(m_path + QStringLiteral("-wal"),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QFile::setPermissions(m_path + QStringLiteral("-shm"),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("PRAGMA journal_mode=WAL"))) {
        setError(QStringLiteral("Не удалось включить WAL: %1")
                     .arg(query.lastError().text()));
        close();
        return false;
    }
    query.exec(QStringLiteral("PRAGMA synchronous=NORMAL"));
    query.exec(QStringLiteral("PRAGMA foreign_keys=ON"));
    query.exec(QStringLiteral("PRAGMA busy_timeout=5000"));

    if (!migrate()) {
        close();
        return false;
    }
    return true;
}

void Cache::close()
{
    if (!m_database.isValid()) {
        return;
    }

    const QString connectionName = m_database.connectionName();
    if (m_database.isOpen()) {
        m_database.close();
    }
    m_database = QSqlDatabase();
    if (!connectionName.isEmpty() && QSqlDatabase::contains(connectionName)) {
        QSqlDatabase::removeDatabase(connectionName);
    }
    m_path.clear();
}

bool Cache::isOpen() const
{
    return m_database.isValid() && m_database.isOpen();
}

QString Cache::databasePath() const
{
    return m_path;
}

QString Cache::lastError() const
{
    return m_lastError;
}

bool Cache::migrate()
{
    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
        setError(QStringLiteral("Не удалось прочитать версию схемы кэша: %1")
                     .arg(query.lastError().text()));
        return false;
    }

    const int currentVersion = query.value(0).toInt();
    if (currentVersion > kSchemaVersion) {
        setError(QStringLiteral(
            "Кэш создан более новой версией клиента (схема %1, поддерживается %2).")
                     .arg(currentVersion)
                     .arg(kSchemaVersion));
        return false;
    }
    if (currentVersion == kSchemaVersion) {
        return true;
    }

    auto runMigration = [this](int targetVersion, const QStringList &statements) {
        if (!m_database.transaction()) {
            setError(QStringLiteral("Не удалось начать миграцию кэша: %1")
                         .arg(m_database.lastError().text()));
            return false;
        }

        QSqlQuery migrationQuery(m_database);
        for (const QString &statement : statements) {
            if (!migrationQuery.exec(statement)) {
                setError(QStringLiteral("Миграция кэша не удалась: %1")
                             .arg(migrationQuery.lastError().text()));
                m_database.rollback();
                return false;
            }
        }

        if (!migrationQuery.exec(
                QStringLiteral("PRAGMA user_version = %1").arg(targetVersion))) {
            setError(QStringLiteral("Не удалось сохранить версию схемы кэша: %1")
                         .arg(migrationQuery.lastError().text()));
            m_database.rollback();
            return false;
        }

        if (!m_database.commit()) {
            setError(QStringLiteral("Не удалось завершить миграцию кэша: %1")
                         .arg(m_database.lastError().text()));
            m_database.rollback();
            return false;
        }
        return true;
    };

    if (currentVersion < 1) {
        const QStringList statements = {
            QStringLiteral(
                "CREATE TABLE IF NOT EXISTS chats ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "type TEXT NOT NULL DEFAULT '',"
                "title TEXT NOT NULL DEFAULT '',"
                "owner_id TEXT NOT NULL DEFAULT '',"
                "members_json TEXT NOT NULL DEFAULT '[]',"
                "last_message_json TEXT NOT NULL DEFAULT '',"
                "last_message_at_ms INTEGER NOT NULL DEFAULT 0,"
                "unread_count INTEGER NOT NULL DEFAULT 0,"
                "last_read_seq INTEGER NOT NULL DEFAULT 0,"
                "pinned INTEGER NOT NULL DEFAULT 0,"
                "pinned_at_ms INTEGER NOT NULL DEFAULT 0,"
                "created_at_ms INTEGER NOT NULL DEFAULT 0,"
                "updated_at_ms INTEGER NOT NULL DEFAULT 0)"),
            QStringLiteral(
                "CREATE TABLE IF NOT EXISTS messages ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "chat_id TEXT NOT NULL,"
                "seq INTEGER NOT NULL DEFAULT 0,"
                "sender_id TEXT NOT NULL DEFAULT '',"
                "type TEXT NOT NULL DEFAULT 'text',"
                "text TEXT NOT NULL DEFAULT '',"
                "reply_to_id TEXT NOT NULL DEFAULT '',"
                "client_msg_id TEXT NOT NULL DEFAULT '',"
                "created_at_ms INTEGER NOT NULL DEFAULT 0,"
                "edited_at_ms INTEGER NOT NULL DEFAULT 0,"
                "deleted_at_ms INTEGER NOT NULL DEFAULT 0,"
                "attachment_count INTEGER NOT NULL DEFAULT 0)"),
            QStringLiteral(
                "CREATE TABLE IF NOT EXISTS users ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "username TEXT NOT NULL DEFAULT '',"
                "full_name TEXT NOT NULL DEFAULT '',"
                "position TEXT NOT NULL DEFAULT '',"
                "role TEXT NOT NULL DEFAULT '',"
                "status TEXT NOT NULL DEFAULT '')"),
            QStringLiteral(
                "CREATE TABLE IF NOT EXISTS sync_state ("
                "id INTEGER PRIMARY KEY CHECK (id = 1),"
                "server_epoch TEXT NOT NULL DEFAULT '',"
                "last_seq INTEGER NOT NULL DEFAULT 0)"),
        };
        if (!runMigration(1, statements)) {
            return false;
        }
    }

    if (currentVersion < 2) {
        const QStringList statements = {
            QStringLiteral(
                "CREATE INDEX IF NOT EXISTS idx_messages_chat_seq "
                "ON messages(chat_id, seq DESC)"),
            QStringLiteral(
                "CREATE INDEX IF NOT EXISTS idx_messages_client "
                "ON messages(client_msg_id)"),
        };
        if (!runMigration(2, statements)) {
            return false;
        }
    }

    if (currentVersion < 3) {
        const QStringList statements = {
            QStringLiteral(
                "ALTER TABLE messages ADD COLUMN attachments_json "
                "TEXT NOT NULL DEFAULT '[]'"),
            QStringLiteral(
                "CREATE TABLE IF NOT EXISTS saved_items ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "user_id TEXT NOT NULL DEFAULT '',"
                "message_id TEXT NOT NULL DEFAULT '',"
                "attachment_id TEXT NOT NULL DEFAULT '',"
                "created_at_ms INTEGER NOT NULL DEFAULT 0,"
                "item_json TEXT NOT NULL DEFAULT '{}')"),
            QStringLiteral(
                "CREATE INDEX IF NOT EXISTS idx_saved_message "
                "ON saved_items(message_id)"),
        };
        if (!runMigration(3, statements)) {
            return false;
        }
    }

    return true;
}

bool Cache::saveChat(const Chat &chat)
{
    if (!isOpen() || chat.id.isEmpty()) {
        return false;
    }
    if (!saveChatInternal(chat)) {
        return false;
    }
    return true;
}

bool Cache::saveChats(const QVector<Chat> &chats)
{
    if (!isOpen()) {
        return false;
    }
    if (!m_database.transaction()) {
        setError(QStringLiteral("Не удалось начать запись чатов: %1")
                     .arg(m_database.lastError().text()));
        return false;
    }

    for (const Chat &chat : chats) {
        if (chat.id.isEmpty()) {
            continue;
        }
        if (!saveChatInternal(chat)) {
            m_database.rollback();
            return false;
        }
    }

    if (!m_database.commit()) {
        setError(QStringLiteral("Не удалось сохранить список чатов: %1")
                     .arg(m_database.lastError().text()));
        m_database.rollback();
        return false;
    }
    return true;
}

bool Cache::saveChatInternal(const Chat &chat)
{
    const QString lastMessageJson = chat.hasLastMessage
        ? QString::fromUtf8(
              QJsonDocument(chat.lastMessage.toJson()).toJson(QJsonDocument::Compact))
        : QString();

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO chats ("
        "id, type, title, owner_id, members_json, last_message_json,"
        "last_message_at_ms, unread_count, last_read_seq, pinned, pinned_at_ms,"
        "created_at_ms, updated_at_ms) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(chat.id);
    query.addBindValue(chat.type);
    query.addBindValue(chat.title);
    query.addBindValue(chat.ownerId);
    query.addBindValue(membersToJson(chat.members));
    query.addBindValue(lastMessageJson);
    query.addBindValue(chat.lastMessageAtMs);
    query.addBindValue(chat.unreadCount);
    query.addBindValue(chat.lastReadSeq);
    query.addBindValue(chat.pinned ? 1 : 0);
    query.addBindValue(chat.pinnedAtMs);
    query.addBindValue(chat.createdAtMs);
    query.addBindValue(chat.updatedAtMs);

    if (!query.exec()) {
        setError(QStringLiteral("Не удалось сохранить чат: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

QVector<Chat> Cache::loadChats()
{
    QVector<Chat> chats;
    if (!isOpen()) {
        return chats;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT id, type, title, owner_id, members_json, last_message_json,"
        "last_message_at_ms, unread_count, last_read_seq, pinned, pinned_at_ms,"
        "created_at_ms, updated_at_ms "
        "FROM chats "
        "ORDER BY pinned DESC, pinned_at_ms DESC, "
        "last_message_at_ms DESC, updated_at_ms DESC"));
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось прочитать чаты из кэша: %1")
                     .arg(query.lastError().text()));
        return chats;
    }

    while (query.next()) {
        Chat chat;
        chat.id = query.value(0).toString();
        chat.type = query.value(1).toString();
        chat.title = query.value(2).toString();
        chat.ownerId = query.value(3).toString();
        chat.members = membersFromJson(query.value(4).toString());
        const QString lastMessageJson = query.value(5).toString();
        if (!lastMessageJson.isEmpty()) {
            const QJsonDocument document =
                QJsonDocument::fromJson(lastMessageJson.toUtf8());
            if (document.isObject()) {
                chat.lastMessage = Message::fromJson(document.object());
                chat.hasLastMessage = true;
            }
        }
        chat.lastMessageAtMs = query.value(6).toLongLong();
        chat.unreadCount = query.value(7).toInt();
        chat.lastReadSeq = query.value(8).toLongLong();
        chat.pinned = query.value(9).toInt() != 0;
        chat.pinnedAtMs = query.value(10).toLongLong();
        chat.createdAtMs = query.value(11).toLongLong();
        chat.updatedAtMs = query.value(12).toLongLong();
        if (!chat.id.isEmpty()) {
            chats.append(chat);
        }
    }
    return chats;
}

bool Cache::removeChat(const QString &chatId)
{
    if (!isOpen() || chatId.isEmpty()) {
        return false;
    }
    if (!m_database.transaction()) {
        setError(QStringLiteral("Не удалось начать удаление чата: %1")
                     .arg(m_database.lastError().text()));
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM messages WHERE chat_id = ?"));
    query.addBindValue(chatId);
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось удалить сообщения чата: %1")
                     .arg(query.lastError().text()));
        m_database.rollback();
        return false;
    }

    query.prepare(QStringLiteral("DELETE FROM chats WHERE id = ?"));
    query.addBindValue(chatId);
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось удалить чат из кэша: %1")
                     .arg(query.lastError().text()));
        m_database.rollback();
        return false;
    }

    if (!m_database.commit()) {
        setError(QStringLiteral("Не удалось завершить удаление чата: %1")
                     .arg(m_database.lastError().text()));
        m_database.rollback();
        return false;
    }
    return true;
}

bool Cache::saveMessage(const Message &message)
{
    if (!isOpen() || message.id.isEmpty()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO messages ("
        "id, chat_id, seq, sender_id, type, text, reply_to_id, client_msg_id,"
        "created_at_ms, edited_at_ms, deleted_at_ms, attachment_count,"
        "attachments_json) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(message.id);
    query.addBindValue(message.chatId);
    query.addBindValue(message.seq);
    query.addBindValue(message.senderId);
    query.addBindValue(message.type);
    query.addBindValue(message.text);
    query.addBindValue(message.replyToId);
    query.addBindValue(message.clientMsgId);
    query.addBindValue(message.createdAtMs);
    query.addBindValue(message.editedAtMs);
    query.addBindValue(message.deletedAtMs);
    query.addBindValue(message.attachmentCount);
    query.addBindValue(attachmentsToJson(message.attachments));
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось сохранить сообщение: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

bool Cache::saveMessages(const QVector<Message> &messages)
{
    if (!isOpen()) {
        return false;
    }
    if (!m_database.transaction()) {
        setError(QStringLiteral("Не удалось начать запись сообщений: %1")
                     .arg(m_database.lastError().text()));
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO messages ("
        "id, chat_id, seq, sender_id, type, text, reply_to_id, client_msg_id,"
        "created_at_ms, edited_at_ms, deleted_at_ms, attachment_count,"
        "attachments_json) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));

    for (const Message &message : messages) {
        if (message.id.isEmpty()) {
            continue;
        }
        query.bindValue(0, message.id);
        query.bindValue(1, message.chatId);
        query.bindValue(2, message.seq);
        query.bindValue(3, message.senderId);
        query.bindValue(4, message.type);
        query.bindValue(5, message.text);
        query.bindValue(6, message.replyToId);
        query.bindValue(7, message.clientMsgId);
        query.bindValue(8, message.createdAtMs);
        query.bindValue(9, message.editedAtMs);
        query.bindValue(10, message.deletedAtMs);
        query.bindValue(11, message.attachmentCount);
        query.bindValue(12, attachmentsToJson(message.attachments));
        if (!query.exec()) {
            setError(QStringLiteral("Не удалось сохранить сообщение: %1")
                         .arg(query.lastError().text()));
            m_database.rollback();
            return false;
        }
        query.finish();
    }

    if (!m_database.commit()) {
        setError(QStringLiteral("Не удалось сохранить сообщения: %1")
                     .arg(m_database.lastError().text()));
        m_database.rollback();
        return false;
    }
    return true;
}

QVector<Message> Cache::loadMessages(const QString &chatId, int limit,
                                     qint64 beforeSeq)
{
    QVector<Message> messages;
    if (!isOpen() || chatId.isEmpty()) {
        return messages;
    }

    const int safeLimit = qBound(1, limit, 500);
    QString sql = QStringLiteral(
        "SELECT id, chat_id, seq, sender_id, type, text, reply_to_id,"
        "client_msg_id, created_at_ms, edited_at_ms, deleted_at_ms,"
        "attachment_count, attachments_json FROM messages WHERE chat_id = ?");
    if (beforeSeq > 0) {
        sql += QStringLiteral(" AND seq < ?");
    }
    sql += QStringLiteral(" ORDER BY seq DESC, created_at_ms DESC LIMIT ?");

    QSqlQuery query(m_database);
    query.prepare(sql);
    query.addBindValue(chatId);
    if (beforeSeq > 0) {
        query.addBindValue(beforeSeq);
    }
    query.addBindValue(safeLimit);

    if (!query.exec()) {
        setError(QStringLiteral("Не удалось прочитать историю из кэша: %1")
                     .arg(query.lastError().text()));
        return messages;
    }

    while (query.next()) {
        Message message;
        message.id = query.value(0).toString();
        message.chatId = query.value(1).toString();
        message.seq = query.value(2).toLongLong();
        message.senderId = query.value(3).toString();
        message.type = query.value(4).toString();
        message.text = query.value(5).toString();
        message.replyToId = query.value(6).toString();
        message.clientMsgId = query.value(7).toString();
        message.createdAtMs = query.value(8).toLongLong();
        message.editedAtMs = query.value(9).toLongLong();
        message.deletedAtMs = query.value(10).toLongLong();
        message.attachmentCount = query.value(11).toInt();
        message.attachments = attachmentsFromJson(query.value(12).toString());
        if (!message.attachments.isEmpty()) {
            message.attachmentCount = message.attachments.size();
        }
        messages.append(message);
    }

    std::reverse(messages.begin(), messages.end());
    return messages;
}

QStringList Cache::pruneMessages(const QString &chatId, int keepCount)
{
    QStringList removed;
    if (!isOpen() || chatId.isEmpty()) {
        return removed;
    }

    const int keep = qBound(0, keepCount, 500);
    const QString pruneCondition = QStringLiteral(
        "chat_id = ? AND seq > 0 AND id NOT IN ("
        "SELECT id FROM messages WHERE chat_id = ? AND seq > 0 "
        "ORDER BY seq DESC, created_at_ms DESC, id DESC LIMIT ?)");

    QSqlQuery select(m_database);
    select.prepare(QStringLiteral("SELECT id FROM messages WHERE ")
                   + pruneCondition);
    select.addBindValue(chatId);
    select.addBindValue(chatId);
    select.addBindValue(keep);
    if (!select.exec()) {
        setError(QStringLiteral(
                     "Не удалось подготовить очистку истории в кэше: %1")
                     .arg(select.lastError().text()));
        return removed;
    }
    while (select.next()) {
        const QString messageId = select.value(0).toString();
        if (!messageId.isEmpty()) {
            removed.append(messageId);
        }
    }
    select.finish();
    if (removed.isEmpty()) {
        return removed;
    }

    // Один DELETE с тем же условием: SQLite выполняет его атомарно.
    QSqlQuery remove(m_database);
    remove.prepare(QStringLiteral("DELETE FROM messages WHERE ")
                   + pruneCondition);
    remove.addBindValue(chatId);
    remove.addBindValue(chatId);
    remove.addBindValue(keep);
    if (!remove.exec()) {
        setError(QStringLiteral("Не удалось очистить историю в кэше: %1")
                     .arg(remove.lastError().text()));
        return QStringList();
    }
    return removed;
}

bool Cache::tombstoneMessage(const QString &messageId, qint64 deletedAtMs)
{
    if (!isOpen() || messageId.isEmpty()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "UPDATE messages SET text = '', deleted_at_ms = ? WHERE id = ?"));
    query.addBindValue(deletedAtMs);
    query.addBindValue(messageId);
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось обновить удалённое сообщение: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

bool Cache::removeMessage(const QString &messageId)
{
    if (!isOpen() || messageId.isEmpty()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM messages WHERE id = ?"));
    query.addBindValue(messageId);
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось удалить сообщение из кэша: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

bool Cache::saveSavedItems(const QVector<SavedItem> &items)
{
    if (!isOpen()) {
        return false;
    }
    if (!m_database.transaction()) {
        setError(QStringLiteral("Не удалось начать запись «Избранного»: %1")
                     .arg(m_database.lastError().text()));
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO saved_items ("
        "id, user_id, message_id, attachment_id, created_at_ms, item_json) "
        "VALUES (?, ?, ?, ?, ?, ?)"));
    for (const SavedItem &item : items) {
        if (!item.isValid()) {
            continue;
        }
        query.bindValue(0, item.id);
        query.bindValue(1, item.userId);
        query.bindValue(2, item.messageId);
        query.bindValue(3, item.attachmentId);
        query.bindValue(4, item.createdAtMs);
        query.bindValue(5, QString::fromUtf8(
            QJsonDocument(item.toJson()).toJson(QJsonDocument::Compact)));
        if (!query.exec()) {
            setError(QStringLiteral("Не удалось сохранить элемент «Избранного»: %1")
                         .arg(query.lastError().text()));
            m_database.rollback();
            return false;
        }
        query.finish();
    }

    if (!m_database.commit()) {
        setError(QStringLiteral("Не удалось сохранить «Избранное»: %1")
                     .arg(m_database.lastError().text()));
        m_database.rollback();
        return false;
    }
    return true;
}

QVector<SavedItem> Cache::loadSavedItems()
{
    QVector<SavedItem> items;
    if (!isOpen()) {
        return items;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT item_json FROM saved_items ORDER BY created_at_ms DESC"));
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось прочитать «Избранное» из кэша: %1")
                     .arg(query.lastError().text()));
        return items;
    }

    while (query.next()) {
        const QJsonDocument document =
            QJsonDocument::fromJson(query.value(0).toString().toUtf8());
        if (!document.isObject()) {
            continue;
        }
        const SavedItem item = SavedItem::fromJson(document.object());
        if (item.isValid()) {
            items.append(item);
        }
    }
    return items;
}

bool Cache::removeSavedItem(const QString &savedId)
{
    if (!isOpen() || savedId.isEmpty()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM saved_items WHERE id = ?"));
    query.addBindValue(savedId);
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось удалить элемент из кэша «Избранного»: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

bool Cache::saveUsers(const QVector<UserSummary> &users)
{
    if (!isOpen()) {
        return false;
    }
    if (!m_database.transaction()) {
        setError(QStringLiteral("Не удалось начать запись пользователей: %1")
                     .arg(m_database.lastError().text()));
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO users ("
        "id, username, full_name, position, role, status) "
        "VALUES (?, ?, ?, ?, ?, ?)"));
    for (const UserSummary &user : users) {
        if (user.id.isEmpty()) {
            continue;
        }
        query.bindValue(0, user.id);
        query.bindValue(1, user.username);
        query.bindValue(2, user.fullName);
        query.bindValue(3, user.position);
        query.bindValue(4, user.role);
        query.bindValue(5, user.status);
        if (!query.exec()) {
            setError(QStringLiteral("Не удалось сохранить пользователя: %1")
                         .arg(query.lastError().text()));
            m_database.rollback();
            return false;
        }
        query.finish();
    }

    if (!m_database.commit()) {
        setError(QStringLiteral("Не удалось сохранить справочник: %1")
                     .arg(m_database.lastError().text()));
        m_database.rollback();
        return false;
    }
    return true;
}

QVector<UserSummary> Cache::loadUsers()
{
    QVector<UserSummary> users;
    if (!isOpen()) {
        return users;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT id, username, full_name, position, role, status FROM users "
        "ORDER BY full_name COLLATE NOCASE ASC, username COLLATE NOCASE ASC"));
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось прочитать пользователей из кэша: %1")
                     .arg(query.lastError().text()));
        return users;
    }

    while (query.next()) {
        UserSummary user;
        user.id = query.value(0).toString();
        user.username = query.value(1).toString();
        user.fullName = query.value(2).toString();
        user.position = query.value(3).toString();
        user.role = query.value(4).toString();
        user.status = query.value(5).toString();
        if (!user.id.isEmpty()) {
            users.append(user);
        }
    }
    return users;
}

bool Cache::saveSyncState(const SyncState &state)
{
    if (!isOpen()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO sync_state (id, server_epoch, last_seq) "
        "VALUES (1, ?, ?)"));
    query.addBindValue(state.serverEpoch);
    query.addBindValue(state.lastSeq);
    if (!query.exec()) {
        setError(QStringLiteral("Не удалось сохранить состояние синхронизации: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

SyncState Cache::loadSyncState()
{
    SyncState state;
    if (!isOpen()) {
        return state;
    }

    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral(
            "SELECT server_epoch, last_seq FROM sync_state WHERE id = 1"))) {
        setError(QStringLiteral("Не удалось прочитать состояние синхронизации: %1")
                     .arg(query.lastError().text()));
        return state;
    }
    if (query.next()) {
        state.serverEpoch = query.value(0).toString();
        state.lastSeq = query.value(1).toLongLong();
    }
    return state;
}

bool Cache::clearChatData()
{
    if (!isOpen()) {
        return false;
    }
    if (!m_database.transaction()) {
        setError(QStringLiteral("Не удалось начать очистку кэша: %1")
                     .arg(m_database.lastError().text()));
        return false;
    }

    QSqlQuery query(m_database);
    for (const QString &statement : {
             QStringLiteral("DELETE FROM messages"),
             QStringLiteral("DELETE FROM chats"),
             QStringLiteral("DELETE FROM saved_items"),
             QStringLiteral("DELETE FROM sync_state"),
         }) {
        if (!query.exec(statement)) {
            setError(QStringLiteral("Не удалось очистить кэш: %1")
                         .arg(query.lastError().text()));
            m_database.rollback();
            return false;
        }
    }

    if (!m_database.commit()) {
        setError(QStringLiteral("Не удалось завершить очистку кэша: %1")
                     .arg(m_database.lastError().text()));
        m_database.rollback();
        return false;
    }
    return true;
}

bool Cache::clearAll()
{
    if (!isOpen()) {
        return false;
    }
    if (!clearChatData()) {
        return false;
    }

    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("DELETE FROM users"))) {
        setError(QStringLiteral("Не удалось очистить справочник в кэше: %1")
                     .arg(query.lastError().text()));
        return false;
    }
    return true;
}

void Cache::setError(const QString &message)
{
    m_lastError = message;
    qWarning() << "Cache:" << message;
}

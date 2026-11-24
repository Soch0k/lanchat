package com.lanchat.android.data.db

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query
import androidx.room.Upsert
import kotlinx.coroutines.flow.Flow

@Dao
interface LanChatDao {

    // ---------------------------------------------------------------------
    // Chats
    // ---------------------------------------------------------------------

    @Query(
        """
        SELECT c.*, p.pinned_at AS pin_pinned_at, p.position AS pin_position
        FROM chats c
        LEFT JOIN pins p ON p.chat_id = c.id
        ORDER BY CASE WHEN p.chat_id IS NULL THEN 1 ELSE 0 END ASC,
                 p.pinned_at DESC,
                 COALESCE(c.last_message_at, c.updated_at) DESC
        """,
    )
    fun observeChatList(): Flow<List<ChatListRow>>

    @Query("SELECT * FROM chats WHERE id = :chatId")
    fun observeChat(chatId: String): Flow<ChatEntity?>

    @Query("SELECT * FROM chats WHERE id = :chatId")
    suspend fun chat(chatId: String): ChatEntity?

    @Query("SELECT * FROM chats ORDER BY updated_at DESC")
    suspend fun chats(): List<ChatEntity>

    @Upsert
    suspend fun upsertChat(chat: ChatEntity)

    @Upsert
    suspend fun upsertChats(chats: List<ChatEntity>)

    @Query("DELETE FROM chats")
    suspend fun deleteAllChats()

    @Query("DELETE FROM chats WHERE id = :chatId")
    suspend fun deleteChat(chatId: String)

    @Query("DELETE FROM messages WHERE chat_id = :chatId")
    suspend fun deleteAllMessagesForChat(chatId: String)

    @Query(
        """
        DELETE FROM chats WHERE id NOT IN (
            SELECT DISTINCT chat_id FROM messages
            WHERE local_status IN ('PENDING', 'SENDING', 'FAILED')
        )
        """,
    )
    suspend fun deleteChatsWithoutPendingMessages()

    @Query("SELECT * FROM chats WHERE last_read_seq > server_last_read_seq LIMIT :limit")
    suspend fun chatsWithPendingReads(limit: Int = 100): List<ChatEntity>

    @Query("SELECT * FROM chats WHERE last_message_sender_id IS NOT NULL")
    suspend fun chatsWithLastMessage(): List<ChatEntity>

    // ---------------------------------------------------------------------
    // Messages
    // ---------------------------------------------------------------------

    @Query(
        """
        SELECT * FROM (
            SELECT * FROM messages
            WHERE chat_id = :chatId
            ORDER BY CASE WHEN seq = 0 THEN 0 ELSE 1 END DESC,
                     seq DESC, created_at DESC
            LIMIT :limit
        )
        ORDER BY CASE WHEN seq = 0 THEN 1 ELSE 0 END ASC,
                 seq ASC, created_at ASC
        """,
    )
    fun observeMessages(chatId: String, limit: Int = 400): Flow<List<MessageEntity>>

    @Query("SELECT * FROM messages WHERE chat_id = :chatId ORDER BY seq ASC, created_at ASC")
    suspend fun messages(chatId: String): List<MessageEntity>

    @Query("SELECT * FROM messages WHERE id = :id")
    suspend fun message(id: String): MessageEntity?

    @Query("SELECT * FROM messages WHERE client_msg_id = :clientMsgId LIMIT 1")
    suspend fun messageByClientId(clientMsgId: String): MessageEntity?

    @Query(
        """
        SELECT * FROM messages WHERE chat_id = :chatId
        ORDER BY CASE WHEN seq = 0 THEN 1 ELSE 0 END DESC,
                 seq DESC, created_at DESC
        LIMIT 1
        """,
    )
    suspend fun latestMessage(chatId: String): MessageEntity?

    @Query(
        """
        SELECT COUNT(*) FROM messages
        WHERE chat_id = :chatId AND seq > :lastReadSeq
          AND (sender_id IS NULL OR sender_id != :myUserId)
        """,
    )
    suspend fun countUnread(chatId: String, lastReadSeq: Long, myUserId: String): Int

    @Query(
        """
        SELECT COUNT(*) FROM messages
        WHERE chat_id = :chatId AND seq > :lastReadSeq
          AND seq > 0
          AND (sender_id IS NULL OR sender_id != :myUserId)
        """,
    )
    suspend fun countServerUnread(chatId: String, lastReadSeq: Long, myUserId: String): Int

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun insertMessage(message: MessageEntity)

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun insertMessages(messages: List<MessageEntity>)

    @Query("DELETE FROM messages WHERE client_msg_id = :clientMsgId AND local_status IN ('PENDING', 'SENDING', 'FAILED')")
    suspend fun deletePendingByClientMsgId(clientMsgId: String)

    @Query("DELETE FROM messages WHERE id = :id")
    suspend fun deleteMessage(id: String)

    @Query("DELETE FROM messages WHERE local_status IN ('SENT')")
    suspend fun deleteSentMessages()

    /**
     * Ежегодная очистка истории: удаляет подтверждённые сервером сообщения
     * чата, оставляя только [keep] самых новых (как сервер: created_at DESC,
     * id DESC). Строки outbox (PENDING/SENDING/FAILED) не трогаем, чтобы не
     * потерять неотправленное сообщение.
     */
    @Query(
        """
        DELETE FROM messages
        WHERE chat_id = :chatId
          AND local_status = 'SENT'
          AND id NOT IN (
              SELECT id FROM messages
              WHERE chat_id = :chatId AND local_status = 'SENT'
              ORDER BY created_at DESC, id DESC
              LIMIT :keep
          )
        """,
    )
    suspend fun deleteOldMessagesKeepingNewest(chatId: String, keep: Int): Int

    @Query("DELETE FROM messages")
    suspend fun deleteAllMessages()

    @Query(
        """
        SELECT * FROM messages
        WHERE local_status IN ('PENDING', 'SENDING', 'FAILED')
        ORDER BY created_at ASC
        LIMIT :limit
        """,
    )
    suspend fun pendingOutbox(limit: Int = 50): List<MessageEntity>

    @Query("SELECT * FROM messages WHERE local_status = :status LIMIT :limit")
    suspend fun messagesWithStatus(status: String, limit: Int = 100): List<MessageEntity>

    @Query(
        """
        UPDATE messages SET local_status = :status, error_message = :error
        WHERE id = :messageId
        """,
    )
    suspend fun setMessageStatus(messageId: String, status: String, error: String?)

    @Query(
        """
        UPDATE messages SET text = NULL, deleted_at = :deletedAt
        WHERE id = :messageId
        """,
    )
    suspend fun markMessageDeleted(messageId: String, deletedAt: Long)

    // ---------------------------------------------------------------------
    // Pins
    // ---------------------------------------------------------------------

    @Upsert
    suspend fun upsertPin(pin: PinEntity)

    @Query("DELETE FROM pins WHERE chat_id = :chatId")
    suspend fun deletePin(chatId: String)

    @Query("DELETE FROM pins")
    suspend fun deleteAllPins()

    @Query("SELECT * FROM pins WHERE chat_id = :chatId")
    suspend fun pin(chatId: String): PinEntity?

    @Query("SELECT COUNT(*) FROM pins")
    suspend fun pinCount(): Int

    // ---------------------------------------------------------------------
    // «Избранное» (только метаданные, байты не кэшируются)
    // ---------------------------------------------------------------------

    @Query("SELECT * FROM saved_items ORDER BY created_at DESC")
    fun observeSavedItems(): Flow<List<SavedItemEntity>>

    @Query("SELECT * FROM saved_items ORDER BY created_at DESC")
    suspend fun savedItems(): List<SavedItemEntity>

    @Upsert
    suspend fun upsertSavedItems(items: List<SavedItemEntity>)

    @Upsert
    suspend fun upsertSavedItem(item: SavedItemEntity)

    @Query("DELETE FROM saved_items WHERE id = :savedId")
    suspend fun deleteSavedItem(savedId: String)

    @Query("DELETE FROM saved_items WHERE attachment_id = :attachmentId")
    suspend fun deleteSavedItemsByAttachment(attachmentId: String)

    @Query("DELETE FROM saved_items")
    suspend fun deleteAllSavedItems()

    @Query(
        """
        SELECT * FROM messages
        WHERE attachments_json LIKE '%' || :needle || '%'
        """,
    )
    suspend fun messagesContainingAttachment(needle: String): List<MessageEntity>

    // ---------------------------------------------------------------------
    // Задания
    // ---------------------------------------------------------------------

    @Query(
        """
        SELECT * FROM tasks
        ORDER BY
            CASE
                WHEN priority = 'urgent' AND status IN ('new', 'in_progress') THEN 0
                WHEN overdue = 1 AND status IN ('new', 'in_progress') THEN 1
                WHEN due_date IS NOT NULL THEN 2
                ELSE 3
            END,
            due_date ASC,
            created_at DESC,
            id DESC
        """,
    )
    fun observeTasks(): Flow<List<TaskEntity>>

    @Query("SELECT * FROM tasks WHERE id = :taskId")
    fun observeTask(taskId: String): Flow<TaskEntity?>

    @Query("SELECT * FROM tasks ORDER BY created_at DESC")
    suspend fun tasks(): List<TaskEntity>

    @Query("SELECT * FROM tasks WHERE id = :taskId")
    suspend fun task(taskId: String): TaskEntity?

    @Upsert
    suspend fun upsertTask(task: TaskEntity)

    @Upsert
    suspend fun upsertTasks(tasks: List<TaskEntity>)

    @Query("DELETE FROM tasks")
    suspend fun deleteAllTasks()

    @Query("DELETE FROM task_events WHERE task_id = :taskId")
    suspend fun deleteTaskEvents(taskId: String)

    @Query("DELETE FROM task_events WHERE task_id NOT IN (SELECT id FROM tasks)")
    suspend fun deleteOrphanTaskEvents()

    @Query(
        """
        SELECT * FROM task_events
        WHERE task_id = :taskId
        ORDER BY created_at ASC, id ASC
        """,
    )
    fun observeTaskEvents(taskId: String): Flow<List<TaskEventEntity>>

    @Query("SELECT * FROM task_events WHERE task_id = :taskId ORDER BY created_at ASC")
    suspend fun taskEvents(taskId: String): List<TaskEventEntity>

    @Upsert
    suspend fun upsertTaskEvents(events: List<TaskEventEntity>)

    @Upsert
    suspend fun upsertTaskEvent(event: TaskEventEntity)

    @Query("DELETE FROM task_events")
    suspend fun deleteAllTaskEvents()

    // ---------------------------------------------------------------------
    // Sync state
    // ---------------------------------------------------------------------

    @Query("SELECT * FROM sync_state WHERE id = 1")
    suspend fun syncState(): SyncStateEntity?

    @Query("SELECT * FROM sync_state WHERE id = 1")
    fun observeSyncState(): Flow<SyncStateEntity?>

    @Upsert
    suspend fun upsertSyncState(state: SyncStateEntity)

    @Query("DELETE FROM sync_state")
    suspend fun deleteSyncState()

    // ---------------------------------------------------------------------
    // Account switch / logout
    // ---------------------------------------------------------------------

    @Query("DELETE FROM messages")
    suspend fun clearMessages()

    @Query("DELETE FROM pins")
    suspend fun clearPins()
}

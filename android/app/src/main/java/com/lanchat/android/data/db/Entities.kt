package com.lanchat.android.data.db

import androidx.room.ColumnInfo
import androidx.room.Embedded
import androidx.room.Entity
import androidx.room.Index
import androidx.room.PrimaryKey

/**
 * Чат в локальном кэше. Сообщения и участники с сервера — источник истины,
 * но UI должен открываться офлайн, поэтому последнее сообщение и участники
 * денормализованы.
 */
@Entity(
    tableName = "chats",
    indices = [
        Index("last_message_at"),
        Index("updated_at"),
        Index("type"),
    ],
)
data class ChatEntity(
    @PrimaryKey val id: String,
    val type: String,
    val title: String?,
    @ColumnInfo(name = "owner_id") val ownerId: String,
    /** JSON-массив участников: id, username, full_name, role, last_read_seq. */
    @ColumnInfo(name = "members_json") val membersJson: String,
    @ColumnInfo(name = "counterpart_id") val counterpartId: String?,
    @ColumnInfo(name = "counterpart_name") val counterpartName: String?,
    @ColumnInfo(name = "unread_count") val unreadCount: Int = 0,
    /** Локально применённое прочтение (может опережать сервер до отправки read). */
    @ColumnInfo(name = "last_read_seq") val lastReadSeq: Long = 0,
    /** Прочтение, подтверждённое сервером. */
    @ColumnInfo(name = "server_last_read_seq") val serverLastReadSeq: Long = 0,
    @ColumnInfo(name = "last_message_id") val lastMessageId: String? = null,
    @ColumnInfo(name = "last_message_text") val lastMessageText: String? = null,
    @ColumnInfo(name = "last_message_sender_id") val lastMessageSenderId: String? = null,
    @ColumnInfo(name = "last_message_at") val lastMessageAt: Long? = null,
    @ColumnInfo(name = "last_message_seq") val lastMessageSeq: Long = 0,
    @ColumnInfo(name = "last_message_deleted") val lastMessageDeleted: Boolean = false,
    @ColumnInfo(name = "created_at") val createdAt: Long,
    @ColumnInfo(name = "updated_at") val updatedAt: Long,
) {
    val isSaved: Boolean get() = type == TYPE_SAVED

    fun displayTitle(): String = when {
        type == TYPE_SAVED -> "Избранное"
        !title.isNullOrBlank() -> title
        !counterpartName.isNullOrBlank() -> counterpartName
        type == TYPE_GROUP -> "Групповой чат"
        else -> "Чат"
    }

    companion object {
        const val TYPE_DIRECT = "direct"
        const val TYPE_GROUP = "group"
        const val TYPE_SAVED = "saved"
    }
}

/**
 * Сообщение. Исходящие до подтверждения сервером живут здесь же:
 * id = "local:<client_msg_id>", seq = 0, local_status = PENDING/FAILED.
 * После ответа сервера строка заменяется сообщением с серверным id.
 */
@Entity(
    tableName = "messages",
    indices = [
        Index("chat_id"),
        Index(value = ["chat_id", "seq"]),
        Index(value = ["client_msg_id"], unique = true),
        Index("created_at"),
        Index("local_status"),
    ],
)
data class MessageEntity(
    @PrimaryKey val id: String,
    @ColumnInfo(name = "chat_id") val chatId: String,
    val seq: Long,
    @ColumnInfo(name = "sender_id") val senderId: String?,
    @ColumnInfo(name = "sender_name") val senderName: String? = null,
    val type: String = "text",
    val text: String?,
    @ColumnInfo(name = "created_at") val createdAt: Long,
    @ColumnInfo(name = "edited_at") val editedAt: Long? = null,
    @ColumnInfo(name = "deleted_at") val deletedAt: Long? = null,
    @ColumnInfo(name = "client_msg_id") val clientMsgId: String? = null,
    @ColumnInfo(name = "reply_to_id") val replyToId: String? = null,
    @ColumnInfo(name = "forwarded_from_id") val forwardedFromId: String? = null,
    @ColumnInfo(name = "local_status") val localStatus: String = STATUS_SENT,
    @ColumnInfo(name = "error_message") val errorMessage: String? = null,
) {
    val isPending: Boolean get() = localStatus == STATUS_PENDING || localStatus == STATUS_SENDING
    val isFailed: Boolean get() = localStatus == STATUS_FAILED
    val isDeleted: Boolean get() = deletedAt != null

    companion object {
        const val STATUS_SENT = "SENT"
        const val STATUS_PENDING = "PENDING"
        const val STATUS_SENDING = "SENDING"
        const val STATUS_FAILED = "FAILED"
    }
}

/** Одна строка на аккаунт. last_seq — серверный курсор синхронизации. */
@Entity(tableName = "sync_state")
data class SyncStateEntity(
    @PrimaryKey val id: Int = SINGLETON_ID,
    @ColumnInfo(name = "user_id") val userId: String,
    @ColumnInfo(name = "server_epoch") val serverEpoch: String? = null,
    @ColumnInfo(name = "last_seq") val lastSeq: Long = 0,
    @ColumnInfo(name = "last_sync_at") val lastSyncAt: Long? = null,
    /**
     * true, если /snapshot недоступен и кэш собран через /chats + /messages.
     * В этом режиме курсор выставляется по hello WS (baseline), а не с нуля.
     */
    @ColumnInfo(name = "fallback_mode") val fallbackMode: Boolean = false,
) {
    companion object {
        const val SINGLETON_ID = 1
    }
}

/** Персональное закрепление чата. Хранится отдельно от ChatEntity. */
@Entity(
    tableName = "pins",
    indices = [
        Index(value = ["pinned_at"]),
        Index(value = ["position"]),
    ],
)
data class PinEntity(
    @PrimaryKey @ColumnInfo(name = "chat_id") val chatId: String,
    @ColumnInfo(name = "user_id") val userId: String,
    @ColumnInfo(name = "pinned_at") val pinnedAt: Long,
    /** 1..20, последнее закрепление сверху. 0 — позиция неизвестна. */
    val position: Int = 0,
)

/** Строка списка чатов: чат + данные закрепления из LEFT JOIN. */
data class ChatListRow(
    @Embedded val chat: ChatEntity,
    @ColumnInfo(name = "pin_pinned_at") val pinnedAt: Long? = null,
    @ColumnInfo(name = "pin_position") val pinPosition: Int? = null,
) {
    val isPinned: Boolean get() = pinnedAt != null
}

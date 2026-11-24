package com.lanchat.android.data

import org.json.JSONObject

/** Краткий пользователь из /users и участник чата. */
data class UserDto(
    val id: String,
    val username: String,
    val fullName: String,
    val role: String,
    val status: String = "active",
) {
    val displayName: String get() = fullName.ifBlank { username.ifBlank { "Сотрудник" } }
}

data class ChatMemberDto(
    val userId: String,
    val role: String,
    val lastReadSeq: Long,
    val username: String = "",
    val fullName: String = "",
    val userStatus: String = "active",
) {
    val displayName: String get() = fullName.ifBlank { username.ifBlank { "Сотрудник" } }
}

data class ChatDto(
    val id: String,
    val type: String,
    val title: String?,
    val ownerId: String,
    val members: List<ChatMemberDto>,
    val lastMessage: MessageDto?,
    val lastMessageAt: Long?,
    val unreadCount: Int,
    val lastReadSeq: Long,
    val pinned: Boolean,
    val pinnedAt: Long?,
    val createdAt: Long,
    val updatedAt: Long,
)

data class MessageDto(
    val id: String,
    val chatId: String,
    val seq: Long,
    val senderId: String?,
    val type: String,
    val text: String?,
    val clientMsgId: String?,
    val createdAt: Long,
    val editedAt: Long?,
    val deletedAt: Long?,
    val replyToId: String?,
    val forwardedFromId: String?,
    val attachments: List<AttachmentDto> = emptyList(),
    /** Карточка задания: message.type == "task". */
    val taskId: String? = null,
    /** Опционально сервер может вложить полную карточку задания. */
    val task: TaskDto? = null,
)

data class ChatPageDto(
    val items: List<ChatDto>,
    val hasMore: Boolean,
    val nextCursor: String?,
)

data class MessagePageDto(
    val items: List<MessageDto>,
    val hasMore: Boolean,
    val nextCursor: String?,
)

data class UserPageDto(
    val items: List<UserDto>,
    val hasMore: Boolean,
    val nextCursor: String?,
)

data class SyncResponseDto(
    val events: List<SyncEvent>,
    val nextSeq: Long,
    val hasMore: Boolean,
    val serverEpoch: String?,
    val snapshotSeq: Long?,
    val serverTime: Long?,
)

data class SnapshotDto(
    val snapshotSeq: Long,
    val serverEpoch: String?,
    val users: List<UserDto>,
    val chats: List<ChatDto>,
    val messages: List<MessageDto>,
    val messageLimitPerChat: Int,
    val tasks: List<TaskDto> = emptyList(),
)

data class ChatPinDto(
    val chatId: String,
    val userId: String,
    val pinnedAt: Long,
    val position: Int,
)

data class ReadReceiptDto(
    val chatId: String,
    val userId: String,
    val lastReadSeq: Long,
    val readAt: Long?,
)

/**
 * Одно событие синхронизации в общем виде.
 * REST /sync: {"seq","type":"message.created","ts","data"}.
 * WS: {"type":"event","seq","event_type":"message.created","ts","data"}.
 */
data class SyncEvent(
    val seq: Long,
    val type: String,
    val ts: Long?,
    val data: JSONObject,
)

/** Типы событий, которые обрабатывает Android-клиент. */
object EventTypes {
    const val MESSAGE_CREATED = "message.created"
    const val MESSAGE_UPDATED = "message.updated"
    const val MESSAGE_DELETED = "message.deleted"
    const val CHAT_CREATED = "chat.created"
    const val CHAT_UPDATED = "chat.updated"
    const val CHAT_MEMBER_ADDED = "chat.member_added"
    const val CHAT_MEMBER_REMOVED = "chat.member_removed"
    const val CHAT_PINNED = "chat.pinned"
    const val CHAT_UNPINNED = "chat.unpinned"
    const val READ_UPDATED = "read.updated"
    const val TASK_CREATED = "task.created"
    const val TASK_UPDATED = "task.updated"
    const val TASK_STATUS_CHANGED = "task.status_changed"
    const val TASK_CANCELLED = "task.cancelled"
    /** Сервер v2 фактически присылает task.reopened (см. server/internal/chat/tasks.go). */
    const val TASK_REOPENED = "task.reopened"
    const val FILE_DELETED = "file.deleted"
    const val ATTACHMENT_DELETED = "attachment.deleted"

    /** Ежегодная очистка истории: в чате остаются только 10 последних сообщений. */
    const val HISTORY_PRUNED = "history.pruned"
}

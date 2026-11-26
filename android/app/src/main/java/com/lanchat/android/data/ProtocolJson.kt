package com.lanchat.android.data

import org.json.JSONArray
import org.json.JSONObject
import java.time.Instant
import java.time.LocalDateTime
import java.time.OffsetDateTime
import java.time.ZoneOffset

/**
 * Парсеры REST/WS-контракта LanChat v2 (protocol/openapi.yaml, asyncapi.yaml).
 *
 * org.json выбран, чтобы не тянуть сериализацию в Android-скелет: контракт
 * небольшой, а неизвестные поля клиент обязан игнорировать.
 */
object ProtocolJson {

    // ---------------------------------------------------------------------
    // Users / chat members
    // ---------------------------------------------------------------------

    fun parseUser(json: JSONObject): UserDto = UserDto(
        id = json.optString("id"),
        username = json.optString("username"),
        fullName = json.optString("full_name"),
        role = json.optString("role").ifBlank { "employee" },
        status = json.optString("status").ifBlank { "active" },
    )

    fun parseUserPage(json: JSONObject): UserPageDto = UserPageDto(
        // Сервер /users отдаёт "users", другие списки — "items".
        items = (json.optJSONArray("items") ?: json.optJSONArray("users"))
            .objectList()
            .map(::parseUser),
        hasMore = json.optBoolean("has_more", false),
        nextCursor = json.nullableString("next_cursor"),
    )

    fun parseChatMember(json: JSONObject): ChatMemberDto {
        val user = json.optJSONObject("user")
        return ChatMemberDto(
            userId = json.optString("user_id").ifBlank {
                user?.optString("id").orEmpty()
            },
            role = json.optString("role").ifBlank { "member" },
            lastReadSeq = json.optLong("last_read_seq", 0),
            username = user?.optString("username").orEmpty(),
            fullName = user?.optString("full_name").orEmpty(),
            userStatus = user?.optString("status").orEmpty().ifBlank { "active" },
        )
    }

    fun membersToJson(members: List<ChatMemberDto>): String {
        val array = JSONArray()
        for (member in members) {
            array.put(
                JSONObject()
                    .put("user_id", member.userId)
                    .put("role", member.role)
                    .put("last_read_seq", member.lastReadSeq)
                    .put("username", member.username)
                    .put("full_name", member.fullName)
                    .put("status", member.userStatus),
            )
        }
        return array.toString()
    }

    fun membersFromJson(value: String?): List<ChatMemberDto> {
        if (value.isNullOrBlank()) return emptyList()
        return runCatching {
            val array = JSONArray(value)
            buildList {
                for (index in 0 until array.length()) {
                    val item = array.optJSONObject(index) ?: continue
                    add(
                        ChatMemberDto(
                            userId = item.optString("user_id"),
                            role = item.optString("role").ifBlank { "member" },
                            lastReadSeq = item.optLong("last_read_seq", 0),
                            username = item.optString("username"),
                            fullName = item.optString("full_name"),
                            userStatus = item.optString("status").ifBlank { "active" },
                        ),
                    )
                }
            }
        }.getOrDefault(emptyList())
    }

    // ---------------------------------------------------------------------
    // Chats
    // ---------------------------------------------------------------------

    fun parseChat(json: JSONObject): ChatDto {
        val members = json.optJSONArray("members").objectList().map(::parseChatMember)
        val lastMessage = json.optJSONObject("last_message")?.let(::parseMessage)
        return ChatDto(
            id = json.optString("id"),
            type = json.optString("type").ifBlank { "direct" },
            title = json.nullableString("title"),
            ownerId = json.optString("owner_id"),
            members = members,
            lastMessage = lastMessage,
            lastMessageAt = parseTime(json.opt("last_message_at"))
                ?: lastMessage?.createdAt,
            unreadCount = json.optInt("unread_count", 0).coerceAtLeast(0),
            lastReadSeq = json.optLong("last_read_seq", 0),
            pinned = json.optBoolean("pinned", false),
            pinnedAt = parseTime(json.opt("pinned_at")),
            createdAt = parseTime(json.opt("created_at")) ?: 0,
            updatedAt = parseTime(json.opt("updated_at")) ?: 0,
        )
    }

    fun parseChatPage(json: JSONObject): ChatPageDto = ChatPageDto(
        items = json.optJSONArray("items").objectList().map(::parseChat),
        hasMore = json.optBoolean("has_more", false),
        nextCursor = json.nullableString("next_cursor"),
    )

    // ---------------------------------------------------------------------
    // Messages
    // ---------------------------------------------------------------------

    fun parseMessage(json: JSONObject): MessageDto = MessageDto(
        id = json.optString("id"),
        chatId = json.optString("chat_id"),
        seq = json.optLong("seq", 0),
        senderId = json.nullableString("sender_id"),
        type = json.optString("type").ifBlank { json.optString("kind") }.ifBlank { "text" },
        text = json.nullableString("text"),
        clientMsgId = json.nullableString("client_msg_id"),
        createdAt = parseTime(json.opt("created_at")) ?: 0,
        editedAt = parseTime(json.opt("edited_at")),
        deletedAt = parseTime(json.opt("deleted_at")),
        replyToId = json.nullableString("reply_to_id"),
        forwardedFromId = json.nullableString("forwarded_from_message_id")
            ?: json.nullableString("forwarded_from_id"),
        attachments = json.optJSONArray("attachments").objectList().map(::parseAttachment),
        taskId = json.nullableString("task_id"),
        task = json.optJSONObject("task")?.let(::parseTask),
    )

    fun parseAttachment(json: JSONObject): AttachmentDto = AttachmentDto(
        id = json.optString("id"),
        messageId = json.nullableString("message_id"),
        filename = json.optString("filename"),
        mime = json.optString("mime").ifBlank { "application/octet-stream" },
        size = json.optLong("size", 0),
        sha256 = json.optString("sha256"),
        kind = json.optString("kind").ifBlank { "file" },
        thumbnailAvailable = json.optBoolean("thumbnail_available", false),
        uploadedBy = json.nullableString("uploaded_by"),
        createdAt = parseTime(json.opt("created_at")) ?: 0,
        deletedAt = parseTime(json.opt("deleted_at")),
        deletedReason = json.nullableString("deleted_reason"),
        protected = json.optBoolean("protected", false),
        savedReference = json.optBoolean("saved_reference", false),
        width = json.nullableInt("width"),
        height = json.nullableInt("height"),
        durationSeconds = json.nullableDouble("duration_seconds"),
    )

    fun parseMessagePage(json: JSONObject): MessagePageDto = MessagePageDto(
        items = json.optJSONArray("items").objectList().map(::parseMessage),
        hasMore = json.optBoolean("has_more", false),
        nextCursor = json.nullableString("next_cursor"),
    )

    // ---------------------------------------------------------------------
    // Sync / snapshot
    // ---------------------------------------------------------------------

    /** Событие из REST /sync: поле type содержит тип события. */
    fun parseSyncEvent(json: JSONObject): SyncEvent? {
        val type = when (json.optString("type")) {
            "event" -> json.optString("event_type")
            else -> json.optString("type")
        }.takeIf { it.isNotBlank() } ?: return null
        return SyncEvent(
            seq = json.optLong("seq", 0),
            type = type,
            ts = parseTime(json.opt("ts")),
            data = json.optJSONObject("data") ?: JSONObject(),
        )
    }

    /** Кадр WS: только {"type":"event",...}; hello/ping/pong возвращают null. */
    fun parseWsEvent(json: JSONObject): SyncEvent? {
        if (json.optString("type") != "event") return null
        return parseSyncEvent(json)
    }

    fun parseSyncResponse(json: JSONObject): SyncResponseDto = SyncResponseDto(
        events = json.optJSONArray("events").objectList().mapNotNull(::parseSyncEvent),
        nextSeq = json.optLong("next_seq", 0),
        hasMore = json.optBoolean("has_more", false),
        serverEpoch = json.nullableString("server_epoch"),
        snapshotSeq = json.nullableLong("snapshot_seq"),
        serverTime = parseTime(json.opt("server_time")),
    )

    fun parseSnapshot(json: JSONObject): SnapshotDto = SnapshotDto(
        snapshotSeq = json.optLong("snapshot_seq", 0),
        serverEpoch = json.nullableString("server_epoch")
            ?: json.nullableString("epoch"),
        users = json.optJSONArray("users").objectList().map(::parseUser),
        chats = json.optJSONArray("chats").objectList().map(::parseChat),
        messages = json.optJSONArray("messages").objectList().map(::parseMessage),
        messageLimitPerChat = json.optInt("message_limit_per_chat", 0),
        tasks = json.optJSONArray("tasks").objectList().map(::parseTask),
    )

    fun parseChatPin(json: JSONObject): ChatPinDto = ChatPinDto(
        chatId = json.optString("chat_id"),
        userId = json.optString("user_id"),
        pinnedAt = parseTime(json.opt("pinned_at")) ?: 0,
        position = json.optInt("position", 0),
    )

    fun parseReadReceipt(json: JSONObject): ReadReceiptDto = ReadReceiptDto(
        chatId = json.optString("chat_id"),
        userId = json.optString("user_id"),
        lastReadSeq = json.optLong("last_read_seq", 0),
        readAt = parseTime(json.opt("read_at")),
    )

    /** Чаты из WS-события chat.created/chat.updated (EventChat). */
    fun parseEventChat(json: JSONObject): ChatDto = parseChat(json)

    /** Сообщение из WS-события message.created/updated (EventMessage). */
    fun parseEventMessage(json: JSONObject): MessageDto = parseMessage(json)

    // ---------------------------------------------------------------------
    // Задания
    // ---------------------------------------------------------------------

    fun parseTask(json: JSONObject): TaskDto = TaskDto(
        id = json.optString("id"),
        chatId = json.optString("chat_id"),
        sourceMessageId = json.nullableString("source_message_id"),
        creatorId = json.optString("creator_id"),
        assigneeId = json.optString("assignee_id"),
        title = json.optString("title"),
        description = json.nullableString("description"),
        priority = json.optString("priority").ifBlank { TaskPriority.NORMAL },
        dueDate = json.nullableString("due_date"),
        status = json.optString("status").ifBlank { TaskStatus.NEW },
        createdAt = parseTime(json.opt("created_at")) ?: 0,
        updatedAt = parseTime(json.opt("updated_at")) ?: 0,
        completedAt = parseTime(json.opt("completed_at")),
        cancelledAt = parseTime(json.opt("cancelled_at")),
        overdue = json.optBoolean("overdue", false),
        taskCardMessageId = json.nullableString("task_card_message_id"),
        lastEventSeq = json.optLong("last_event_seq", 0),
        attachments = json.optJSONArray("attachments").objectList().map(::parseAttachment),
        events = json.optJSONArray("events").objectList().map(::parseTaskEvent),
    )

    fun parseTaskPage(json: JSONObject): TaskPageDto = TaskPageDto(
        items = json.optJSONArray("items").objectList().map(::parseTask),
        hasMore = json.optBoolean("has_more", false),
        nextCursor = json.nullableString("next_cursor"),
    )

    fun parseTaskEvent(json: JSONObject): TaskEventDto = TaskEventDto(
        id = json.optString("id"),
        taskId = json.optString("task_id"),
        actorId = json.nullableString("actor_id"),
        type = json.optString("type"),
        fromStatus = json.nullableString("from_status"),
        toStatus = json.nullableString("to_status"),
        payload = when (val payload = json.opt("payload")) {
            null, JSONObject.NULL -> "{}"
            is JSONObject -> payload.toString()
            else -> payload.toString()
        },
        createdAt = parseTime(json.opt("created_at")) ?: 0,
    )

    fun parseTaskCreateResponse(json: JSONObject): TaskCreateResponseDto {
        val task = parseTask(json.optJSONObject("task") ?: JSONObject())
        return TaskCreateResponseDto(
            task = task,
            message = json.optJSONObject("message")?.let(::parseMessage),
            seq = json.optLong("seq", 0),
        )
    }

    /** Задание из WS-события task.created/updated (EventTask). */
    fun parseEventTask(json: JSONObject): TaskDto = parseTask(json)

    fun taskCreateBody(request: TaskCreateRequest): JSONObject {
        val body = JSONObject()
            .put("chat_id", request.chatId)
            .put("assignee_id", request.assigneeId)
            .put("title", request.title)
            .put("priority", request.priority)
        request.sourceMessageId?.takeIf { it.isNotBlank() }?.let {
            body.put("source_message_id", it)
        }
        if (request.description.isNullOrBlank()) {
            body.put("description", JSONObject.NULL)
        } else {
            body.put("description", request.description)
        }
        if (request.dueDate.isNullOrBlank()) {
            body.put("due_date", JSONObject.NULL)
        } else {
            body.put("due_date", request.dueDate)
        }
        return body
    }

    fun taskUpdateBody(request: TaskUpdateRequest): JSONObject = JSONObject()
        .put("title", request.title)
        .put(
            "description",
            if (request.description.isNullOrBlank()) JSONObject.NULL else request.description,
        )
        .put("priority", request.priority)
        .put(
            "due_date",
            if (request.dueDate.isNullOrBlank()) JSONObject.NULL else request.dueDate,
        )

    // ---------------------------------------------------------------------
    // Files / uploads / «Избранное»
    // ---------------------------------------------------------------------

    fun parseUploadSession(json: JSONObject): UploadSessionDto = UploadSessionDto(
        id = json.optString("id").ifBlank { json.optString("upload_id") },
        size = json.optLong("size", 0),
        chunkSize = json.optLong("chunk_size", UploadProtocol.DEFAULT_CHUNK_BYTES)
            .takeIf { it > 0 } ?: UploadProtocol.DEFAULT_CHUNK_BYTES,
        receivedBytes = json.optLong("received_bytes", 0),
        status = json.optString("status").ifBlank { "active" },
        expiresAt = parseTime(json.opt("expires_at")),
        attachmentId = json.nullableString("attachment_id"),
        quota = json.optJSONObject("quota")?.let(::parseUploadQuota),
    )

    fun parseUploadQuota(json: JSONObject): UploadQuotaDto = UploadQuotaDto(
        quotaBytes = json.optLong("quota_bytes", 0),
        dailyExtraQuotaBytes = json.optLong("daily_extra_quota_bytes", 0),
        effectiveToday = json.optLong("quota_effective_today", 0),
        cleanupBytes = json.optLong("cleanup_bytes", 0),
        usedBytes = json.optLong("used_bytes", 0),
        reservedBytes = json.optLong("reserved_bytes", 0),
        forceCleanupPerformed = json.optBoolean("force_cleanup_performed", false),
        freedBytes = json.optLong("freed_bytes", 0),
    )

    fun parseUploadComplete(json: JSONObject): UploadCompleteDto {
        val attachmentJson = json.optJSONObject("attachment")
        val attachment = attachmentJson?.let(::parseAttachment)
            ?: AttachmentDto(
                id = json.optString("attachment_id"),
                messageId = null,
                filename = "",
                mime = "application/octet-stream",
                size = 0,
                sha256 = "",
                kind = "file",
                thumbnailAvailable = false,
                uploadedBy = null,
                createdAt = 0,
            )
        return UploadCompleteDto(
            session = json.optJSONObject("upload")?.let(::parseUploadSession)
                ?: UploadSessionDto(
                    id = "",
                    size = attachment.size,
                    chunkSize = UploadProtocol.DEFAULT_CHUNK_BYTES,
                    receivedBytes = attachment.size,
                    status = "completed",
                    expiresAt = null,
                    attachmentId = attachment.id,
                ),
            attachment = attachment,
            reservationRetainedUntil = parseTime(json.opt("reservation_retained_until")),
        )
    }

    fun parseSavedItem(json: JSONObject): SavedItemDto = SavedItemDto(
        id = json.optString("id"),
        userId = json.optString("user_id"),
        messageId = json.nullableString("message_id"),
        attachmentId = json.nullableString("attachment_id"),
        createdAt = parseTime(json.opt("created_at")) ?: 0,
        message = json.optJSONObject("message")?.let(::parseMessage),
        attachment = json.optJSONObject("attachment")?.let(::parseAttachment),
        protected = json.optBoolean("protected", false),
        retentionNotice = json.optString("retention_notice")
            .ifBlank { SavedRetention.NOTICE },
    )

    fun parseSavedPage(json: JSONObject): SavedPageDto = SavedPageDto(
        items = json.optJSONArray("items").objectList().map(::parseSavedItem),
        hasMore = json.optBoolean("has_more", false),
        nextCursor = json.nullableString("next_cursor"),
        retentionNotice = json.optString("retention_notice")
            .ifBlank { SavedRetention.NOTICE },
    )

    fun parseSavedItemsResponse(json: JSONObject): SavedItemsResponseDto =
        SavedItemsResponseDto(
            items = json.optJSONArray("items").objectList().map(::parseSavedItem),
            retentionNotice = json.optString("retention_notice")
                .ifBlank { SavedRetention.NOTICE },
        )

    // ---------------------------------------------------------------------
    // Helpers
    // ---------------------------------------------------------------------

    fun parseTime(value: Any?): Long? {
        if (value == null || value == JSONObject.NULL) return null
        if (value is Number) {
            val raw = value.toLong()
            return if (raw in 0..9_999_999_999L) raw * 1000 else raw
        }
        val text = value.toString().trim()
        if (text.isEmpty() || text == "null") return null
        runCatching { return Instant.parse(text).toEpochMilli() }
        runCatching { return OffsetDateTime.parse(text).toInstant().toEpochMilli() }
        runCatching {
            return LocalDateTime.parse(text).toInstant(ZoneOffset.UTC).toEpochMilli()
        }
        return null
    }

    inline fun <reified T> JSONArray?.objects(): List<T> {
        if (this == null) return emptyList()
        val result = ArrayList<T>(length())
        for (index in 0 until length()) {
            val item = optJSONObject(index) ?: continue
            when (T::class) {
                JSONObject::class -> @Suppress("UNCHECKED_CAST") result.add(item as T)
                else -> Unit
            }
        }
        return result
    }

    // Отдельные перегрузки без reified-магии для читаемых вызовов.
    fun JSONArray?.objectList(): List<JSONObject> {
        if (this == null) return emptyList()
        return (0 until length()).mapNotNull { optJSONObject(it) }
    }
}

fun JSONObject.nullableString(key: String): String? {
    if (!has(key) || isNull(key)) return null
    return optString(key).takeIf { it.isNotBlank() }
}

fun JSONObject.nullableLong(key: String): Long? {
    if (!has(key) || isNull(key)) return null
    return optLong(key, 0)
}

fun JSONObject.nullableInt(key: String): Int? {
    if (!has(key) || isNull(key)) return null
    return optInt(key, 0)
}

fun JSONObject.nullableDouble(key: String): Double? {
    if (!has(key) || isNull(key)) return null
    return optDouble(key, 0.0)
}

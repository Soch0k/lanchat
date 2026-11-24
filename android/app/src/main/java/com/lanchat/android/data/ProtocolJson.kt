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
        items = json.optJSONArray("items").objectList().map(::parseUser),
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
        type = json.optString("type").ifBlank { "text" },
        text = json.nullableString("text"),
        clientMsgId = json.nullableString("client_msg_id"),
        createdAt = parseTime(json.opt("created_at")) ?: 0,
        editedAt = parseTime(json.opt("edited_at")),
        deletedAt = parseTime(json.opt("deleted_at")),
        replyToId = json.nullableString("reply_to_id"),
        forwardedFromId = json.nullableString("forwarded_from_message_id")
            ?: json.nullableString("forwarded_from_id"),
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

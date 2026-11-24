package com.lanchat.android.data

import android.content.Context
import androidx.room.withTransaction
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.ChatListRow
import com.lanchat.android.data.db.LanChatDao
import com.lanchat.android.data.db.LanChatDatabase
import com.lanchat.android.data.db.MessageEntity
import com.lanchat.android.data.db.PinEntity
import com.lanchat.android.data.db.SyncStateEntity
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map
import org.json.JSONObject
import java.util.UUID
import kotlin.math.max

/**
 * Единый источник истины для UI и ChatService.
 *
 * Все операции с серверными событиями идемпотентны: курсор last_seq двигается
 * только вперёд, сообщения вставляются по серверному id (REPLACE), а локальные
 * исходящие сопоставляются по client_msg_id. Это защищает от дублей при
 * одновременном приходе WS-события и REST-ответа.
 */
class ChatRepository(
    context: Context,
    private val db: LanChatDatabase = LanChatDatabase.get(context),
) {
    private val dao: LanChatDao = db.dao()

    // ---------------------------------------------------------------------
    // Наблюдение
    // ---------------------------------------------------------------------

    fun observeChatList(): Flow<List<ChatListRow>> = dao.observeChatList()

    fun observeChat(chatId: String): Flow<ChatEntity?> = dao.observeChat(chatId)

    fun observeMessages(chatId: String): Flow<List<MessageEntity>> =
        dao.observeMessages(chatId).map { messages ->
            // Имена отправителей не приходят в Message; подставляем из участников.
            val chat = dao.chat(chatId)
            if (chat == null) {
                messages
            } else {
                val names = ProtocolJson.membersFromJson(chat.membersJson)
                    .associate { it.userId to it.displayName }
                messages.map { message ->
                    val name = message.senderName
                        ?: message.senderId?.let { names[it] }
                    if (name == message.senderName) message else message.copy(senderName = name)
                }
            }
        }

    fun observeSyncState(): Flow<SyncStateEntity?> = dao.observeSyncState()

    suspend fun syncState(): SyncStateEntity? = dao.syncState()

    suspend fun chats(): List<ChatEntity> = dao.chats()

    suspend fun chat(chatId: String): ChatEntity? = dao.chat(chatId)

    suspend fun latestMessage(chatId: String): MessageEntity? = dao.latestMessage(chatId)

    suspend fun pin(chatId: String): PinEntity? = dao.pin(chatId)

    // ---------------------------------------------------------------------
    // Аккаунт
    // ---------------------------------------------------------------------

    /** Сбрасывает кэш при смене пользователя, не смешивая чужие сообщения. */
    suspend fun ensureAccount(userId: String) = db.withTransaction {
        val state = dao.syncState()
        if (state != null &&
            state.userId.isNotBlank() &&
            state.userId != userId
        ) {
            dao.deleteAllMessages()
            dao.deleteAllPins()
            dao.deleteAllChats()
            dao.deleteSyncState()
        }
        val current = dao.syncState()
        when {
            current == null -> dao.upsertSyncState(SyncStateEntity(userId = userId))
            current.userId != userId -> dao.upsertSyncState(current.copy(userId = userId))
        }
        Unit
    }

    suspend fun clearAll() = db.withTransaction {
        dao.deleteAllMessages()
        dao.deleteAllPins()
        dao.deleteAllChats()
        dao.deleteSyncState()
    }

    suspend fun setHelloBaseline(userId: String, serverEpoch: String?, seq: Long) {
        val state = dao.syncState()
        val updated = (state ?: SyncStateEntity(userId = userId)).copy(
            userId = userId,
            serverEpoch = serverEpoch ?: state?.serverEpoch,
            lastSeq = max(seq, state?.lastSeq ?: 0),
            lastSyncAt = System.currentTimeMillis(),
            fallbackMode = false,
        )
        dao.upsertSyncState(updated)
    }

    suspend fun markFallback(userId: String, serverEpoch: String?) {
        dao.upsertSyncState(
            SyncStateEntity(
                userId = userId,
                serverEpoch = serverEpoch,
                lastSeq = 0,
                lastSyncAt = System.currentTimeMillis(),
                fallbackMode = true,
            ),
        )
    }

    suspend fun resetForSnapshot(userId: String) = db.withTransaction {
        dao.deleteSentMessages()
        dao.deleteAllPins()
        dao.deleteChatsWithoutPendingMessages()
        dao.upsertSyncState(
            SyncStateEntity(
                userId = userId,
                serverEpoch = null,
                lastSeq = 0,
                lastSyncAt = null,
                fallbackMode = false,
            ),
        )
        Unit
    }

    // ---------------------------------------------------------------------
    // Чаты с сервера
    // ---------------------------------------------------------------------

    suspend fun upsertChats(chats: List<ChatDto>, myUserId: String) = db.withTransaction {
        for (dto in chats) {
            upsertChatInternal(dto, myUserId)
        }
        Unit
    }

    /** История, полученная через /chats/{id}/messages (fallback без snapshot). */
    suspend fun upsertServerMessages(messages: List<MessageDto>, myUserId: String) =
        db.withTransaction {
            for (dto in messages) {
                if (dto.id.isBlank() || dto.chatId.isBlank()) continue
                dto.clientMsgId?.let { dao.deletePendingByClientMsgId(it) }
                val chat = dao.chat(dto.chatId)
                dao.insertMessage(
                    dto.toEntity(
                        senderName = chat?.memberName(dto.senderId),
                    ),
                )
            }
            for (chat in dao.chats()) {
                refreshPreview(chat.id)
            }
            Unit
        }

    private suspend fun upsertChatInternal(dto: ChatDto, myUserId: String) {
        if (dto.id.isBlank()) return
        val existing = dao.chat(dto.id)
        val entity = mergeChat(dto, existing, myUserId)
        dao.upsertChat(entity)

        val existingPin = dao.pin(dto.id)
        if (dto.pinned) {
            dao.upsertPin(
                PinEntity(
                    chatId = dto.id,
                    userId = myUserId,
                    pinnedAt = dto.pinnedAt ?: existingPin?.pinnedAt ?: System.currentTimeMillis(),
                    position = existingPin?.position ?: 0,
                ),
            )
        } else if (existingPin != null) {
            dao.deletePin(dto.id)
        }
    }

    private fun mergeChat(
        dto: ChatDto,
        existing: ChatEntity?,
        myUserId: String,
    ): ChatEntity {
        val membersJson = if (dto.members.isEmpty()) {
            existing?.membersJson ?: "[]"
        } else {
            ProtocolJson.membersToJson(dto.members)
        }
        val counterpart = dto.members.firstOrNull { it.userId != myUserId }
        val localHasNewerPreview = existing != null &&
            existing.lastMessageAt != null &&
            (dto.lastMessageAt == null || existing.lastMessageAt > dto.lastMessageAt)
        val pendingRead = existing != null && existing.lastReadSeq > dto.lastReadSeq
        val lastReadSeq = max(dto.lastReadSeq, existing?.lastReadSeq ?: 0)
        val preview = if (localHasNewerPreview) existing else null

        return ChatEntity(
            id = dto.id,
            type = dto.type.ifBlank { existing?.type ?: ChatEntity.TYPE_DIRECT },
            title = dto.title ?: existing?.title,
            ownerId = dto.ownerId.ifBlank { existing?.ownerId.orEmpty() },
            membersJson = membersJson,
            counterpartId = counterpart?.userId ?: existing?.counterpartId,
            counterpartName = counterpart?.displayName?.takeIf { it.isNotBlank() }
                ?: existing?.counterpartName,
            unreadCount = when {
                pendingRead -> existing.unreadCount
                else -> dto.unreadCount.coerceAtLeast(0)
            },
            lastReadSeq = lastReadSeq,
            serverLastReadSeq = dto.lastReadSeq,
            lastMessageId = preview?.lastMessageId ?: dto.lastMessage?.id,
            lastMessageText = preview?.lastMessageText ?: dto.lastMessage?.text,
            lastMessageSenderId = preview?.lastMessageSenderId ?: dto.lastMessage?.senderId,
            lastMessageAt = preview?.lastMessageAt ?: dto.lastMessageAt,
            lastMessageSeq = preview?.lastMessageSeq ?: (dto.lastMessage?.seq ?: 0),
            lastMessageDeleted = preview?.lastMessageDeleted
                ?: (dto.lastMessage?.deletedAt != null),
            createdAt = existing?.createdAt?.takeIf { it > 0 } ?: dto.createdAt,
            updatedAt = max(
                dto.updatedAt,
                existing?.updatedAt ?: 0,
            ),
        )
    }

    /** Событие chat.created/chat.updated: не затирает unread и превью. */
    private suspend fun applyChatEvent(data: JSONObject, myUserId: String) {
        val json = data.optJSONObject("chat") ?: return
        val dto = ProtocolJson.parseEventChat(json)
        if (dto.id.isBlank()) return
        val existing = dao.chat(dto.id)
        val partial = if (existing == null) {
            mergeChat(dto, null, myUserId)
        } else {
            existing.copy(
                type = dto.type.ifBlank { existing.type },
                title = dto.title ?: existing.title,
                ownerId = dto.ownerId.ifBlank { existing.ownerId },
                membersJson = if (dto.members.isEmpty()) {
                    existing.membersJson
                } else {
                    ProtocolJson.membersToJson(dto.members)
                },
                counterpartId = dto.members.firstOrNull { it.userId != myUserId }?.userId
                    ?: existing.counterpartId,
                counterpartName = dto.members.firstOrNull { it.userId != myUserId }
                    ?.displayName?.takeIf { it.isNotBlank() }
                    ?: existing.counterpartName,
                updatedAt = max(existing.updatedAt, dto.updatedAt),
            )
        }
        dao.upsertChat(partial)

        if (dto.pinned) {
            val pin = dao.pin(dto.id)
            dao.upsertPin(
                PinEntity(
                    chatId = dto.id,
                    userId = myUserId,
                    pinnedAt = dto.pinnedAt ?: pin?.pinnedAt ?: System.currentTimeMillis(),
                    position = pin?.position ?: 0,
                ),
            )
        }
    }

    // ---------------------------------------------------------------------
    // Snapshot
    // ---------------------------------------------------------------------

    suspend fun replaceWithSnapshot(snapshot: SnapshotDto, myUserId: String) =
        db.withTransaction {
            // Прочтения, которые ещё не подтверждены сервером, переживают snapshot.
            val pendingReads = dao.chatsWithPendingReads(limit = 500)
                .associate { it.id to it.lastReadSeq }

            dao.deleteSentMessages()
            dao.deleteAllPins()
            dao.deleteChatsWithoutPendingMessages()

            for (dto in snapshot.chats) {
                upsertChatInternal(dto, myUserId)
            }

            val names = snapshot.users.associate { it.id to it.displayName }
            for (dto in snapshot.messages) {
                if (dto.id.isBlank()) continue
                dto.clientMsgId?.let { dao.deletePendingByClientMsgId(it) }
                val chat = dao.chat(dto.chatId)
                dao.insertMessage(
                    dto.toEntity(
                        senderName = names[dto.senderId]
                            ?: chat?.memberName(dto.senderId),
                    ),
                )
            }

            for ((chatId, readSeq) in pendingReads) {
                val chat = dao.chat(chatId) ?: continue
                if (readSeq > chat.lastReadSeq) {
                    dao.upsertChat(
                        chat.copy(
                            lastReadSeq = readSeq,
                            unreadCount = dao.countServerUnread(chatId, readSeq, myUserId),
                        ),
                    )
                }
            }

            // Локальные pending сохраняем, но превью пересчитываем после вставки.
            for (chat in dao.chats()) {
                refreshPreview(chat.id)
            }

            dao.upsertSyncState(
                SyncStateEntity(
                    userId = myUserId,
                    serverEpoch = snapshot.serverEpoch,
                    lastSeq = snapshot.snapshotSeq,
                    lastSyncAt = System.currentTimeMillis(),
                    fallbackMode = false,
                ),
            )
            Unit
        }

    // ---------------------------------------------------------------------
    // События /sync и WS
    // ---------------------------------------------------------------------

    suspend fun applyEvents(
        events: List<SyncEvent>,
        myUserId: String,
        nextSeq: Long,
        serverEpoch: String?,
    ): ApplyEventsResult = db.withTransaction {
        val state = dao.syncState()
        var cursor = state?.lastSeq ?: 0
        var applied = 0
        for (event in events.sortedBy { it.seq }) {
            if (event.seq <= cursor) continue
            applyEventInternal(event, myUserId)
            cursor = max(cursor, event.seq)
            applied += 1
        }
        val newCursor = max(cursor, nextSeq)
        dao.upsertSyncState(
            (state ?: SyncStateEntity(userId = myUserId)).copy(
                userId = myUserId,
                serverEpoch = serverEpoch ?: state?.serverEpoch,
                lastSeq = newCursor,
                lastSyncAt = System.currentTimeMillis(),
                fallbackMode = false,
            ),
        )
        ApplyEventsResult(lastSeq = newCursor, applied = applied)
    }

    suspend fun applyWsEvent(event: SyncEvent, myUserId: String): WsApplyResult =
        db.withTransaction {
            val state = dao.syncState()
            val cursor = state?.lastSeq ?: 0
            if (event.seq <= cursor) {
                return@withTransaction WsApplyResult(
                    applied = false,
                    duplicate = true,
                    gapBefore = false,
                    type = event.type,
                )
            }
            val gapBefore = cursor > 0 && event.seq > cursor + 1
            if (gapBefore) {
                // Не двигаем курсор и не применяем событие: /sync с прежнего
                // last_seq заберёт и пропущенные, и это событие. Иначе разрыв
                // между старым курсором и seq события потерялся бы навсегда.
                return@withTransaction WsApplyResult(
                    applied = false,
                    duplicate = false,
                    gapBefore = true,
                    type = event.type,
                )
            }
            applyEventInternal(event, myUserId)
            dao.upsertSyncState(
                (state ?: SyncStateEntity(userId = myUserId)).copy(
                    userId = myUserId,
                    lastSeq = event.seq,
                    lastSyncAt = System.currentTimeMillis(),
                ),
            )
            WsApplyResult(
                applied = true,
                duplicate = false,
                gapBefore = gapBefore,
                type = event.type,
            )
        }

    private suspend fun applyEventInternal(event: SyncEvent, myUserId: String) {
        when (event.type) {
            EventTypes.MESSAGE_CREATED -> {
                val messageJson = event.data.optJSONObject("message") ?: return
                applyMessageCreated(ProtocolJson.parseEventMessage(messageJson), myUserId)
            }

            EventTypes.MESSAGE_UPDATED -> {
                val messageJson = event.data.optJSONObject("message") ?: return
                applyMessageUpdated(ProtocolJson.parseEventMessage(messageJson), myUserId)
            }

            EventTypes.MESSAGE_DELETED -> {
                val messageId = event.data.optString("message_id")
                if (messageId.isNotBlank()) {
                    val deletedAt = ProtocolJson.parseTime(event.data.opt("deleted_at"))
                        ?: System.currentTimeMillis()
                    dao.markMessageDeleted(messageId, deletedAt)
                    val chatId = event.data.optString("chat_id")
                    val chat = if (chatId.isNotBlank()) dao.chat(chatId) else null
                    if (chat != null && chat.lastMessageId == messageId) {
                        dao.upsertChat(
                            chat.copy(
                                lastMessageDeleted = true,
                                lastMessageText = null,
                                updatedAt = max(chat.updatedAt, deletedAt),
                            ),
                        )
                    }
                }
            }

            EventTypes.CHAT_CREATED,
            EventTypes.CHAT_UPDATED,
            -> applyChatEvent(event.data, myUserId)

            EventTypes.CHAT_MEMBER_REMOVED -> {
                val chatId = event.data.optString("chat_id")
                val userId = event.data.optString("user_id")
                if (chatId.isNotBlank() && userId == myUserId) {
                    dao.deletePin(chatId)
                    dao.deleteAllMessagesForChat(chatId)
                    dao.deleteChat(chatId)
                }
            }

            EventTypes.CHAT_PINNED -> {
                val chatId = event.data.optString("chat_id")
                val userId = event.data.optString("user_id")
                if (chatId.isNotBlank() && (myUserId.isBlank() || userId == myUserId)) {
                    dao.upsertPin(
                        PinEntity(
                            chatId = chatId,
                            userId = userId.ifBlank { myUserId },
                            pinnedAt = ProtocolJson.parseTime(event.data.opt("pinned_at"))
                                ?: System.currentTimeMillis(),
                            position = event.data.optInt("position", 0),
                        ),
                    )
                }
            }

            EventTypes.CHAT_UNPINNED -> {
                val chatId = event.data.optString("chat_id")
                val userId = event.data.optString("user_id")
                if (chatId.isNotBlank() && (myUserId.isBlank() || userId == myUserId)) {
                    dao.deletePin(chatId)
                }
            }

            EventTypes.READ_UPDATED -> applyReadUpdated(event.data, myUserId)

            else -> Unit // tasks/files/presence пока не кэшируются
        }
    }

    private suspend fun applyMessageCreated(dto: MessageDto, myUserId: String) {
        if (dto.id.isBlank() || dto.chatId.isBlank()) return
        val alreadyKnown = dao.message(dto.id) != null
        val chat = dao.chat(dto.chatId)
        val senderName = chat?.memberName(dto.senderId)
        dto.clientMsgId?.let { dao.deletePendingByClientMsgId(it) }
        dao.insertMessage(dto.toEntity(senderName = senderName))

        if (chat == null) {
            dao.upsertChat(placeholderChat(dto, myUserId))
            return
        }

        val isIncoming = dto.senderId != null && dto.senderId != myUserId
        val unreadCount = if (!alreadyKnown && isIncoming && dto.seq > chat.lastReadSeq) {
            chat.unreadCount + 1
        } else {
            chat.unreadCount
        }
        val previewIsNewer = chat.lastMessageId == null ||
            chat.lastMessageId.startsWith(LOCAL_PREFIX) ||
            dto.seq >= chat.lastMessageSeq
        val updated = if (previewIsNewer) {
            chat.copy(
                unreadCount = unreadCount,
                lastMessageId = dto.id,
                lastMessageText = dto.text,
                lastMessageSenderId = dto.senderId,
                lastMessageAt = dto.createdAt,
                lastMessageSeq = max(dto.seq, chat.lastMessageSeq),
                lastMessageDeleted = dto.deletedAt != null,
                updatedAt = max(chat.updatedAt, dto.createdAt),
            )
        } else {
            chat.copy(unreadCount = unreadCount)
        }
        dao.upsertChat(updated)
    }

    private suspend fun applyMessageUpdated(dto: MessageDto, myUserId: String) {
        if (dto.id.isBlank() || dto.chatId.isBlank()) return
        val chat = dao.chat(dto.chatId)
        dto.clientMsgId?.let { dao.deletePendingByClientMsgId(it) }
        dao.insertMessage(dto.toEntity(senderName = chat?.memberName(dto.senderId)))
        if (chat != null && chat.lastMessageId == dto.id) {
            dao.upsertChat(
                chat.copy(
                    lastMessageText = dto.text,
                    lastMessageDeleted = dto.deletedAt != null,
                    lastMessageAt = dto.createdAt,
                    updatedAt = max(chat.updatedAt, dto.editedAt ?: dto.createdAt),
                ),
            )
        }
    }

    private suspend fun applyReadUpdated(data: JSONObject, myUserId: String) {
        val chatId = data.optString("chat_id")
        val userId = data.optString("user_id")
        if (chatId.isBlank()) return
        if (myUserId.isNotBlank() && userId.isNotBlank() && userId != myUserId) return
        val chat = dao.chat(chatId) ?: return
        val lastReadSeq = data.optLong("last_read_seq", 0)
        if (lastReadSeq <= chat.lastReadSeq && lastReadSeq <= chat.serverLastReadSeq) return
        val effective = max(lastReadSeq, chat.lastReadSeq)
        val unread = dao.countServerUnread(chatId, effective, myUserId)
        dao.upsertChat(
            chat.copy(
                lastReadSeq = effective,
                serverLastReadSeq = max(chat.serverLastReadSeq, lastReadSeq),
                unreadCount = unread,
                updatedAt = max(chat.updatedAt, System.currentTimeMillis()),
            ),
        )
    }

    private fun placeholderChat(dto: MessageDto, myUserId: String): ChatEntity {
        val now = max(dto.createdAt, System.currentTimeMillis())
        return ChatEntity(
            id = dto.chatId,
            type = ChatEntity.TYPE_DIRECT,
            title = null,
            ownerId = "",
            membersJson = "[]",
            counterpartId = dto.senderId?.takeIf { it != myUserId },
            counterpartName = null,
            unreadCount = if (dto.senderId != myUserId) 1 else 0,
            lastMessageId = dto.id,
            lastMessageText = dto.text,
            lastMessageSenderId = dto.senderId,
            lastMessageAt = dto.createdAt,
            lastMessageSeq = dto.seq,
            lastMessageDeleted = dto.deletedAt != null,
            createdAt = now,
            updatedAt = now,
        )
    }

    // ---------------------------------------------------------------------
    // Outbox
    // ---------------------------------------------------------------------

    suspend fun enqueueOutgoing(chatId: String, text: String, myUserId: String): MessageEntity {
        require(text.isNotBlank()) { "Пустое сообщение" }
        require(text.length <= MAX_TEXT_LENGTH) {
            "Сообщение слишком длинное (максимум $MAX_TEXT_LENGTH символов)"
        }
        val clientMsgId = UUID.randomUUID().toString()
        val localId = LOCAL_PREFIX + clientMsgId
        val now = System.currentTimeMillis()
        val message = MessageEntity(
            id = localId,
            chatId = chatId,
            seq = 0,
            senderId = myUserId,
            type = "text",
            text = text,
            createdAt = now,
            clientMsgId = clientMsgId,
            localStatus = MessageEntity.STATUS_PENDING,
        )
        db.withTransaction {
            val chat = dao.chat(chatId) ?: throw IllegalArgumentException("Чат не найден")
            dao.insertMessage(message)
            dao.upsertChat(
                chat.copy(
                    lastMessageId = localId,
                    lastMessageText = text,
                    lastMessageSenderId = myUserId,
                    lastMessageAt = now,
                    lastMessageSeq = 0,
                    lastMessageDeleted = false,
                    updatedAt = now,
                ),
            )
        }
        return message
    }

    suspend fun pendingOutbox(limit: Int = 50): List<MessageEntity> =
        dao.pendingOutbox(limit)

    suspend fun markSending(messageId: String) {
        dao.setMessageStatus(messageId, MessageEntity.STATUS_SENDING, null)
    }

    suspend fun markOutboxFailed(messageId: String, error: String) {
        dao.setMessageStatus(messageId, MessageEntity.STATUS_FAILED, error)
    }

    suspend fun markOutboxPending(messageId: String) {
        dao.setMessageStatus(messageId, MessageEntity.STATUS_PENDING, null)
    }

    /** Ответ REST (201/200) заменяет локальную строку, не создавая дубль. */
    suspend fun confirmSent(
        dto: MessageDto,
        myUserId: String,
        clientMsgId: String? = dto.clientMsgId,
    ) = db.withTransaction {
        if (dto.id.isBlank() || dto.chatId.isBlank()) return@withTransaction
        val chat = dao.chat(dto.chatId)
        clientMsgId?.let {
            dao.deletePendingByClientMsgId(it)
            dao.deleteMessage(LOCAL_PREFIX + it)
        }
        dto.clientMsgId?.let { dao.deletePendingByClientMsgId(it) }
        dao.insertMessage(dto.toEntity(senderName = chat?.memberName(dto.senderId)))
        if (chat != null) {
            val previewIsNewer = chat.lastMessageId == null ||
                chat.lastMessageId.startsWith(LOCAL_PREFIX) ||
                chat.lastMessageSeq == 0L ||
                dto.seq >= chat.lastMessageSeq
            if (previewIsNewer) {
                dao.upsertChat(
                    chat.copy(
                        lastMessageId = dto.id,
                        lastMessageText = dto.text,
                        lastMessageSenderId = dto.senderId,
                        lastMessageAt = dto.createdAt,
                        lastMessageSeq = max(dto.seq, chat.lastMessageSeq),
                        lastMessageDeleted = dto.deletedAt != null,
                        updatedAt = max(chat.updatedAt, dto.createdAt),
                    ),
                )
            }
        }
        Unit
    }

    // ---------------------------------------------------------------------
    // Прочтение
    // ---------------------------------------------------------------------

    suspend fun markReadLocal(chatId: String, seq: Long, myUserId: String) {
        if (seq <= 0) return
        val chat = dao.chat(chatId) ?: return
        val target = max(seq, chat.lastReadSeq)
        val unread = dao.countUnread(chatId, target, myUserId)
        dao.upsertChat(
            chat.copy(
                lastReadSeq = target,
                unreadCount = unread,
                updatedAt = System.currentTimeMillis(),
            ),
        )
    }

    suspend fun pendingReads(limit: Int = 100): List<ChatEntity> =
        dao.chatsWithPendingReads(limit)

    suspend fun markReadSynced(chatId: String, seq: Long) {
        val chat = dao.chat(chatId) ?: return
        dao.upsertChat(
            chat.copy(
                serverLastReadSeq = max(chat.serverLastReadSeq, seq),
                lastReadSeq = max(chat.lastReadSeq, seq),
            ),
        )
    }

    // ---------------------------------------------------------------------
    // Закрепления
    // ---------------------------------------------------------------------

    suspend fun setPin(chatId: String, userId: String, pinnedAt: Long, position: Int) {
        dao.upsertPin(
            PinEntity(
                chatId = chatId,
                userId = userId,
                pinnedAt = pinnedAt,
                position = position,
            ),
        )
    }

    suspend fun removePin(chatId: String) {
        dao.deletePin(chatId)
    }

    // ---------------------------------------------------------------------
    // Внутренние помощники
    // ---------------------------------------------------------------------

    private suspend fun refreshPreview(chatId: String) {
        val chat = dao.chat(chatId) ?: return
        val message = dao.latestMessage(chatId) ?: return
        val previewIsNewer = message.seq == 0L ||
            chat.lastMessageSeq == 0L ||
            message.seq >= chat.lastMessageSeq
        if (!previewIsNewer) return
        dao.upsertChat(
            chat.copy(
                lastMessageId = message.id,
                lastMessageText = message.text,
                lastMessageSenderId = message.senderId,
                lastMessageAt = message.createdAt,
                lastMessageSeq = max(message.seq, chat.lastMessageSeq),
                lastMessageDeleted = message.deletedAt != null,
            ),
        )
    }

    data class ApplyEventsResult(
        val lastSeq: Long,
        val applied: Int,
    )

    data class WsApplyResult(
        val applied: Boolean,
        val duplicate: Boolean,
        val gapBefore: Boolean,
        val type: String,
    )

    companion object {
        const val LOCAL_PREFIX = "local:"
        const val MAX_TEXT_LENGTH = 10_000
    }
}

fun ChatEntity.memberName(userId: String?): String? {
    if (userId == null) return null
    return ProtocolJson.membersFromJson(membersJson)
        .firstOrNull { it.userId == userId }
        ?.displayName
        ?.takeIf { it.isNotBlank() }
}

internal fun MessageDto.toEntity(
    senderName: String?,
    localStatus: String = MessageEntity.STATUS_SENT,
): MessageEntity = MessageEntity(
    id = id,
    chatId = chatId,
    seq = seq,
    senderId = senderId,
    senderName = senderName,
    type = type.ifBlank { "text" },
    text = text,
    createdAt = createdAt,
    editedAt = editedAt,
    deletedAt = deletedAt,
    clientMsgId = clientMsgId,
    replyToId = replyToId,
    forwardedFromId = forwardedFromId,
    localStatus = localStatus,
)

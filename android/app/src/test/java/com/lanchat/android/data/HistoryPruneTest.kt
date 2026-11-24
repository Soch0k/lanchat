package com.lanchat.android.data

import android.content.Context
import androidx.room.Room
import androidx.test.core.app.ApplicationProvider
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.LanChatDatabase
import com.lanchat.android.data.db.MessageEntity
import kotlinx.coroutines.runBlocking
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * Ежегодная очистка истории: сервер оставляет в каждом чате 10 последних
 * сообщений и присылает `history.pruned` `{chat_id,count,year}`. Android
 * должен удалить старые строки Room, обновить превью списка чатов и не
 * потерять локальный outbox. Событие приходит и по WS, и через /sync.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class HistoryPruneTest {

    private lateinit var db: LanChatDatabase
    private lateinit var repository: ChatRepository
    private val me = "me"

    @Before
    fun setUp() = runBlocking {
        val context = ApplicationProvider.getApplicationContext<Context>()
        db = Room.inMemoryDatabaseBuilder(context, LanChatDatabase::class.java)
            .allowMainThreadQueries()
            .build()
        repository = ChatRepository(context, db)
        repository.ensureAccount(me)
        repository.upsertChats(listOf(chatDto()), me)
        repository.setHelloBaseline(me, "epoch-1", 100)
    }

    @After
    fun tearDown() {
        db.close()
    }

    @Test
    fun wsHistoryPrunedKeepsTenNewestMessagesAndRefreshesPreview() = runBlocking {
        repository.upsertServerMessages(fifteenMessages(), me)
        repository.markReadLocal("c1", 5, me)

        // Испорченное/устаревшее превью: после очистки оно должно пересчитаться.
        val before = repository.chat("c1")!!
        db.dao().upsertChat(
            before.copy(lastMessageId = "msg-1", lastMessageText = "Старое", lastMessageSeq = 1),
        )
        assertEquals("msg-1", repository.chat("c1")!!.lastMessageId)

        val result = repository.applyWsEvent(pruneEvent(seq = 101), me)

        assertTrue(result.applied)
        val messages = db.dao().messages("c1")
        assertEquals(10, messages.size)
        assertEquals(
            (6L..15L).map { "msg-$it" },
            messages.map { it.id },
        )
        // Строка старого сообщения удалена вместе с метаданными вложения.
        assertNull(db.dao().message("msg-1"))
        assertTrue(db.dao().messagesContainingAttachment("att-1").isEmpty())

        val chat = repository.chat("c1")!!
        assertEquals("msg-15", chat.lastMessageId)
        assertEquals("Сообщение 15", chat.lastMessageText)
        assertEquals(15L, chat.lastMessageSeq)
        assertEquals(15_000L, chat.lastMessageAt)
        // Прочитано по seq 5; в чате остались seq 6..15 от собеседника.
        assertEquals(10, chat.unreadCount)
        assertEquals(5L, chat.lastReadSeq)
    }

    @Test
    fun syncHistoryPrunedKeepsTenNewestAndAdvancesCursor() = runBlocking {
        repository.upsertServerMessages(fifteenMessages(), me)

        val event = pruneEvent(seq = 101)
        val first = repository.applyEvents(
            events = listOf(event),
            myUserId = me,
            nextSeq = 101,
            serverEpoch = "epoch-1",
        )

        assertEquals(1, first.applied)
        assertEquals(101, first.lastSeq)
        assertEquals(101, repository.syncState()!!.lastSeq)
        assertEquals(10, db.dao().messages("c1").size)
        assertEquals("msg-15", repository.chat("c1")!!.lastMessageId)

        // Повторная доставка того же события (REST+WS) ничего не ломает.
        val replay = repository.applyEvents(
            events = listOf(event),
            myUserId = me,
            nextSeq = 101,
            serverEpoch = "epoch-1",
        )
        assertEquals(0, replay.applied)
        assertEquals(10, db.dao().messages("c1").size)

        // Новое сообщение после очистки снова попадает в ленту и превью.
        val next = repository.applyEvents(
            events = listOf(
                event(
                    seq = 102,
                    type = "message.created",
                    data = """
                    {"message":{"id":"msg-16","chat_id":"c1","seq":16,
                     "sender_id":"other","type":"text","text":"После очистки",
                     "created_at":"2026-01-01T00:00:16Z"}}
                    """,
                ),
            ),
            myUserId = me,
            nextSeq = 102,
            serverEpoch = "epoch-1",
        )
        assertEquals(1, next.applied)
        assertEquals(11, db.dao().messages("c1").size)
        assertEquals("msg-16", repository.chat("c1")!!.lastMessageId)
    }

    @Test
    fun historyPrunedDoesNotDropLocalOutbox() = runBlocking {
        repository.upsertServerMessages(fifteenMessages(), me)
        val pending = repository.enqueueOutgoing("c1", "Не отправлено", me)

        repository.applyWsEvent(pruneEvent(seq = 101), me)

        val messages = db.dao().messages("c1")
        // 10 серверных + локальное PENDING; старые sent-строки удалены.
        assertEquals(11, messages.size)
        val local = messages.single { it.id == pending.id }
        assertEquals(MessageEntity.STATUS_PENDING, local.localStatus)
        assertNotNull(messages.firstOrNull { it.id == "msg-6" })
        assertNull(messages.firstOrNull { it.id == "msg-5" })
    }

    private fun fifteenMessages(): List<MessageDto> = (1..15).map { index ->
        MessageDto(
            id = "msg-$index",
            chatId = "c1",
            seq = index.toLong(),
            senderId = "other",
            type = "text",
            text = "Сообщение $index",
            clientMsgId = null,
            createdAt = index * 1_000L,
            editedAt = null,
            deletedAt = null,
            replyToId = null,
            forwardedFromId = null,
            attachments = if (index == 1) listOf(attachment()) else emptyList(),
        )
    }

    private fun attachment(): AttachmentDto = AttachmentDto(
        id = "att-1",
        messageId = "msg-1",
        filename = "старый.pdf",
        mime = "application/pdf",
        size = 1024,
        sha256 = "a".repeat(64),
        kind = "document",
        thumbnailAvailable = false,
        uploadedBy = "other",
        createdAt = 1_000,
    )

    private fun pruneEvent(seq: Long): SyncEvent = event(
        seq = seq,
        type = "history.pruned",
        data = """{"chat_id":"c1","count":5,"year":2026}""",
    )

    private fun event(seq: Long, type: String, data: String): SyncEvent {
        val json = JSONObject()
            .put("type", "event")
            .put("seq", seq)
            .put("event_type", type)
            .put("data", JSONObject(data.trimIndent()))
        return ProtocolJson.parseWsEvent(json)!!
    }

    private fun chatDto(): ChatDto = ChatDto(
        id = "c1",
        type = ChatEntity.TYPE_DIRECT,
        title = "Чат",
        ownerId = me,
        members = listOf(
            ChatMemberDto(me, "member", 0, "me", "Я"),
            ChatMemberDto("other", "member", 0, "other", "Собеседник"),
        ),
        lastMessage = null,
        lastMessageAt = null,
        unreadCount = 0,
        lastReadSeq = 0,
        pinned = false,
        pinnedAt = null,
        createdAt = 1,
        updatedAt = 1,
    )
}

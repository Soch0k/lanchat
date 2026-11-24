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
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class SyncMergeTest {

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
    fun restAndWsUseSameCursorWithoutDuplicates() = runBlocking {
        val event = event(
            101,
            "message.created",
            """
            {"message":{"id":"srv-1","chat_id":"c1","seq":7,"sender_id":"other",
             "type":"text","text":"Привет","created_at":"2026-11-23T09:12:30Z"}}
            """,
        )

        val ws = repository.applyWsEvent(event, me)
        assertTrue(ws.applied)
        assertFalse(ws.duplicate)

        val rest = repository.applyEvents(listOf(event), me, nextSeq = 101, serverEpoch = "epoch-1")
        assertEquals(0, rest.applied)

        val again = repository.applyWsEvent(event, me)
        assertTrue(again.duplicate)

        assertEquals(1, db.dao().messages("c1").count { it.id == "srv-1" })
        val chat = repository.chat("c1")!!
        assertEquals(1, chat.unreadCount)
        assertEquals("srv-1", chat.lastMessageId)
        assertEquals(101, repository.syncState()!!.lastSeq)
    }

    @Test
    fun appliedMessageEventIncrementsUnreadOnlyOnce() = runBlocking {
        val first = event(
            101,
            "message.created",
            """
            {"message":{"id":"srv-1","chat_id":"c1","seq":7,"sender_id":"other",
             "type":"text","text":"Первое","created_at":"2026-11-23T09:12:30Z"}}
            """,
        )
        val second = event(
            102,
            "message.created",
            """
            {"message":{"id":"srv-2","chat_id":"c1","seq":8,"sender_id":"other",
             "type":"text","text":"Второе","created_at":"2026-11-23T09:13:30Z"}}
            """,
        )

        repository.applyEvents(listOf(first, second), me, nextSeq = 102, serverEpoch = "epoch-1")
        repository.applyEvents(listOf(first, second), me, nextSeq = 102, serverEpoch = "epoch-1")

        val chat = repository.chat("c1")!!
        assertEquals(2, chat.unreadCount)
        assertEquals(2, db.dao().messages("c1").count { it.seq > 0 })
    }

    @Test
    fun wsGapIsNotAppliedAndWaitsForCatchUp() = runBlocking {
        val event = event(
            105,
            "message.created",
            """
            {"message":{"id":"srv-gap","chat_id":"c1","seq":9,"sender_id":"other",
             "type":"text","text":"После разрыва","created_at":"2026-11-23T09:20:00Z"}}
            """,
        )

        val result = repository.applyWsEvent(event, me)

        assertTrue(result.gapBefore)
        assertFalse(result.applied)
        assertEquals(100, repository.syncState()!!.lastSeq)
        assertNull(db.dao().message("srv-gap"))
        assertEquals(0, repository.chat("c1")!!.unreadCount)
    }

    @Test
    fun localReadIsQueuedUntilServerConfirms() = runBlocking {
        repository.applyWsEvent(
            event(
                101,
                "message.created",
                """
                {"message":{"id":"srv-1","chat_id":"c1","seq":7,"sender_id":"other",
                 "type":"text","text":"Привет","created_at":"2026-11-23T09:12:30Z"}}
                """,
            ),
            me,
        )

        repository.markReadLocal("c1", 7, me)
        val chat = repository.chat("c1")!!
        assertEquals(0, chat.unreadCount)
        assertEquals(7, chat.lastReadSeq)
        assertTrue(repository.pendingReads().any { it.id == "c1" })

        repository.markReadSynced("c1", 7)
        assertTrue(repository.pendingReads().none { it.id == "c1" })
    }

    @Test
    fun messageDeletedAndChatPinsAreMerged() = runBlocking {
        repository.applyWsEvent(
            event(
                101,
                "message.created",
                """
                {"message":{"id":"srv-1","chat_id":"c1","seq":7,"sender_id":"other",
                 "type":"text","text":"Удалить","created_at":"2026-11-23T09:12:30Z"}}
                """,
            ),
            me,
        )

        repository.applyWsEvent(
            event(
                102,
                "message.deleted",
                """
                {"message_id":"srv-1","chat_id":"c1",
                 "deleted_at":"2026-11-23T09:14:00Z","reason":"author"}
                """,
            ),
            me,
        )
        val message = db.dao().message("srv-1")!!
        assertNotNull(message.deletedAt)
        assertTrue(repository.chat("c1")!!.lastMessageDeleted)

        repository.applyWsEvent(
            event(
                103,
                "chat.pinned",
                """
                {"chat_id":"c1","user_id":"me",
                 "pinned_at":"2026-11-23T09:15:00Z","position":1}
                """,
            ),
            me,
        )
        assertNotNull(repository.pin("c1"))

        repository.applyWsEvent(
            event(104, "chat.unpinned", """{"chat_id":"c1","user_id":"me"}"""),
            me,
        )
        assertNull(repository.pin("c1"))
    }

    @Test
    fun readEventUpdatesLocalUnread() = runBlocking {
        repository.applyWsEvent(
            event(
                101,
                "message.created",
                """
                {"message":{"id":"srv-1","chat_id":"c1","seq":7,"sender_id":"other",
                 "type":"text","text":"Привет","created_at":"2026-11-23T09:12:30Z"}}
                """,
            ),
            me,
        )
        assertEquals(1, repository.chat("c1")!!.unreadCount)

        repository.applyWsEvent(
            event(
                102,
                "read.updated",
                """
                {"chat_id":"c1","user_id":"me","last_read_seq":7,
                 "read_at":"2026-11-23T09:16:00Z"}
                """,
            ),
            me,
        )
        val chat = repository.chat("c1")!!
        assertEquals(7, chat.lastReadSeq)
        assertEquals(0, chat.unreadCount)
    }

    @Test
    fun snapshotResetKeepsOutboxButDropsServerHistory() = runBlocking {
        repository.applyWsEvent(
            event(
                101,
                "message.created",
                """
                {"message":{"id":"srv-1","chat_id":"c1","seq":7,"sender_id":"other",
                 "type":"text","text":"Старое","created_at":"2026-11-23T09:12:30Z"}}
                """,
            ),
            me,
        )
        val pending = repository.enqueueOutgoing("c1", "Не отправлено", me)

        repository.resetForSnapshot(me)

        val messages = db.dao().messages("c1")
        assertEquals(1, messages.size)
        assertEquals(pending.clientMsgId, messages.single().clientMsgId)
        assertEquals(MessageEntity.STATUS_PENDING, messages.single().localStatus)
        assertEquals(0, repository.syncState()!!.lastSeq)
        assertNotNull(repository.chat("c1"))
    }

    @Test
    fun snapshotPreservesUnconfirmedLocalRead() = runBlocking {
        repository.markReadLocal("c1", 6, me)
        assertTrue(repository.pendingReads().any { it.id == "c1" })

        repository.replaceWithSnapshot(
            SnapshotDto(
                snapshotSeq = 600,
                serverEpoch = "epoch-2",
                users = emptyList(),
                chats = listOf(chatDto(lastRead = 4)),
                messages = emptyList(),
                messageLimitPerChat = 20,
            ),
            me,
        )

        val chat = repository.chat("c1")!!
        assertEquals(6, chat.lastReadSeq)
        assertEquals(4, chat.serverLastReadSeq)
        assertTrue(repository.pendingReads().any { it.id == "c1" })
    }

    @Test
    fun snapshotReplacesCacheAndSetsEpoch() = runBlocking {
        val snapshot = SnapshotDto(
            snapshotSeq = 500,
            serverEpoch = "epoch-2",
            users = listOf(UserDto("other", "other", "Собеседник", "employee")),
            chats = listOf(chatDto(pinned = true, unread = 3, lastRead = 4)),
            messages = listOf(
                MessageDto(
                    id = "srv-500",
                    chatId = "c1",
                    seq = 5,
                    senderId = "other",
                    type = "text",
                    text = "Из снапшота",
                    clientMsgId = null,
                    createdAt = 500,
                    editedAt = null,
                    deletedAt = null,
                    replyToId = null,
                    forwardedFromId = null,
                ),
            ),
            messageLimitPerChat = 20,
        )

        repository.replaceWithSnapshot(snapshot, me)

        val state = repository.syncState()!!
        assertEquals("epoch-2", state.serverEpoch)
        assertEquals(500, state.lastSeq)
        assertFalse(state.fallbackMode)
        assertEquals("Из снапшота", repository.chat("c1")!!.lastMessageText)
        assertNotNull(repository.pin("c1"))
        assertEquals(1, db.dao().messages("c1").count { it.id == "srv-500" })
    }

    private fun event(seq: Long, type: String, data: String): SyncEvent {
        val json = JSONObject()
            .put("type", "event")
            .put("seq", seq)
            .put("event_type", type)
            .put("data", JSONObject(data.trimIndent()))
        return ProtocolJson.parseWsEvent(json)!!
    }

    private fun chatDto(
        pinned: Boolean = false,
        unread: Int = 0,
        lastRead: Long = 0,
    ): ChatDto = ChatDto(
        id = "c1",
        type = ChatEntity.TYPE_DIRECT,
        title = "Чат",
        ownerId = "me",
        members = listOf(
            ChatMemberDto("me", "member", lastRead, "me", "Я"),
            ChatMemberDto("other", "member", 0, "other", "Собеседник"),
        ),
        lastMessage = null,
        lastMessageAt = null,
        unreadCount = unread,
        lastReadSeq = lastRead,
        pinned = pinned,
        pinnedAt = if (pinned) 1_000 else null,
        createdAt = 1,
        updatedAt = 1,
    )
}

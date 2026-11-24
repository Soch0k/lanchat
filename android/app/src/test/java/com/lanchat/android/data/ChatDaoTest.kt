package com.lanchat.android.data

import android.content.Context
import androidx.room.Room
import androidx.test.core.app.ApplicationProvider
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.LanChatDao
import com.lanchat.android.data.db.LanChatDatabase
import com.lanchat.android.data.db.MessageEntity
import com.lanchat.android.data.db.PinEntity
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class ChatDaoTest {

    private lateinit var db: LanChatDatabase
    private lateinit var dao: LanChatDao

    @Before
    fun setUp() {
        val context = ApplicationProvider.getApplicationContext<Context>()
        db = Room.inMemoryDatabaseBuilder(context, LanChatDatabase::class.java)
            .allowMainThreadQueries()
            .build()
        dao = db.dao()
    }

    @After
    fun tearDown() {
        db.close()
    }

    @Test
    fun pinnedChatsComeFirstThenLastMessage() = runBlocking {
        dao.upsertChat(chat("a", lastMessageAt = 300))
        dao.upsertChat(chat("b", lastMessageAt = 100))
        dao.upsertChat(chat("c", lastMessageAt = 200))
        dao.upsertPin(PinEntity(chatId = "b", userId = "me", pinnedAt = 1_000, position = 2))
        dao.upsertPin(PinEntity(chatId = "c", userId = "me", pinnedAt = 2_000, position = 1))

        val rows = dao.observeChatList().first()
        assertEquals(listOf("c", "b", "a"), rows.map { it.chat.id })
        assertTrue(rows[0].isPinned)
        assertTrue(rows[1].isPinned)
        assertEquals(false, rows[2].isPinned)
    }

    @Test
    fun unreadCountIgnoresOwnMessages() = runBlocking {
        dao.upsertChat(chat("a"))
        dao.insertMessage(message("m1", "a", seq = 1, sender = "other"))
        dao.insertMessage(message("m2", "a", seq = 2, sender = "me"))
        dao.insertMessage(message("m3", "a", seq = 3, sender = "other"))

        assertEquals(2, dao.countUnread("a", 0, "me"))
        assertEquals(1, dao.countUnread("a", 2, "me"))
        assertEquals(0, dao.countUnread("a", 3, "me"))
    }

    @Test
    fun messagesAreOrderedAscendingWithPendingLast() = runBlocking {
        dao.upsertChat(chat("a"))
        dao.insertMessage(message("m3", "a", seq = 3, sender = "other", createdAt = 30))
        dao.insertMessage(message("m1", "a", seq = 1, sender = "other", createdAt = 10))
        dao.insertMessage(
            message("local:x", "a", seq = 0, sender = "me", createdAt = 40)
                .copy(clientMsgId = "x", localStatus = MessageEntity.STATUS_PENDING),
        )

        val messages = dao.observeMessages("a").first()
        assertEquals(listOf("m1", "m3", "local:x"), messages.map { it.id })
    }

    @Test
    fun outboxKeepsSingleRowForClientMessageId() = runBlocking {
        val repository = ChatRepository(
            ApplicationProvider.getApplicationContext(),
            db,
        )
        repository.upsertChats(listOf(chatDto("a")), "me")

        val pending = repository.enqueueOutgoing("a", "Привет", "me")
        assertEquals(MessageEntity.STATUS_PENDING, repository.pendingOutbox().single().localStatus)

        repository.confirmSent(
            MessageDto(
                id = "server-1",
                chatId = "a",
                seq = 5,
                senderId = "me",
                type = "text",
                text = "Привет",
                clientMsgId = pending.clientMsgId,
                createdAt = 100,
                editedAt = null,
                deletedAt = null,
                replyToId = null,
                forwardedFromId = null,
            ),
            "me",
        )

        assertTrue(repository.pendingOutbox().isEmpty())
        val messages = dao.messages("a")
        assertEquals(1, messages.size)
        assertEquals("server-1", messages.single().id)
        assertEquals(pending.clientMsgId, messages.single().clientMsgId)
        assertEquals(MessageEntity.STATUS_SENT, messages.single().localStatus)
    }

    private fun chat(id: String, lastMessageAt: Long? = null): ChatEntity = ChatEntity(
        id = id,
        type = ChatEntity.TYPE_DIRECT,
        title = "Чат $id",
        ownerId = "me",
        membersJson = "[]",
        counterpartId = "other",
        counterpartName = "Собеседник",
        createdAt = 1,
        updatedAt = lastMessageAt ?: 1,
        lastMessageAt = lastMessageAt,
        lastMessageId = lastMessageAt?.let { "m-$id" },
        lastMessageText = lastMessageAt?.let { "Текст" },
        lastMessageSenderId = "other",
        lastMessageSeq = lastMessageAt ?: 0,
    )

    private fun message(
        id: String,
        chatId: String,
        seq: Long,
        sender: String,
        createdAt: Long = seq,
    ): MessageEntity = MessageEntity(
        id = id,
        chatId = chatId,
        seq = seq,
        senderId = sender,
        text = "Сообщение $id",
        createdAt = createdAt,
    )

    private fun chatDto(id: String): ChatDto = ChatDto(
        id = id,
        type = ChatEntity.TYPE_DIRECT,
        title = null,
        ownerId = "me",
        members = listOf(
            ChatMemberDto("me", "member", 0, "me", "Я"),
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

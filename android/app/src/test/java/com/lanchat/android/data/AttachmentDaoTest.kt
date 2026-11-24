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

/**
 * Room хранит только метаданные вложений и «Избранного». Байтов файлов в
 * таблицах нет; в сообщении остаётся JSON с id/именем/MIME/размером/хешем.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class AttachmentDaoTest {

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
    fun serverMessageAttachmentsAreCachedAsMetadataOnly() = runBlocking {
        repository.upsertServerMessages(
            listOf(messageDto("msg-1", attachment = attachment("att-1"))),
            me,
        )

        val entity = db.dao().message("msg-1")
        assertNotNull(entity)
        val attachments = attachmentsFromJson(entity!!.attachmentsJson)
        assertEquals(1, attachments.size)
        assertEquals("att-1", attachments.single().id)
        assertEquals("отчёт.pdf", attachments.single().filename)
        assertEquals(2048L, attachments.single().size)
        assertEquals(64, attachments.single().sha256.length)
        // В таблице нет колонки с байтами: только json-метаданные.
        assertFalse(entity.attachmentsJson.orEmpty().contains("blob"))
    }

    @Test
    fun outgoingAttachmentIdsSurviveUntilServerConfirmation() = runBlocking {
        val pending = repository.enqueueOutgoing(
            chatId = "c1",
            text = "",
            myUserId = me,
            attachments = listOf(attachment("att-1")),
        )

        assertEquals("file", pending.type)
        assertNull(pending.text)
        assertTrue(pending.attachmentIdsJson.orEmpty().contains("att-1"))
        assertEquals(1, repository.pendingOutbox().size)

        repository.confirmSent(
            MessageDto(
                id = "msg-9",
                chatId = "c1",
                seq = 9,
                senderId = me,
                type = "file",
                text = null,
                clientMsgId = pending.clientMsgId,
                createdAt = 900,
                editedAt = null,
                deletedAt = null,
                replyToId = null,
                forwardedFromId = null,
                attachments = listOf(attachment("att-1").copy(messageId = "msg-9")),
            ),
            me,
        )

        assertTrue(repository.pendingOutbox().isEmpty())
        val server = db.dao().message("msg-9")
        assertNotNull(server)
        assertEquals(1, attachmentsFromJson(server!!.attachmentsJson).size)
        assertEquals(0, db.dao().messages("c1").count { it.localStatus != MessageEntity.STATUS_SENT })
    }

    @Test
    fun savedItemsAreCachedWithoutProtectedFlag() = runBlocking {
        repository.replaceSavedItems(listOf(savedItem("saved-1", "att-1")))

        val items = db.dao().savedItems()
        assertEquals(1, items.size)
        val item = items.single()
        assertEquals("отчёт.pdf", item.displayName)
        assertFalse(item.isProtected)
        assertTrue(item.retentionNotice.contains("не для хранения"))
        assertEquals("att-1", item.attachmentId)

        repository.deleteSavedItem("saved-1")
        assertTrue(db.dao().savedItems().isEmpty())
    }

    @Test
    fun fileDeletedMarksAttachmentTombstoneAndDropsSavedRef() = runBlocking {
        repository.upsertServerMessages(
            listOf(messageDto("msg-1", attachment = attachment("att-1"))),
            me,
        )
        repository.replaceSavedItems(listOf(savedItem("saved-1", "att-1")))

        val event = ProtocolJson.parseWsEvent(
            JSONObject(
                """
                {"type":"event","seq":101,"event_type":"file.deleted",
                 "data":{"attachment_id":"att-1","message_id":"msg-1",
                 "reason":"cleanup","deleted_at":"2026-11-24T10:00:00Z",
                 "blob_deleted":true,"saved_refs_affected":true}}
                """.trimIndent(),
            ),
        )!!

        val result = repository.applyWsEvent(event, me)

        assertTrue(result.applied)
        assertTrue(db.dao().savedItems().isEmpty())
        val attachment = attachmentsFromJson(
            db.dao().message("msg-1")!!.attachmentsJson,
        ).single()
        assertTrue(attachment.isDeleted)
        assertEquals("cleanup", attachment.deletedReason)
    }

    private fun chatDto(): ChatDto = ChatDto(
        id = "c1",
        type = ChatEntity.TYPE_DIRECT,
        title = "Чат",
        ownerId = me,
        members = listOf(
            ChatMemberDto(me, "owner", 0, "me", "Я"),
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

    private fun messageDto(id: String, attachment: AttachmentDto): MessageDto =
        MessageDto(
            id = id,
            chatId = "c1",
            seq = 7,
            senderId = "other",
            type = "file",
            text = null,
            clientMsgId = null,
            createdAt = 700,
            editedAt = null,
            deletedAt = null,
            replyToId = null,
            forwardedFromId = null,
            attachments = listOf(attachment),
        )

    private fun attachment(id: String): AttachmentDto = AttachmentDto(
        id = id,
        messageId = null,
        filename = "отчёт.pdf",
        mime = "application/pdf",
        size = 2048,
        sha256 = "c".repeat(64),
        kind = "document",
        thumbnailAvailable = false,
        uploadedBy = "other",
        createdAt = 700,
    )

    private fun savedItem(id: String, attachmentId: String): SavedItemDto =
        SavedItemDto(
            id = id,
            userId = me,
            messageId = "msg-1",
            attachmentId = attachmentId,
            createdAt = 800,
            message = null,
            attachment = attachment(attachmentId),
            protected = false,
            retentionNotice = SavedRetention.NOTICE,
        )
}

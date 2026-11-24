package com.lanchat.android.data

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

/**
 * Разбор ошибок загрузки и метаданных файлов. Особое внимание — 507
 * QUOTA_EXCEEDED/DISK_FULL и 503 CLEANUP_IN_PROGRESS: пользователь должен
 * увидеть понятное объяснение, а не «HTTP 507».
 */
class FileProtocolTest {

    @Test
    fun quotaExceeded507IsParsedWithDetailsAndMessage() {
        val error = parseApiError(
            507,
            """
            {"code":"QUOTA_EXCEEDED","message":"Недостаточно места в квоте",
             "details":{"used_bytes":900,"reserved_bytes":50,"size":200,
             "quota_effective":1000,"protected_bytes":0},
             "request_id":"req_1"}
            """.trimIndent(),
        )

        assertEquals(507, error.httpCode)
        assertEquals("QUOTA_EXCEEDED", error.code)
        assertEquals(900L, error.details?.optLong("used_bytes"))
        assertEquals(1000L, error.details?.optLong("quota_effective"))
        assertTrue(error.toUserMessage().contains("507"))
        assertTrue(error.toUserMessage().contains("квоте"))
    }

    @Test
    fun diskFull507IsDistinguishedFromQuota() {
        val error = parseApiError(
            507,
            """
            {"code":"DISK_FULL","message":"Недостаточно свободного места на диске",
             "details":{"disk_free":10,"size":20,"reserve":30}}
            """.trimIndent(),
        )

        assertEquals("DISK_FULL", error.code)
        assertTrue(error.toUserMessage().contains("диске"))
        assertTrue(error.toUserMessage().contains("507"))
    }

    @Test
    fun cleanupInProgress503UsesRetryAfter() {
        val error = parseApiError(
            503,
            """{"code":"CLEANUP_IN_PROGRESS","message":"Очистка уже выполняется"}""",
            retryAfterHeader = "5",
        )

        assertEquals(503, error.httpCode)
        assertEquals("CLEANUP_IN_PROGRESS", error.code)
        assertEquals(5, error.retryAfterSeconds)
        assertTrue(error.toUserMessage().contains("503"))
        assertTrue(error.toUserMessage().contains("5 с"))
    }

    @Test
    fun chunkRangesCoverFileWithoutOverlap() {
        val size = 10L * 1024 * 1024
        val chunk = 4L * 1024 * 1024
        val first = UploadProtocol.nextChunk(size, chunk, 0)!!
        val second = UploadProtocol.nextChunk(size, chunk, first.endExclusive)!!
        val third = UploadProtocol.nextChunk(size, chunk, second.endExclusive)!!

        assertEquals(0, first.start)
        assertEquals(4L * 1024 * 1024, first.endExclusive)
        assertEquals("bytes 0-4194303/10485760", first.contentRange(size))
        assertEquals(4L * 1024 * 1024, second.start)
        assertEquals(8L * 1024 * 1024, third.start)
        assertEquals(size, third.endExclusive)
        assertEquals(2L * 1024 * 1024, third.length)
        assertNull(UploadProtocol.nextChunk(size, chunk, size))
    }

    @Test
    fun uploadLimitsMatchProtocol() {
        assertEquals(2L * 1024 * 1024 * 1024, UploadProtocol.MAX_FILE_BYTES)
        assertEquals(10, UploadProtocol.MAX_ATTACHMENTS)
        UploadProtocol.validateFile(UploadProtocol.MAX_FILE_BYTES)
        UploadProtocol.validateAttachments(10)
        try {
            UploadProtocol.validateFile(UploadProtocol.MAX_FILE_BYTES + 1)
            fail("2 ГБ + 1 байт должен быть отклонён")
        } catch (e: IllegalArgumentException) {
            assertTrue(e.message.orEmpty().contains("2 ГБ"))
        }
        try {
            UploadProtocol.validateAttachments(11)
            fail("11 вложений должны быть отклонены")
        } catch (e: IllegalArgumentException) {
            assertTrue(e.message.orEmpty().contains("10"))
        }
    }

    @Test
    fun uploadSessionAndQuotaAreParsed() {
        val session = ProtocolJson.parseUploadSession(
            JSONObject(
                """
                {"id":"up-1","size":10485760,"chunk_size":4194304,
                 "received_bytes":4194304,"status":"active",
                 "expires_at":"2026-11-25T12:00:00Z",
                 "quota":{"quota_bytes":10737418240,
                 "daily_extra_quota_bytes":3221225472,
                 "quota_effective_today":13958643712,
                 "cleanup_bytes":1073741824,"used_bytes":100,
                 "reserved_bytes":200,"force_cleanup_performed":true,
                 "freed_bytes":50}}
                """.trimIndent(),
            ),
        )

        assertEquals("up-1", session.id)
        assertEquals(4194304L, session.chunkSize)
        assertEquals(4194304L, session.receivedBytes)
        assertNotNull(session.expiresAt)
        assertEquals(13958643712L, session.quota?.effectiveToday)
        assertTrue(session.quota?.forceCleanupPerformed == true)
    }

    @Test
    fun completeUploadAndAttachmentAreParsed() {
        val complete = ProtocolJson.parseUploadComplete(
            JSONObject(
                """
                {"upload":{"id":"up-1","size":12,"chunk_size":4194304,
                  "received_bytes":12,"status":"completed"},
                 "attachment":{"id":"att-1","filename":"отчёт.pdf",
                  "mime":"application/pdf","size":12,
                  "sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                  "kind":"document","thumbnail_available":false,
                  "uploaded_by":"u-1","created_at":"2026-11-24T10:00:00Z",
                  "protected":false,"saved_reference":false},
                 "reservation_retained_until":"2026-11-25T10:00:00Z"}
                """.trimIndent(),
            ),
        )

        assertEquals("att-1", complete.attachment.id)
        assertEquals("отчёт.pdf", complete.attachment.displayName)
        assertEquals(12L, complete.attachment.size)
        assertEquals("completed", complete.session.status)
        assertNotNull(complete.reservationRetainedUntil)
    }

    @Test
    fun messageAttachmentsRoundTripThroughRoomJson() {
        val attachment = AttachmentDto(
            id = "att-1",
            messageId = "msg-1",
            filename = "фото.jpg",
            mime = "image/jpeg",
            size = 1234,
            sha256 = "a".repeat(64),
            kind = "image",
            thumbnailAvailable = false,
            uploadedBy = "u-1",
            createdAt = 1_000,
        )
        val json = attachmentsToJson(listOf(attachment))
        assertNotNull(json)
        assertFalse(json!!.contains("bytes"))
        val restored = attachmentsFromJson(json)

        assertEquals(1, restored.size)
        assertEquals("фото.jpg", restored.single().filename)
        assertEquals(1234L, restored.single().size)
        assertTrue(restored.single().isImage)
    }

    @Test
    fun savedPageKeepsRetentionWarning() {
        val page = ProtocolJson.parseSavedPage(
            JSONObject(
                """
                {"items":[{"id":"saved-1","user_id":"u-1",
                  "attachment_id":"att-1","created_at":"2026-11-24T10:00:00Z",
                  "protected":false,
                  "attachment":{"id":"att-1","filename":"a.txt",
                   "mime":"text/plain","size":3,
                   "sha256":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
                   "kind":"document","thumbnail_available":false,
                   "uploaded_by":"u-1","created_at":"2026-11-24T09:00:00Z",
                   "protected":false,"saved_reference":true}}],
                 "has_more":false,
                 "retention_notice":"Сервис для пересылки, не для хранения. Файлы могут быть удалены автоочисткой."}
                """.trimIndent(),
            ),
        )

        assertEquals(1, page.items.size)
        assertEquals("a.txt", page.items.single().attachment?.filename)
        assertFalse(page.items.single().protected)
        assertTrue(page.retentionNotice.contains("не для хранения"))
    }
}

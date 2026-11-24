package com.lanchat.android.data

import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

/**
 * Публичные метаданные вложения. Байты файла НИКОГДА не попадают в Room —
 * только имя, MIME, размер, хеш и служебные id.
 */
data class AttachmentDto(
    val id: String,
    val messageId: String?,
    val filename: String,
    val mime: String,
    val size: Long,
    val sha256: String,
    val kind: String,
    val thumbnailAvailable: Boolean,
    val uploadedBy: String?,
    val createdAt: Long,
    val deletedAt: Long? = null,
    val deletedReason: String? = null,
    val protected: Boolean = false,
    val savedReference: Boolean = false,
    val width: Int? = null,
    val height: Int? = null,
    val durationSeconds: Double? = null,
) {
    val displayName: String get() = filename.ifBlank { "Файл" }
    val isImage: Boolean get() = kind == "image" || mime.startsWith("image/")
    val isDeleted: Boolean get() = deletedAt != null
}

data class UploadQuotaDto(
    val quotaBytes: Long,
    val dailyExtraQuotaBytes: Long,
    val effectiveToday: Long,
    val cleanupBytes: Long,
    val usedBytes: Long,
    val reservedBytes: Long,
    val forceCleanupPerformed: Boolean,
    val freedBytes: Long,
)

data class UploadSessionDto(
    val id: String,
    val size: Long,
    val chunkSize: Long,
    val receivedBytes: Long,
    val status: String,
    val expiresAt: Long?,
    val attachmentId: String?,
    val quota: UploadQuotaDto? = null,
)

data class UploadCompleteDto(
    val session: UploadSessionDto,
    val attachment: AttachmentDto,
    val reservationRetainedUntil: Long?,
)

data class UploadProgressDto(
    val receivedBytes: Long,
    val size: Long,
    val status: String,
    val expiresAt: Long?,
)

data class DownloadResult(
    val statusCode: Int,
    val bytes: Long,
    val contentType: String?,
    val contentRange: String?,
    val etag: String?,
)

data class SavedItemDto(
    val id: String,
    val userId: String,
    val messageId: String?,
    val attachmentId: String?,
    val createdAt: Long,
    val message: MessageDto?,
    val attachment: AttachmentDto?,
    val protected: Boolean,
    val retentionNotice: String,
)

data class SavedPageDto(
    val items: List<SavedItemDto>,
    val hasMore: Boolean,
    val nextCursor: String?,
    val retentionNotice: String,
)

data class SavedItemsResponseDto(
    val items: List<SavedItemDto>,
    val retentionNotice: String,
)

/** Один чанк загрузки: [start] включительно, [endExclusive] исключительно. */
data class UploadChunkRange(
    val start: Long,
    val endExclusive: Long,
) {
    val length: Long get() = endExclusive - start
    fun contentRange(total: Long): String =
        "bytes $start-${endExclusive - 1}/$total"
}

/**
 * Чистые правила протокола загрузки: лимиты, разбиение на чанки и формат
 * Content-Range. Вынесены из сетевого кода, чтобы покрыть unit-тестами.
 */
object UploadProtocol {
    const val MAX_FILE_BYTES: Long = 2L * 1024 * 1024 * 1024
    const val MAX_ATTACHMENTS: Int = 10
    const val DEFAULT_CHUNK_BYTES: Long = 4L * 1024 * 1024
    const val MAX_CHUNK_BYTES: Long = 16L * 1024 * 1024
    const val MAX_UPLOAD_RETRIES: Int = 2

    fun validateFile(size: Long) {
        require(size > 0) { "Файл пустой" }
        require(size <= MAX_FILE_BYTES) {
            "Файл больше 2 ГБ. Сервер не принимает файлы такого размера"
        }
    }

    fun validateAttachments(count: Int) {
        require(count <= MAX_ATTACHMENTS) {
            "К сообщению можно прикрепить не более $MAX_ATTACHMENTS файлов"
        }
    }

    fun nextChunk(size: Long, chunkSize: Long, received: Long): UploadChunkRange? {
        if (received >= size) return null
        val effectiveChunk = (chunkSize.takeIf { it > 0 } ?: DEFAULT_CHUNK_BYTES)
            .coerceAtMost(MAX_CHUNK_BYTES)
        return UploadChunkRange(
            start = received,
            endExclusive = minOf(size, received + effectiveChunk),
        )
    }

    /** Проверяет, что ответ сервера просит продолжить с корректного offset. */
    fun resumeOffset(size: Long, expected: Long?): Long {
        val value = expected ?: 0
        return value.coerceIn(0, size)
    }
}

/** Предупреждение обязательно показывается в UI «Избранного». */
object SavedRetention {
    const val NOTICE =
        "Сервис для пересылки, не для хранения. Файлы могут быть удалены автоочисткой."
}

/** Размер в человекочитаемом виде; в UI только русские подписи. */
fun formatFileSize(bytes: Long): String {
    if (bytes <= 0) return "0 Б"
    if (bytes < 1024) return "$bytes Б"
    val units = arrayOf("КБ", "МБ", "ГБ", "ТБ")
    var value = bytes.toDouble()
    var unit = -1
    while (value >= 1024 && unit < units.lastIndex) {
        value /= 1024
        unit++
    }
    return if (value >= 10 || unit < 0) {
        String.format(Locale.US, "%.0f %s", value, units[unit.coerceAtLeast(0)])
    } else {
        String.format(Locale.US, "%.1f %s", value, units[unit])
    }
}

fun AttachmentDto.toJson(): JSONObject = JSONObject()
    .put("id", id)
    .put("message_id", messageId)
    .put("filename", filename)
    .put("mime", mime)
    .put("size", size)
    .put("sha256", sha256)
    .put("kind", kind)
    .put("thumbnail_available", thumbnailAvailable)
    .put("uploaded_by", uploadedBy)
    .put("created_at", createdAt)
    .put("deleted_at", deletedAt)
    .put("deleted_reason", deletedReason)
    .put("protected", protected)
    .put("saved_reference", savedReference)
    .put("width", width)
    .put("height", height)
    .put("duration_seconds", durationSeconds)

fun attachmentsToJson(attachments: List<AttachmentDto>): String? {
    if (attachments.isEmpty()) return null
    val array = JSONArray()
    for (attachment in attachments) array.put(attachment.toJson())
    return array.toString()
}

fun attachmentsFromJson(value: String?): List<AttachmentDto> {
    if (value.isNullOrBlank()) return emptyList()
    return runCatching {
        val array = JSONArray(value)
        buildList {
            for (index in 0 until array.length()) {
                val item = array.optJSONObject(index) ?: continue
                add(ProtocolJson.parseAttachment(item))
            }
        }
    }.getOrDefault(emptyList())
}

fun attachmentIdsToJson(ids: List<String>): String? {
    if (ids.isEmpty()) return null
    return JSONArray(ids).toString()
}

fun attachmentIdsFromJson(value: String?): List<String> {
    if (value.isNullOrBlank()) return emptyList()
    return runCatching {
        val array = JSONArray(value)
        buildList {
            for (index in 0 until array.length()) {
                val id = array.optString(index).takeIf { it.isNotBlank() } ?: continue
                add(id)
            }
        }
    }.getOrDefault(emptyList())
}

package com.lanchat.android.data

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import androidx.core.content.FileProvider
import com.lanchat.android.net.LanNetwork
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext
import java.io.File
import java.io.FileOutputStream
import java.io.InputStream
import java.security.MessageDigest
import java.util.UUID

/**
 * Файловый слой Android: SAF-чтение, потоковая загрузка чанками, скачивание,
 * кэш для share-intent и «Избранное».
 *
 * Байты файлов не попадают в Room: там только [AttachmentDto]-метаданные.
 * Временные файлы для share лежат в cacheDir и удаляются ОС.
 */
class FileRepository(
    context: Context,
    private val sessions: SessionManager = SessionManager.get(context),
) {
    private val appContext = context.applicationContext

    data class PreparedFile(
        val uri: Uri,
        val filename: String,
        val mime: String,
        val size: Long,
        val sha256: String,
    )

    /** Читает имя/MIME/размер из SAF и считает SHA-256 потоком. */
    suspend fun prepare(uri: Uri): PreparedFile = withContext(Dispatchers.IO) {
        val resolver = appContext.contentResolver
        var displayName: String? = null
        var declaredSize = -1L
        runCatching {
            resolver.query(
                uri,
                arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE),
                null,
                null,
                null,
            )?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val nameIndex = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    val sizeIndex = cursor.getColumnIndex(OpenableColumns.SIZE)
                    if (nameIndex >= 0 && !cursor.isNull(nameIndex)) {
                        displayName = cursor.getString(nameIndex)
                    }
                    if (sizeIndex >= 0 && !cursor.isNull(sizeIndex)) {
                        declaredSize = cursor.getLong(sizeIndex)
                    }
                }
            }
        }

        val digest = MessageDigest.getInstance("SHA-256")
        if (declaredSize > UploadProtocol.MAX_FILE_BYTES) {
            throw IllegalArgumentException(
                "Файл больше 2 ГБ. Сервер не принимает файлы такого размера",
            )
        }
        var total = 0L
        val input = resolver.openInputStream(uri)
            ?: throw FileOperationException("Не удалось открыть выбранный файл")
        input.use { stream ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val read = stream.read(buffer)
                if (read < 0) break
                if (read == 0) continue
                digest.update(buffer, 0, read)
                total += read
                if (total > UploadProtocol.MAX_FILE_BYTES) {
                    throw IllegalArgumentException(
                        "Файл больше 2 ГБ. Сервер не принимает файлы такого размера",
                    )
                }
            }
        }
        if (total <= 0) throw IllegalArgumentException("Файл пустой")
        UploadProtocol.validateFile(total)

        PreparedFile(
            uri = uri,
            filename = sanitizeFilename(
                displayName?.takeIf { it.isNotBlank() }
                    ?: uri.lastPathSegment?.substringAfterLast('/')
                    ?: "Файл",
            ),
            mime = resolver.getType(uri)?.takeIf { it.isNotBlank() }
                ?: mimeFromName(displayName.orEmpty()),
            size = total,
            sha256 = digest.digest().joinToString("") { "%02x".format(it) },
        )
    }

    /**
     * Загружает файл целиком: start → чанки 4 МиБ → complete.
     * При обрыве по OFFSET_MISMATCH продолжает с `expected_offset`.
     * При отмене/ошибке освобождает резерв через DELETE /uploads/{id}.
     */
    suspend fun upload(
        prepared: PreparedFile,
        idempotencyKey: String = UUID.randomUUID().toString(),
        onStarted: suspend (uploadId: String) -> Unit = {},
        onProgress: suspend (receivedBytes: Long) -> Unit = {},
    ): AttachmentDto = withContext(Dispatchers.IO) {
        val stored = requireSession()
        val api = ApiClient(stored.server, sessions = sessions)
        var uploadId: String? = null

        try {
            val session = api.startUpload(
                filename = prepared.filename,
                size = prepared.size,
                sha256 = prepared.sha256,
                mime = prepared.mime,
                idempotencyKey = idempotencyKey,
            )
            if (session.id.isBlank()) {
                throw ApiException(200, "BAD_RESPONSE", "Сервер не вернул upload_id")
            }
            uploadId = session.id
            onStarted(session.id)

            var received = session.receivedBytes.coerceIn(0, prepared.size)
            if (received > 0) onProgress(received)
            while (true) {
                val chunk = UploadProtocol.nextChunk(
                    size = prepared.size,
                    chunkSize = session.chunkSize,
                    received = received,
                ) ?: break
                val bytes = readRange(prepared.uri, chunk.start, chunk.length)
                try {
                    received = api.uploadChunk(
                        uploadId = session.id,
                        range = chunk,
                        totalSize = prepared.size,
                        bytes = bytes,
                    )
                } catch (e: ApiException) {
                    if (e.code == "OFFSET_MISMATCH") {
                        val expected = e.details?.optLong("expected_offset", -1) ?: -1
                        if (expected < 0) throw e
                        received = UploadProtocol.resumeOffset(prepared.size, expected)
                        onProgress(received)
                        continue
                    }
                    throw e
                }
                onProgress(received)
            }

            val completed = api.completeUpload(session.id, prepared.sha256)
            if (completed.attachment.id.isBlank()) {
                throw ApiException(
                    200,
                    "BAD_RESPONSE",
                    "Сервер не вернул attachment_id",
                )
            }
            completed.attachment
        } catch (e: CancellationException) {
            cancelQuietly(api, uploadId)
            throw e
        } catch (e: Exception) {
            // 507/413/422/сеть: резерв больше не нужен, повтор начнёт новую сессию.
            cancelQuietly(api, uploadId)
            throw e
        }
    }

    suspend fun cancelUpload(uploadId: String) {
        if (uploadId.isBlank()) return
        val stored = sessions.current() ?: return
        val api = ApiClient(stored.server, sessions = sessions)
        runCatching { withContext(NonCancellable) { api.cancelUpload(uploadId) } }
    }

    /** Скачивание в SAF-документ, выбранный пользователем (Downloads и т.п.). */
    suspend fun downloadTo(
        attachment: AttachmentDto,
        target: Uri,
        onProgress: (Long) -> Unit = {},
    ) = withContext(Dispatchers.IO) {
        val stored = requireSession()
        val api = ApiClient(stored.server, sessions = sessions)
        val output = appContext.contentResolver.openOutputStream(target, "w")
            ?: throw FileOperationException("Не удалось открыть файл для записи")
        output.use { stream ->
            api.downloadFile(attachment.id, stream, onProgress = onProgress)
        }
        Unit
    }

    /**
     * Копирует вложение в cacheDir и отдаёт content:// для ACTION_SEND.
     * Уже скачанный файл переиспользуется. Байты не попадают в Room.
     */
    suspend fun cacheForShare(attachment: AttachmentDto): Uri =
        withContext(Dispatchers.IO) {
            val stored = requireSession()
            val api = ApiClient(stored.server, sessions = sessions)
            val dir = File(appContext.cacheDir, "shares").apply { mkdirs() }
            val file = File(dir, cacheName(attachment))
            if (!(file.exists() && file.length() == attachment.size && attachment.size > 0)) {
                fillCache(api, attachment, file)
            }
            if (attachment.size > 0 && file.length() != attachment.size) {
                file.delete()
                throw FileOperationException("Файл скачан не полностью")
            }
            FileProvider.getUriForFile(
                appContext,
                "${appContext.packageName}.files",
                file,
            )
        }

    /**
     * Докачивает файл через Range с текущего размера. Если сервер игнорирует
     * Range и отвечает 200, временный полный файл заменяет частичный.
     */
    private suspend fun fillCache(api: ApiClient, attachment: AttachmentDto, file: File) {
        val existing = if (file.exists()) file.length() else 0L
        if (existing in 1 until attachment.size) {
            val part = File(file.parentFile, "${file.name}.part")
            part.delete()
            try {
                val result = FileOutputStream(part, false).use { stream ->
                    api.downloadFile(
                        attachmentId = attachment.id,
                        sink = stream,
                        rangeStart = existing,
                    )
                }
                if (result.statusCode == 206 &&
                    part.length() == attachment.size - existing
                ) {
                    FileOutputStream(file, true).use { output ->
                        part.inputStream().use { input -> input.copyTo(output) }
                    }
                    part.delete()
                    return
                }
                if (result.statusCode == 200 && part.length() == attachment.size) {
                    file.delete()
                    if (!part.renameTo(file)) {
                        part.copyTo(file, overwrite = true)
                        part.delete()
                    }
                    return
                }
            } finally {
                part.delete()
            }
            file.delete()
        }
        file.delete()
        FileOutputStream(file, false).use { stream ->
            api.downloadFile(attachment.id, stream)
        }
    }

    // ---------------------------------------------------------------------
    // «Избранное»
    // ---------------------------------------------------------------------

    suspend fun listSaved(limit: Int = 100, cursor: String? = null): SavedPageDto =
        withContext(Dispatchers.IO) {
            val stored = requireSession()
            ApiClient(stored.server, sessions = sessions)
                .listSaved(limit = limit, cursor = cursor)
        }

    suspend fun saveFile(attachmentId: String): SavedItemDto =
        withContext(Dispatchers.IO) {
            val stored = requireSession()
            ApiClient(stored.server, sessions = sessions).saveFile(attachmentId)
        }

    suspend fun saveMessage(
        messageId: String,
        attachmentIds: List<String>,
    ): SavedItemsResponseDto = withContext(Dispatchers.IO) {
        val stored = requireSession()
        ApiClient(stored.server, sessions = sessions)
            .saveMessage(messageId, attachmentIds)
    }

    suspend fun unsave(savedId: String) = withContext(Dispatchers.IO) {
        val stored = requireSession()
        ApiClient(stored.server, sessions = sessions).unsave(savedId)
        Unit
    }

    private suspend fun requireSession(): StoredSession {
        if (!LanNetwork.isAvailable(appContext)) {
            throw FileOperationException("Нет Wi-Fi/LAN")
        }
        return sessions.current() ?: sessions.load()
            ?: throw SessionRejectedException("Требуется повторный вход")
    }

    private fun readRange(uri: Uri, start: Long, length: Long): ByteArray {
        val resolver = appContext.contentResolver
        val input: InputStream = resolver.openInputStream(uri)
            ?: throw FileOperationException("Выбранный файл больше недоступен")
        input.use { stream ->
            skipFully(stream, start)
            val size = length.toInt()
            val buffer = ByteArray(size)
            var offset = 0
            while (offset < size) {
                val read = stream.read(buffer, offset, size - offset)
                if (read < 0) throw FileOperationException("Файл изменился во время загрузки")
                offset += read
            }
            return buffer
        }
    }

    private fun skipFully(input: InputStream, count: Long) {
        var remaining = count
        while (remaining > 0) {
            val skipped = input.skip(remaining)
            if (skipped > 0) {
                remaining -= skipped
            } else {
                if (input.read() < 0) throw FileOperationException("Файл короче ожидаемого")
                remaining -= 1
            }
        }
    }

    private suspend fun cancelQuietly(api: ApiClient, uploadId: String?) {
        if (uploadId.isNullOrBlank()) return
        withContext(NonCancellable) {
            runCatching { api.cancelUpload(uploadId) }
        }
    }

    companion object {
        private val INVALID_FILENAME_CHARS =
            Regex("[\\\\/:*?\"<>|\\p{Cntrl}]")

        fun sanitizeFilename(value: String): String {
            val cleaned = value
                .replace(INVALID_FILENAME_CHARS, "_")
                .trim()
                .trim('.')
                .take(180)
            return cleaned.ifBlank { "Файл" }
        }

        fun mimeFromName(name: String): String = when (
            name.substringAfterLast('.', "").lowercase()
        ) {
            "jpg", "jpeg" -> "image/jpeg"
            "png" -> "image/png"
            "gif" -> "image/gif"
            "webp" -> "image/webp"
            "pdf" -> "application/pdf"
            "txt" -> "text/plain"
            "zip" -> "application/zip"
            "doc" -> "application/msword"
            "docx" ->
                "application/vnd.openxmlformats-officedocument.wordprocessingml.document"
            "xls" -> "application/vnd.ms-excel"
            "xlsx" ->
                "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"
            "mp4" -> "video/mp4"
            "mp3" -> "audio/mpeg"
            else -> "application/octet-stream"
        }

        private fun cacheName(attachment: AttachmentDto): String {
            val safe = sanitizeFilename(attachment.filename)
            return "${attachment.id.take(8)}-$safe"
        }
    }
}

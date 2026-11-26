package com.lanchat.android.data

import com.lanchat.android.BuildConfig
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.ConnectionSpec
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.OutputStream
import java.security.MessageDigest
import java.security.cert.X509Certificate
import java.util.Locale
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLContext
import javax.net.ssl.TrustManager

/**
 * REST/WS-клиент LanChat v2:
 * /health, /server/info, /auth/..., /chats, /messages, /files, /uploads, /saved,
 * /sync, /snapshot, /ws.
 *
 * Все запросы идут только на сервер из PairingStore, TLS проверяется pinning'ом.
 * Никаких внешних/CDN/телеметрии.
 *
 * При 401 клиент с [SessionManager] один раз обновляет access-токен через
 * `/auth/refresh` и повторяет запрос. Single-flight и сохранение токенов —
 * в [SingleFlightTokenRefresher]; при отказе сервера сессия очищается, при
 * сетевой ошибке/5xx — сохраняется.
 */
class ApiClient(
    private val server: ServerConfig,
    private val accessToken: String? = null,
    private val sessions: SessionManager? = null,
) {
    private val trustManager = PinnedTrustManager(server.fingerprint)
    private val tlsContext: SSLContext = SSLContext.getInstance("TLS").apply {
        init(null, arrayOf<TrustManager>(trustManager), null)
    }
    private val client: OkHttpClient = OkHttpClient.Builder()
        .connectTimeout(10, TimeUnit.SECONDS)
        .readTimeout(20, TimeUnit.SECONDS)
        .writeTimeout(20, TimeUnit.SECONDS)
        .sslSocketFactory(tlsContext.socketFactory, trustManager)
        .connectionSpecs(listOf(ConnectionSpec.MODERN_TLS))
        .build()

    // У WebSocket нет обычного read timeout: иначе пауза между ping/pong
    // (25 с) могла бы разорвать соединение. Heartbeat контролируется в ChatService.
    private val webSocketClient: OkHttpClient = client.newBuilder()
        .readTimeout(0, TimeUnit.MILLISECONDS)
        .build()

    // Для скачивания файлов оставляем конечный read timeout: 0 означал бы
    // вечное ожидание при зависшем сервере. 60 с применяется к одному read.
    private val downloadClient: OkHttpClient = client.newBuilder()
        .readTimeout(60, TimeUnit.SECONDS)
        .build()

    // complete для 2 ГБ пересчитывает SHA-256 на сервере; 20 с мало.
    private val slowClient: OkHttpClient = client.newBuilder()
        .readTimeout(180, TimeUnit.SECONDS)
        .writeTimeout(60, TimeUnit.SECONDS)
        .build()

    suspend fun health(): HealthInfo = withContext(Dispatchers.IO) {
        val json = execute(Request.Builder().url("${server.apiBaseUrl}/health").get())
        HealthInfo(
            status = json.optString("status").ifBlank { "ok" },
            version = json.optString("version").takeIf { it.isNotBlank() },
        )
    }

    /** Epoch и версия сервера до/после входа; секретов не содержит. */
    suspend fun serverInfo(): ServerInfoDto = withContext(Dispatchers.IO) {
        val json = execute(Request.Builder().url(url("/server/info")).get())
        ServerInfoDto(
            name = json.optString("name"),
            version = json.optString("version"),
            protocol = json.optInt("protocol", 0),
            serverEpoch = json.nullableString("server_epoch")
                ?: json.nullableString("epoch"),
        )
    }

    /**
     * Публичная проверка обновлений. Возвращает `update_available=false` и
     * пустую версию для `204 No Content` (manifest ещё не настроен).
     * Относительный `download_url` приводится к адресу текущего сервера.
     */
    suspend fun checkForUpdate(
        version: String = BuildConfig.VERSION_NAME,
    ): ClientUpdateDto = withContext(Dispatchers.IO) {
        val json = execute(
            Request.Builder()
                .url(UpdateProtocol.updateCheckUrl(server.originUrl, version))
                .get(),
        )
        val parsed = UpdateProtocol.parse(json)
        if (!parsed.updateAvailable) {
            parsed
        } else {
            parsed.copy(
                downloadUrl = UpdateProtocol.resolveDownloadUrl(
                    server.originUrl,
                    parsed.downloadUrl,
                ).orEmpty(),
            )
        }
    }

    /** Скачивает APK обновления через pinned TLS во внутренний файл приложения. */
    suspend fun downloadUpdate(
        downloadUrl: String,
        target: File,
        expectedSha256: String? = null,
        onProgress: (received: Long, total: Long) -> Unit = { _, _ -> },
    ): File = withContext(Dispatchers.IO) {
        require(downloadUrl.startsWith("https://", ignoreCase = true)) {
            "Ссылка на обновление должна использовать HTTPS"
        }
        val parent = target.parentFile
            ?: throw FileOperationException("Не удалось определить каталог обновления")
        if (!parent.exists() && !parent.mkdirs()) {
            throw FileOperationException("Не удалось создать каталог обновления")
        }
        val temp = File(parent, "${target.name}.part")
        temp.delete()
        try {
            openResponse(
                Request.Builder().url(downloadUrl).get(),
                download = true,
            ).use { response ->
                if (!response.isSuccessful) {
                    throw parseApiError(
                        response.code,
                        response.body?.string().orEmpty(),
                        response.header("Retry-After"),
                    )
                }
                val body = response.body
                    ?: throw ApiException(response.code, "BAD_RESPONSE", "Пустой ответ обновления")
                val total = body.contentLength()
                val digest = MessageDigest.getInstance("SHA-256")
                var received = 0L
                body.byteStream().use { input ->
                    FileOutputStream(temp).use { output ->
                        val buffer = ByteArray(DOWNLOAD_BUFFER)
                        while (true) {
                            val read = input.read(buffer)
                            if (read < 0) break
                            if (read == 0) continue
                            output.write(buffer, 0, read)
                            digest.update(buffer, 0, read)
                            received += read
                            onProgress(received, total)
                        }
                        output.flush()
                    }
                }
                if (total > 0 && received != total) {
                    throw FileOperationException("Обновление скачано не полностью")
                }
                val normalizedExpected = expectedSha256
                    ?.let(UpdateProtocol::normalizeSha256)
                    ?.takeIf { it.isNotBlank() }
                if (normalizedExpected != null) {
                    val actual = digest.digest().joinToString("") { byte ->
                        String.format(Locale.US, "%02x", byte.toInt() and 0xff)
                    }
                    if (!actual.equals(normalizedExpected, ignoreCase = true)) {
                        throw FileOperationException(
                            "Контрольная сумма обновления не совпала",
                        )
                    }
                }
            }
            if (target.exists()) target.delete()
            if (!temp.renameTo(target)) {
                temp.copyTo(target, overwrite = true)
                temp.delete()
            }
            target
        } catch (e: Exception) {
            temp.delete()
            throw e
        }
    }

    // ---------------------------------------------------------------------
    // Чаты и сообщения
    // ---------------------------------------------------------------------

    suspend fun listChats(limit: Int = 100, cursor: String? = null): ChatPageDto =
        withContext(Dispatchers.IO) {
            val json = execute(
                Request.Builder()
                    .url(
                        url(
                            "/chats",
                            "limit" to limit.toString(),
                            "cursor" to cursor,
                        ),
                    )
                    .get(),
            )
            ProtocolJson.parseChatPage(json)
        }

    suspend fun createDirectChat(userId: String): ChatDto = withContext(Dispatchers.IO) {
        val body = JSONObject()
            .put("type", "direct")
            .put("member_ids", listOf(userId))
        ProtocolJson.parseChat(
            execute(postJson(url("/chats"), body)),
        )
    }

    suspend fun createGroupChat(title: String, memberIds: List<String>): ChatDto =
        withContext(Dispatchers.IO) {
            val body = JSONObject()
                .put("type", "group")
                .put("title", title)
                .put("member_ids", JSONArray(memberIds))
            ProtocolJson.parseChat(
                execute(postJson(url("/chats"), body)),
            )
        }

    suspend fun listMessages(
        chatId: String,
        beforeId: String? = null,
        limit: Int = 50,
    ): MessagePageDto = withContext(Dispatchers.IO) {
        val json = execute(
            Request.Builder()
                .url(
                    url(
                        "/chats/$chatId/messages",
                        "before_id" to beforeId,
                        "limit" to limit.toString(),
                    ),
                )
                .get(),
        )
        ProtocolJson.parseMessagePage(json)
    }

    suspend fun sendMessage(
        chatId: String,
        clientMsgId: String,
        text: String?,
        attachmentIds: List<String> = emptyList(),
    ): MessageDto = withContext(Dispatchers.IO) {
        val body = JSONObject().put("client_msg_id", clientMsgId)
        if (!text.isNullOrBlank()) body.put("text", text)
        if (attachmentIds.isNotEmpty()) {
            body.put("attachment_ids", JSONArray(attachmentIds))
        }
        val builder = postJson(url("/chats/$chatId/messages"), body)
            .header("Idempotency-Key", clientMsgId)
        ProtocolJson.parseMessage(execute(builder))
    }

    suspend fun markRead(chatId: String, lastReadSeq: Long): ReadReceiptDto =
        withContext(Dispatchers.IO) {
            val body = JSONObject().put("last_read_seq", lastReadSeq)
            ProtocolJson.parseReadReceipt(
                execute(postJson(url("/chats/$chatId/read"), body)),
            )
        }

    suspend fun pinChat(chatId: String): ChatPinDto = withContext(Dispatchers.IO) {
        ProtocolJson.parseChatPin(
            execute(postJson(url("/chats/$chatId/pin"), JSONObject())),
        )
    }

    suspend fun unpinChat(chatId: String) = withContext(Dispatchers.IO) {
        execute(Request.Builder().url(url("/chats/$chatId/pin")).delete())
        Unit
    }

    suspend fun getUsers(
        query: String? = null,
        limit: Int = 100,
        cursor: String? = null,
    ): UserPageDto = withContext(Dispatchers.IO) {
        val json = execute(
            Request.Builder()
                .url(
                    url(
                        "/users",
                        "query" to query,
                        "limit" to limit.toString(),
                        "cursor" to cursor,
                    ),
                )
                .get(),
        )
        ProtocolJson.parseUserPage(json)
    }

    // ---------------------------------------------------------------------
    // Задания
    // ---------------------------------------------------------------------

    suspend fun listTasks(
        role: String = "assignee",
        status: String? = null,
        priority: String? = null,
        overdue: Boolean? = null,
        dueBefore: String? = null,
        query: String? = null,
        limit: Int = 50,
        cursor: String? = null,
    ): TaskPageDto = withContext(Dispatchers.IO) {
        val json = execute(
            Request.Builder()
                .url(
                    url(
                        "/tasks",
                        "role" to role,
                        "status" to status,
                        "priority" to priority,
                        "overdue" to overdue?.toString(),
                        "due_before" to dueBefore,
                        "q" to query,
                        "limit" to limit.toString(),
                        "cursor" to cursor,
                    ),
                )
                .get(),
        )
        ProtocolJson.parseTaskPage(json)
    }

    suspend fun getTask(taskId: String): TaskDto = withContext(Dispatchers.IO) {
        ProtocolJson.parseTask(
            execute(Request.Builder().url(url("/tasks/$taskId")).get()),
        )
    }

    suspend fun createTask(
        request: TaskCreateRequest,
        idempotencyKey: String,
    ): TaskCreateResponseDto = withContext(Dispatchers.IO) {
        ProtocolJson.parseTaskCreateResponse(
            execute(
                postJson(url("/tasks"), ProtocolJson.taskCreateBody(request))
                    .header("Idempotency-Key", idempotencyKey),
            ),
        )
    }

    suspend fun updateTask(taskId: String, request: TaskUpdateRequest): TaskDto =
        withContext(Dispatchers.IO) {
            ProtocolJson.parseTask(
                execute(
                    Request.Builder()
                        .url(url("/tasks/$taskId"))
                        .patch(
                            ProtocolJson.taskUpdateBody(request)
                                .toString()
                                .toRequestBody(JSON_MEDIA_TYPE),
                        ),
                ),
            )
        }

    suspend fun changeTaskStatus(
        taskId: String,
        status: String,
        comment: String? = null,
    ): TaskDto = withContext(Dispatchers.IO) {
        val body = JSONObject().put("status", status)
        if (!comment.isNullOrBlank()) body.put("comment", comment)
        ProtocolJson.parseTask(
            execute(postJson(url("/tasks/$taskId/status"), body)),
        )
    }

    suspend fun cancelTask(taskId: String, reason: String? = null): TaskDto =
        withContext(Dispatchers.IO) {
            val body = JSONObject()
            if (!reason.isNullOrBlank()) body.put("reason", reason)
            ProtocolJson.parseTask(
                execute(postJson(url("/tasks/$taskId/cancel"), body)),
            )
        }

    suspend fun reopenTask(taskId: String, comment: String? = null): TaskDto =
        withContext(Dispatchers.IO) {
            val body = JSONObject()
            if (!comment.isNullOrBlank()) body.put("comment", comment)
            ProtocolJson.parseTask(
                execute(postJson(url("/tasks/$taskId/reopen"), body)),
            )
        }

    // ---------------------------------------------------------------------
    // Синхронизация
    // ---------------------------------------------------------------------

    suspend fun sync(
        sinceSeq: Long,
        serverEpoch: String? = null,
        limit: Int = 500,
    ): SyncResponseDto = withContext(Dispatchers.IO) {
        val json = execute(
            Request.Builder()
                .url(
                    url(
                        "/sync",
                        "since_seq" to sinceSeq.toString(),
                        "limit" to limit.toString(),
                        "server_epoch" to serverEpoch,
                    ),
                )
                .get(),
        )
        ProtocolJson.parseSyncResponse(json)
    }

    suspend fun snapshot(
        sinceSeq: Long? = null,
        messageLimitPerChat: Int = 50,
    ): SnapshotDto = withContext(Dispatchers.IO) {
        val json = execute(
            Request.Builder()
                .url(
                    url(
                        "/snapshot",
                        "since_seq" to sinceSeq?.toString(),
                        "message_limit_per_chat" to messageLimitPerChat.toString(),
                    ),
                )
                .get(),
        )
        ProtocolJson.parseSnapshot(json)
    }

    // ---------------------------------------------------------------------
    // Auth
    // ---------------------------------------------------------------------

    suspend fun login(
        username: String,
        password: String,
        deviceName: String,
    ): AuthSession = withContext(Dispatchers.IO) {
        val body = JSONObject()
            .put("username", username)
            .put("password", password)
            .put("device_name", deviceName)
            .put("platform", "android")
            .put("app_version", BuildConfig.VERSION_NAME)
        AuthProtocol.parse(execute(postJson(url("/auth/login"), body)))
    }

    suspend fun redeemPairing(
        pairingToken: String,
        deviceName: String,
    ): AuthSession = withContext(Dispatchers.IO) {
        val body = JSONObject()
            .put("pairing_token", pairingToken)
            .put("device_name", deviceName)
            .put("platform", "android")
            .put("app_version", BuildConfig.VERSION_NAME)
        AuthProtocol.parse(execute(postJson(url("/auth/pairing/redeem"), body)))
    }

    /**
     * Ротирует refresh-токен. Вызывается только из доверенного single-flight
     * [SessionManager]; у этого запроса нет Bearer и нет авто-повтора.
     */
    suspend fun refreshSession(refreshToken: String): AuthSession =
        withContext(Dispatchers.IO) {
            val body = JSONObject().put("refresh_token", refreshToken)
            AuthProtocol.parse(execute(postJson(url("/auth/refresh"), body)))
        }

    /** Best-effort отзыв сессии на сервере; локальному выходу не мешает. */
    suspend fun logout(refreshToken: String?) = withContext(Dispatchers.IO) {
        val body = JSONObject().put("all_sessions", false)
        refreshToken?.takeIf { it.isNotBlank() }?.let { body.put("refresh_token", it) }
        execute(postJson(url("/auth/logout"), body))
        Unit
    }

    /** Профиль после смены пароля; доступен и при `must_change_password=true`. */
    suspend fun getMe(): MeProfileDto = withContext(Dispatchers.IO) {
        val json = execute(Request.Builder().url(url("/me")).get())
        val user = json.optJSONObject("user") ?: JSONObject()
        MeProfileDto(
            userId = user.optString("id"),
            username = user.optString("username"),
            fullName = user.optString("full_name"),
            role = user.optString("role").ifBlank { "employee" },
            mustChangePassword = user.optBoolean("must_change_password", false),
        )
    }

    /**
     * `POST /me/password` (204). Сервер отзывает остальные сессии, текущая
     * остаётся; клиент после успеха обновляет профиль и ротирует токены.
     *
     * Здесь нельзя использовать общий авто-повтор на 401: сервер отвечает
     * `401 AUTH_INVALID` и на неверный текущий пароль. Поэтому 401 сначала
     * разбирается, refresh делается только как попытка восстановить сессию,
     * а второй 401 возвращается в UI без `invalidate()` (иначе неверный пароль
     * выкидывал бы пользователя на QR-экран).
     */
    suspend fun changePassword(currentPassword: String, newPassword: String) =
        withContext(Dispatchers.IO) {
            val body = JSONObject()
                .put("current_password", currentPassword)
                .put("new_password", newPassword)
            val builder = postJson(url("/me/password"), body)
            val staleToken = resolveToken()
            var response = client
                .newCall(authenticatedRequest(builder, staleToken))
                .execute()
            if (response.code == 401 && sessions != null) {
                val text = response.body?.string().orEmpty()
                val retryAfter = response.header("Retry-After")
                response.close()
                val error = parseApiError(401, text, retryAfter)
                if (error.code in RETRYABLE_AUTH_CODES) {
                    val refreshed = sessions.refresh(staleToken)
                        ?: throw SessionRejectedException()
                    response = client
                        .newCall(authenticatedRequest(builder, refreshed.accessToken))
                        .execute()
                } else {
                    throw error
                }
            }
            response.use {
                if (!response.isSuccessful) {
                    throw parseApiError(
                        response.code,
                        response.body?.string().orEmpty(),
                        response.header("Retry-After"),
                    )
                }
            }
            Unit
        }

    // ---------------------------------------------------------------------
    // Файлы: загрузка
    // ---------------------------------------------------------------------

    suspend fun startUpload(
        filename: String,
        size: Long,
        sha256: String,
        mime: String,
        idempotencyKey: String,
    ): UploadSessionDto = withContext(Dispatchers.IO) {
        UploadProtocol.validateFile(size)
        val body = JSONObject()
            .put("filename", filename)
            .put("size", size)
            .put("sha256", sha256)
            .put("mime", mime)
        ProtocolJson.parseUploadSession(
            execute(
                postJson(url("/uploads"), body)
                    .header("Idempotency-Key", idempotencyKey),
            ),
        )
    }

    /** PUT одного чанка. Возвращает `received_bytes` из X-Upload-Received. */
    suspend fun uploadChunk(
        uploadId: String,
        range: UploadChunkRange,
        totalSize: Long,
        bytes: ByteArray,
    ): Long = withContext(Dispatchers.IO) {
        require(bytes.size.toLong() == range.length) {
            "Размер чанка не совпадает с Content-Range"
        }
        require(totalSize > 0 && range.endExclusive <= totalSize) {
            "Некорректный диапазон чанка"
        }
        val builder = Request.Builder()
            .url(url("/uploads/$uploadId"))
            .put(bytes.toRequestBody(BINARY_MEDIA_TYPE))
            .header("Content-Range", range.contentRange(totalSize))
        openResponse(builder).use { response ->
            if (!response.isSuccessful) {
                throw parseApiError(
                    response.code,
                    response.body?.string().orEmpty(),
                    response.header("Retry-After"),
                )
            }
            response.header("X-Upload-Received")?.toLongOrNull() ?: range.endExclusive
        }
    }

    suspend fun uploadProgress(uploadId: String): UploadProgressDto =
        withContext(Dispatchers.IO) {
            val request = authenticatedRequest(
                Request.Builder().url(url("/uploads/$uploadId")).head(),
                resolveToken(),
            )
            responseUse(request, allowRetry = true) { response ->
                val text = response.body?.string().orEmpty()
                if (!response.isSuccessful) {
                    throw parseApiError(
                        response.code,
                        text,
                        response.header("Retry-After"),
                    )
                }
                UploadProgressDto(
                    receivedBytes = response.header("X-Upload-Received")
                        ?.toLongOrNull() ?: 0,
                    size = response.header("X-Upload-Size")?.toLongOrNull() ?: 0,
                    status = response.header("X-Upload-Status") ?: "active",
                    expiresAt = ProtocolJson.parseTime(
                        response.header("X-Upload-Expires-At"),
                    ),
                )
            }
        }

    suspend fun completeUpload(
        uploadId: String,
        sha256: String,
        idempotencyKey: String = uploadId,
    ): UploadCompleteDto = withContext(Dispatchers.IO) {
        val body = JSONObject().put("sha256", sha256)
        ProtocolJson.parseUploadComplete(
            execute(
                postJson(url("/uploads/$uploadId/complete"), body)
                    .header("Idempotency-Key", idempotencyKey),
                slow = true,
            ),
        )
    }

    suspend fun cancelUpload(uploadId: String) = withContext(Dispatchers.IO) {
        val builder = Request.Builder().url(url("/uploads/$uploadId")).delete()
        openResponse(builder).use { response ->
            // Идемпотентно: 404/410 тоже означают, что резерв уже освобождён.
            if (!response.isSuccessful &&
                response.code != 404 &&
                response.code != 410
            ) {
                throw parseApiError(
                    response.code,
                    response.body?.string().orEmpty(),
                    response.header("Retry-After"),
                )
            }
        }
        Unit
    }

    // ---------------------------------------------------------------------
    // Файлы: скачивание
    // ---------------------------------------------------------------------

    /**
     * Скачивает файл в [sink]. Поддерживает Range (включительно [rangeStart],
     * [rangeEnd] или до конца). Sink не закрывается — управление у вызывающего.
     */
    suspend fun downloadFile(
        attachmentId: String,
        sink: OutputStream,
        rangeStart: Long? = null,
        rangeEnd: Long? = null,
        onProgress: (Long) -> Unit = {},
    ): DownloadResult = withContext(Dispatchers.IO) {
        val builder = Request.Builder().url(url("/files/$attachmentId")).get()
        if (rangeStart != null) {
            val range = if (rangeEnd != null) {
                "bytes=$rangeStart-$rangeEnd"
            } else {
                "bytes=$rangeStart-"
            }
            builder.header("Range", range)
        }
        val response = openResponse(builder, download = true)
        response.use {
            if (!response.isSuccessful) {
                throw parseApiError(
                    response.code,
                    response.body?.string().orEmpty(),
                    response.header("Retry-After"),
                )
            }
            val body = response.body
                ?: throw ApiException(response.code, "BAD_RESPONSE", "Пустой ответ файла")
            val input = body.byteStream()
            val buffer = ByteArray(DOWNLOAD_BUFFER)
            var copied = 0L
            while (true) {
                val read = input.read(buffer)
                if (read < 0) break
                if (read == 0) continue
                sink.write(buffer, 0, read)
                copied += read
                onProgress(copied)
            }
            sink.flush()
            DownloadResult(
                statusCode = response.code,
                bytes = copied,
                contentType = response.header("Content-Type"),
                contentRange = response.header("Content-Range"),
                etag = response.header("ETag"),
            )
        }
    }

    // ---------------------------------------------------------------------
    // «Избранное»
    // ---------------------------------------------------------------------

    suspend fun listSaved(limit: Int = 50, cursor: String? = null): SavedPageDto =
        withContext(Dispatchers.IO) {
            val json = execute(
                Request.Builder()
                    .url(
                        url(
                            "/saved",
                            "limit" to limit.toString(),
                            "cursor" to cursor,
                        ),
                    )
                    .get(),
            )
            ProtocolJson.parseSavedPage(json)
        }

    suspend fun saveFile(attachmentId: String): SavedItemDto =
        withContext(Dispatchers.IO) {
            ProtocolJson.parseSavedItem(
                execute(
                    postJson(url("/files/$attachmentId/save"), JSONObject())
                        .header("Idempotency-Key", "save-file-$attachmentId"),
                ),
            )
        }

    suspend fun unsave(savedId: String) = withContext(Dispatchers.IO) {
        execute(Request.Builder().url(url("/saved/$savedId")).delete())
        Unit
    }

    suspend fun saveMessage(
        messageId: String,
        attachmentIds: List<String> = emptyList(),
    ): SavedItemsResponseDto = withContext(Dispatchers.IO) {
        val body = JSONObject()
        if (attachmentIds.isNotEmpty()) {
            body.put("attachment_ids", JSONArray(attachmentIds))
        }
        ProtocolJson.parseSavedItemsResponse(
            execute(
                postJson(url("/messages/$messageId/save"), body)
                    .header("Idempotency-Key", "save-message-$messageId"),
            ),
        )
    }

    /** WebSocket с Bearer access-токеном в заголовке (не в query). */
    fun openWebSocket(listener: WebSocketListener): WebSocket {
        val token = resolveToken()?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException("Нет access-токена для WebSocket")
        val request = Request.Builder()
            .url(server.webSocketUrl)
            .header("Authorization", "Bearer $token")
            .header("X-Client-Version", BuildConfig.VERSION_NAME)
            .header("X-Protocol-Version", PROTOCOL_VERSION)
            .header("User-Agent", USER_AGENT)
            .build()
        return webSocketClient.newWebSocket(request, listener)
    }

    fun cancelAll() {
        client.dispatcher.cancelAll()
    }

    private fun url(path: String, vararg query: Pair<String, String?>): HttpUrl {
        return ("${server.apiBaseUrl}$path").toHttpUrl().newBuilder().apply {
            for ((key, value) in query) {
                if (value != null && value.isNotBlank()) {
                    addQueryParameter(key, value)
                }
            }
        }.build()
    }

    private fun postJson(url: HttpUrl, body: JSONObject): Request.Builder =
        Request.Builder()
            .url(url)
            .post(body.toString().toRequestBody(JSON_MEDIA_TYPE))

    private fun resolveToken(): String? =
        sessions?.currentAccessToken() ?: accessToken

    private fun authenticatedRequest(
        builder: Request.Builder,
        token: String?,
    ): Request = builder
        .header("Accept", "application/json")
        .header("X-Client-Version", BuildConfig.VERSION_NAME)
        .header("X-Protocol-Version", PROTOCOL_VERSION)
        .header("User-Agent", USER_AGENT)
        .apply {
            token?.takeIf { it.isNotBlank() }?.let {
                header("Authorization", "Bearer $it")
            }
        }
        .build()

    /**
     * Выполняет запрос; при 401 с SessionManager обновляет токен и повторяет
     * ровно один раз. Ответ возвращается открытым — вызывающий обязан закрыть.
     */
    private suspend fun openResponse(
        builder: Request.Builder,
        download: Boolean = false,
        slow: Boolean = false,
    ): Response {
        val token = resolveToken()
        val http = when {
            download -> downloadClient
            slow -> slowClient
            else -> client
        }
        var response = http
            .newCall(authenticatedRequest(builder, token))
            .execute()

        if (response.code != 401 || sessions == null) return response

        // Тело первого 401 не нужно: токен всё равно будет заменён.
        response.close()
        val refreshed = sessions.refresh(token)
            ?: throw SessionRejectedException()
        val retried = http
            .newCall(authenticatedRequest(builder, refreshed.accessToken))
            .execute()
        if (retried.code == 401) {
            retried.close()
            sessions.invalidate()
            throw SessionRejectedException()
        }
        return retried
    }

    private suspend fun <T> responseUse(
        request: Request,
        allowRetry: Boolean,
        block: (Response) -> T,
    ): T {
        var response = client.newCall(request).execute()
        if (allowRetry && response.code == 401 && sessions != null) {
            response.close()
            val refreshed = sessions.refresh(resolveToken())
                ?: throw SessionRejectedException()
            val retried = client.newCall(
                request.newBuilder()
                    .header("Authorization", "Bearer ${refreshed.accessToken}")
                    .build(),
            ).execute()
            if (retried.code == 401) {
                retried.close()
                sessions.invalidate()
                throw SessionRejectedException()
            }
            response = retried
        }
        return response.use(block)
    }

    private suspend fun execute(
        builder: Request.Builder,
        slow: Boolean = false,
    ): JSONObject {
        val response = openResponse(builder, slow = slow)
        return response.use {
            val text = response.body?.string().orEmpty()
            if (!response.isSuccessful) {
                throw parseApiError(
                    response.code,
                    text,
                    response.header("Retry-After"),
                )
            }
            if (text.isBlank()) return@use JSONObject()
            try {
                JSONObject(text)
            } catch (e: Exception) {
                throw ApiException(
                    httpCode = response.code,
                    code = "BAD_RESPONSE",
                    message = "Сервер вернул некорректный JSON",
                )
            }
        }
    }

    private companion object {
        // Protocol v2: QR v=2, тот же /api/v1; сервер принимает N и N-1.
        const val PROTOCOL_VERSION = "2"
        const val DOWNLOAD_BUFFER = 64 * 1024
        val RETRYABLE_AUTH_CODES = setOf(
            "AUTH_INVALID",
            "AUTH_EXPIRED",
            "SESSION_REVOKED",
        )
        val USER_AGENT = "LanChat-Android/${BuildConfig.VERSION_NAME}"
        val JSON_MEDIA_TYPE = "application/json; charset=utf-8".toMediaType()
        val BINARY_MEDIA_TYPE = "application/octet-stream".toMediaType()
    }
}

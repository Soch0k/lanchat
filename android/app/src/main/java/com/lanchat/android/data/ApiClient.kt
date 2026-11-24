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
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import org.json.JSONObject
import java.security.cert.X509Certificate
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLContext
import javax.net.ssl.TrustManager

/**
 * REST/WS-клиент LanChat v2:
 * /health, /server/info, /auth/..., /chats, /messages, /read, /pin, /users,
 * /sync, /snapshot, /ws.
 *
 * Все запросы идут только на сервер из PairingStore, TLS проверяется pinning'ом.
 * Никаких внешних/CDN/телеметрии.
 */
class ApiClient(
    private val server: ServerConfig,
    private val accessToken: String? = null,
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
        text: String,
    ): MessageDto = withContext(Dispatchers.IO) {
        val body = JSONObject()
            .put("client_msg_id", clientMsgId)
            .put("text", text)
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
        parseAuth(execute(postJson(url("/auth/login"), body)))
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
        parseAuth(execute(postJson(url("/auth/pairing/redeem"), body)))
    }

    /** Best-effort отзыв сессии на сервере; локальному выходу не мешает. */
    suspend fun logout(refreshToken: String?) = withContext(Dispatchers.IO) {
        val body = JSONObject().put("all_sessions", false)
        refreshToken?.takeIf { it.isNotBlank() }?.let { body.put("refresh_token", it) }
        execute(postJson(url("/auth/logout"), body))
        Unit
    }

    /** WebSocket с Bearer access-токеном в заголовке (не в query). */
    fun openWebSocket(listener: WebSocketListener): WebSocket {
        val token = accessToken?.takeIf { it.isNotBlank() }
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

    private fun execute(builder: Request.Builder): JSONObject {
        val request = builder
            .header("Accept", "application/json")
            .header("X-Client-Version", BuildConfig.VERSION_NAME)
            .header("X-Protocol-Version", PROTOCOL_VERSION)
            .header("User-Agent", USER_AGENT)
            .apply {
                accessToken?.takeIf { it.isNotBlank() }?.let {
                    header("Authorization", "Bearer $it")
                }
            }
            .build()

        client.newCall(request).execute().use { response ->
            val text = response.body?.string().orEmpty()
            if (!response.isSuccessful) {
                throw parseApiError(response.code, text)
            }
            if (text.isBlank()) return JSONObject()
            return try {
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

    private fun parseAuth(json: JSONObject): AuthSession {
        val user = json.optJSONObject("user") ?: JSONObject()
        val access = json.optString("access_token").takeIf { it.isNotBlank() }
            ?: throw ApiException(
                httpCode = 200,
                code = "AUTH_INVALID",
                message = "Сервер не вернул access_token",
            )
        val deviceId = json.optString("device_id").takeIf { it.isNotBlank() }
            ?: json.optJSONObject("device")?.optString("id")?.takeIf { it.isNotBlank() }
        val userId = user.optString("id").takeIf { it.isNotBlank() }
            ?: json.optString("user_id").takeIf { it.isNotBlank() }
            ?: ""

        return AuthSession(
            userId = userId,
            username = user.optString("username").ifBlank {
                json.optString("username")
            },
            fullName = user.optString("full_name").ifBlank {
                json.optString("full_name")
            },
            role = user.optString("role").ifBlank { "employee" },
            accessToken = access,
            refreshToken = json.optString("refresh_token").takeIf { it.isNotBlank() },
            deviceId = deviceId,
            mustChangePassword = json.optBoolean("must_change_password", false),
        )
    }

    private fun parseApiError(httpCode: Int, text: String): ApiException {
        val json = runCatching { JSONObject(text) }.getOrNull()
        val code = json?.optString("code")?.takeIf { it.isNotBlank() } ?: "HTTP_$httpCode"
        val message = json?.optString("message")?.takeIf { it.isNotBlank() }
            ?: when (httpCode) {
                401 -> "Требуется авторизация"
                403 -> "Доступ запрещён"
                404 -> "Сервер не найден"
                409 -> "Конфликт данных"
                429 -> "Слишком много запросов"
                503 -> "Сервер временно недоступен"
                else -> "Ошибка сервера ($httpCode)"
            }
        return ApiException(
            httpCode = httpCode,
            code = code,
            message = message,
            details = json?.optJSONObject("details"),
        )
    }

    private companion object {
        // Protocol v2: QR v=2, тот же /api/v1; сервер принимает N и N-1.
        const val PROTOCOL_VERSION = "2"
        val USER_AGENT = "LanChat-Android/${BuildConfig.VERSION_NAME}"
        val JSON_MEDIA_TYPE = "application/json; charset=utf-8".toMediaType()
    }
}

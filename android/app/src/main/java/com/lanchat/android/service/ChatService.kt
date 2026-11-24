package com.lanchat.android.service

import android.app.Notification
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.app.ServiceCompat
import com.lanchat.android.MainActivity
import com.lanchat.android.R
import com.lanchat.android.data.ApiClient
import com.lanchat.android.data.ChatRepository
import com.lanchat.android.data.EventTypes
import com.lanchat.android.data.ProtocolJson
import com.lanchat.android.data.SessionManager
import com.lanchat.android.data.StoredSession
import com.lanchat.android.data.nullableString
import com.lanchat.android.net.LanNetwork
import com.lanchat.android.sync.SyncEngine
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import org.json.JSONObject
import java.time.Instant
import kotlin.math.max

/**
 * Foreground service с постоянным WebSocket-соединением (без FCM).
 *
 * После hello подписывается с last_seq из Room, затем делает REST /sync,
 * чтобы закрыть разрыв между последним сохранённым событием и текущим seq.
 * События message.created/updated/deleted, chat.*, read.updated применяются
 * в Room; UI получает их через Flow. Повторный приход события не создаёт дубль.
 *
 * API 29–33: startForeground без типа; в манифесте тип specialUse, старые
 * платформы неизвестный флаг игнорируют.
 * API 34+: ServiceCompat.startForeground(..., FOREGROUND_SERVICE_TYPE_SPECIAL_USE).
 */
class ChatService : Service() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val sessions by lazy { SessionManager.get(applicationContext) }
    private val repository by lazy { ChatRepository(applicationContext) }
    private val syncEngine by lazy { SyncEngine(applicationContext, repository) }
    private var loopJob: Job? = null
    private var webSocket: WebSocket? = null
    private var sessionRejected = false
    @Volatile
    private var lastNotifiedSeq = 0L

    override fun onCreate() {
        super.onCreate()
        NotificationChannels.ensureCreated(this)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                stopEverything()
                return START_NOT_STICKY
            }

            else -> {
                if (!startInForeground(getString(R.string.service_connecting))) {
                    stopSelf()
                    return START_NOT_STICKY
                }
                startLoop()
            }
        }
        return START_STICKY
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onDestroy() {
        loopJob?.cancel()
        loopJob = null
        webSocket?.cancel()
        webSocket = null
        scope.cancel()
        super.onDestroy()
    }

    private fun startLoop() {
        if (loopJob?.isActive == true) return
        sessionRejected = false

        loopJob = scope.launch {
            var attempt = 0
            var lastConnectedToken: String? = null
            while (isActive) {
                val stored = sessions.current() ?: sessions.load()
                if (stored == null) {
                    updateServiceNotification(getString(R.string.service_session_expired))
                    delay(2_000)
                    stopEverything()
                    break
                }
                lastConnectedToken = stored.session.accessToken

                if (!LanNetwork.isAvailable(this@ChatService)) {
                    updateServiceNotification(getString(R.string.service_waiting_wifi))
                    delay(NETWORK_WAIT_MS)
                    continue
                }

                try {
                    updateServiceNotification(getString(R.string.service_connecting))
                    connectOnce(stored)
                    attempt = 0
                } catch (e: AccessTokenExpiredException) {
                    // 4401: access-токен истёк. Refresh и сразу reconnect.
                    // Если сеть/сервер временно недоступны — токены НЕ чистим.
                    val refreshed = try {
                        sessions.refreshNow()
                    } catch (e: CancellationException) {
                        throw e
                    } catch (e: Exception) {
                        Log.w(TAG, "Refresh при 4401 не удался: ${e.message}")
                        null
                    }
                    if (refreshed == null && sessions.currentSession() == null) {
                        sessionRejected = true
                        break
                    }
                    if (refreshed == null) {
                        val current = sessions.currentSession()
                        if (current == null || current.refreshToken.isNullOrBlank()) {
                            // Refresh-токена нет/сессия уже очищена — нужен вход.
                            sessionRejected = true
                            break
                        }
                    } else {
                        // Новый access-токен: reconnect без backoff.
                        attempt = 0
                        continue
                    }
                } catch (e: SessionRevokedException) {
                    // 4403: сессия отозвана/пользователь отключён — logout.
                    sessionRejected = true
                    break
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Log.w(TAG, "WebSocket error: ${e.message}")
                }

                if (sessionRejected) break

                attempt += 1
                updateServiceNotification(getString(R.string.service_reconnecting))
                val seconds = BACKOFF_SECONDS[(attempt - 1).coerceIn(0, BACKOFF_SECONDS.lastIndex)]
                delay(seconds * 1000L)
            }

            if (sessionRejected) {
                // 4403 или отказ refresh: сессию хранить бессмысленно. Старый
                // сервис не должен стирать новый вход — сверяем access-токен.
                val cleared = try {
                    sessions.logoutLocal(lastConnectedToken)
                } catch (e: Exception) {
                    Log.w(TAG, "Не удалось очистить отозванную сессию", e)
                    true
                }
                if (cleared || sessions.currentSession() == null) {
                    sessions.notifySessionExpired()
                    ChatSyncWorker.cancel(this@ChatService)
                    notifySessionExpired()
                    updateServiceNotification(getString(R.string.service_session_expired))
                    delay(1_000)
                }
                stopEverything()
            }
        }
    }

    /**
     * Одно WS-подключение. Возвращается при закрытии/ошибке; reconnect делает
     * внешний цикл. 4401 → AccessTokenExpiredException (refresh), 4403 →
     * SessionRevokedException (logout).
     */
    private suspend fun connectOnce(stored: StoredSession) = coroutineScope {
        val userId = stored.session.userId
        lastNotifiedSeq = max(lastNotifiedSeq, syncEngine.currentLastSeq())
        val events = Channel<WsEvent>(Channel.UNLIMITED)
        val api = ApiClient(stored.server, sessions = sessions)
        val listener = object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                events.trySend(WsEvent.Open)
            }

            override fun onMessage(webSocket: WebSocket, text: String) {
                events.trySend(WsEvent.Message(text))
            }

            override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                // 4401/4403 означают истечение/отзыв сессии. onClosed уже может
                // содержать наш код 1000, поэтому фиксируем здесь.
                events.trySend(WsEvent.Closed(code))
                webSocket.close(WS_CLOSE_NORMAL, null)
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                events.trySend(WsEvent.Closed(code))
            }

            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                events.trySend(WsEvent.Failure(t, response?.code))
            }
        }

        val socket = api.openWebSocket(listener)
        webSocket = socket
        var lastIncomingAt = System.currentTimeMillis()

        val pingJob = launch {
            while (isActive) {
                delay(PING_INTERVAL_MS)
                val sent = socket.send("""{"type":"ping","ts":"${Instant.now()}"}""")
                if (!sent) break
                if (System.currentTimeMillis() - lastIncomingAt > PONG_TIMEOUT_MS) {
                    socket.cancel()
                    break
                }
            }
        }

        try {
            for (event in events) {
                when (event) {
                    WsEvent.Open -> {
                        lastIncomingAt = System.currentTimeMillis()
                        updateServiceNotification(getString(R.string.service_connected))
                    }

                    is WsEvent.Message -> {
                        lastIncomingAt = System.currentTimeMillis()
                        handleServerFrame(event.text, socket, userId)
                    }

                    is WsEvent.Closed -> {
                        when (event.code) {
                            WS_CLOSE_UNAUTHORIZED -> throw AccessTokenExpiredException()
                            WS_CLOSE_FORBIDDEN -> throw SessionRevokedException()
                            else -> break
                        }
                    }

                    is WsEvent.Failure -> {
                        if (event.responseCode == 401) {
                            throw AccessTokenExpiredException()
                        }
                        if (event.responseCode == 403) {
                            throw SessionRevokedException()
                        }
                        if (isActive) throw event.cause
                    }
                }
            }
        } finally {
            pingJob.cancel()
            socket.cancel()
            api.cancelAll()
            webSocket = null
            events.close()
        }
    }

    private suspend fun handleServerFrame(text: String, socket: WebSocket, userId: String) {
        val json = runCatching { JSONObject(text) }.getOrNull() ?: return
        when (json.optString("type")) {
            "hello" -> {
                val seq = json.optLong("seq", 0)
                val epoch = json.nullableString("server_epoch")
                val hello = try {
                    syncEngine.onHello(seq, epoch)
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Log.w(TAG, "Не удалось обработать hello: ${e.message}")
                    return
                }
                lastNotifiedSeq = max(lastNotifiedSeq, hello.sinceSeq)
                if (hello.needsSync) {
                    // Первый snapshot / смена epoch: сначала строим кэш и курсор,
                    // потом подписываемся, чтобы не реплеить всю историю событий.
                    scope.launch {
                        val synced = runSync()
                        if (synced) {
                            var since = syncEngine.currentLastSeq()
                            if (since <= 0) {
                                // Fallback без snapshot: hello даёт корректную границу.
                                val retry = syncEngine.onHello(seq, epoch)
                                since = retry.sinceSeq
                            }
                            lastNotifiedSeq = max(lastNotifiedSeq, since)
                            socket.send("""{"type":"subscribe","since_seq":$since}""")
                        }
                    }
                } else {
                    socket.send("""{"type":"subscribe","since_seq":${hello.sinceSeq}}""")
                    // /sync закрывает разрыв, пока WS не начал отдавать события.
                    scope.launch { runSync() }
                }
            }

            "event" -> {
                val event = ProtocolJson.parseWsEvent(json) ?: return
                val result = try {
                    repository.applyWsEvent(event, userId)
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Log.w(TAG, "Не удалось применить событие ${event.type}: ${e.message}")
                    return
                }

                if (result.applied) {
                    when (event.type) {
                        EventTypes.MESSAGE_CREATED -> notifyIncomingMessage(event, userId)
                        EventTypes.TASK_CREATED -> notifyTaskCreated(event, userId)
                        EventTypes.TASK_STATUS_CHANGED -> notifyTaskStatus(
                            event,
                            userId,
                            reopened = false,
                        )
                        EventTypes.TASK_REOPENED -> notifyTaskStatus(
                            event,
                            userId,
                            reopened = true,
                        )
                        EventTypes.TASK_CANCELLED -> notifyTaskCancelled(event, userId)
                        EventTypes.HISTORY_PRUNED -> Log.i(
                            TAG,
                            "history.pruned: чат ${event.data.optString("chat_id")}, " +
                                "удалено ${event.data.optInt("count")} за " +
                                event.data.optInt("year"),
                        )
                    }
                    lastNotifiedSeq = max(lastNotifiedSeq, event.seq)
                }

                if (result.gapBefore) {
                    // Событие не применено: его заберёт /sync с прежнего last_seq.
                    if (event.type == EventTypes.MESSAGE_CREATED) {
                        notifyIncomingMessage(event, userId)
                        lastNotifiedSeq = max(lastNotifiedSeq, event.seq)
                    }
                    scope.launch { runSync() }
                }
            }

            "ping" -> {
                val ts = json.optString("ts")
                socket.send("""{"type":"pong","ts":"$ts"}""")
            }

            "pong" -> Unit
            "subscribed" -> Log.d(TAG, "WS subscribed: $text")
            "error" -> Log.w(TAG, "WS error frame: $text")
        }
    }

    private fun notifyIncomingMessage(event: com.lanchat.android.data.SyncEvent, userId: String) {
        if (event.seq <= lastNotifiedSeq) return
        val messageJson = event.data.optJSONObject("message") ?: return
        val sender = messageJson.nullableString("sender_id")
        if (!sender.isNullOrBlank() && sender == userId) return
        notify(
            channelId = NotificationChannels.MESSAGES,
            notificationId = MESSAGE_NOTIFICATION_ID,
            title = getString(R.string.new_message_title),
            text = getString(R.string.new_message_text),
            category = NotificationCompat.CATEGORY_MESSAGE,
            priority = NotificationCompat.PRIORITY_DEFAULT,
        )
    }

    /**
     * task.created: уведомляем только исполнителя. Создатель в этом же
     * приложении не получает «подтверждение» — это был его собственный вызов.
     * Остальные участники чата видят карточку, но не получают трей-спам.
     */
    private fun notifyTaskCreated(event: com.lanchat.android.data.SyncEvent, userId: String) {
        val taskJson = event.data.optJSONObject("task") ?: return
        val task = com.lanchat.android.data.ProtocolJson.parseEventTask(taskJson)
        if (task.assigneeId != userId) return
        if (task.creatorId == userId) return
        val title = if (task.priority == com.lanchat.android.data.TaskPriority.URGENT) {
            getString(R.string.task_notification_urgent)
        } else {
            getString(R.string.task_notification_assigned)
        }
        notifyTask(title)
    }

    /** Статус/переоткрытие: уведомляем создателя и исполнителя, кроме автора действия. */
    private suspend fun notifyTaskStatus(
        event: com.lanchat.android.data.SyncEvent,
        userId: String,
        reopened: Boolean,
    ) {
        val taskId = event.data.optString("task_id")
        if (taskId.isBlank()) return
        val actor = event.data.optString("actor_id")
        if (actor == userId) return
        val task = repository.task(taskId) ?: return
        if (task.creatorId != userId && task.assigneeId != userId) return
        notifyTask(
            getString(
                if (reopened) {
                    R.string.task_notification_reopened
                } else {
                    R.string.task_notification_status
                },
            ),
        )
    }

    private suspend fun notifyTaskCancelled(
        event: com.lanchat.android.data.SyncEvent,
        userId: String,
    ) {
        val taskId = event.data.optString("task_id")
        if (taskId.isBlank()) return
        val actor = event.data.optString("actor_id")
        if (actor == userId) return
        val task = repository.task(taskId) ?: return
        if (task.creatorId != userId && task.assigneeId != userId) return
        notifyTask(getString(R.string.task_notification_cancelled))
    }

    private fun notifyTask(title: String) {
        notify(
            channelId = NotificationChannels.TASKS,
            notificationId = TASK_NOTIFICATION_ID,
            title = title,
            text = getString(R.string.task_notification_open),
            category = NotificationCompat.CATEGORY_REMINDER,
            priority = NotificationCompat.PRIORITY_HIGH,
        )
    }

    private suspend fun runSync(): Boolean {
        return try {
            val report = syncEngine.syncNow()
            Log.d(TAG, "sync: $report")
            if (report !is SyncEngine.SyncReport.Offline) {
                updateServiceNotification(getString(R.string.service_connected))
            }
            report !is SyncEngine.SyncReport.Offline
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Log.w(TAG, "Синхронизация не удалась: ${e.message}")
            updateServiceNotification(getString(R.string.service_reconnecting))
            false
        }
    }

    private fun notifySessionExpired() {
        notify(
            channelId = NotificationChannels.MESSAGES,
            notificationId = SESSION_NOTIFICATION_ID,
            title = getString(R.string.session_expired_title),
            text = getString(R.string.session_expired_text),
            category = NotificationCompat.CATEGORY_ERROR,
            priority = NotificationCompat.PRIORITY_HIGH,
        )
    }

    private fun notify(
        channelId: String,
        notificationId: Int,
        title: String,
        text: String,
        category: String,
        priority: Int,
    ) {
        if (!NotificationManagerCompat.from(this).areNotificationsEnabled()) return
        val notification = NotificationCompat.Builder(this, channelId)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(title)
            .setContentText(text)
            .setContentIntent(openAppPendingIntent())
            .setAutoCancel(true)
            .setCategory(category)
            .setPriority(priority)
            .build()
        runCatching {
            NotificationManagerCompat.from(this).notify(notificationId, notification)
        }.onFailure {
            Log.w(TAG, "Не удалось показать уведомление", it)
        }
    }

    private fun startInForeground(text: String): Boolean = try {
        val notification = buildServiceNotification(text)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            ServiceCompat.startForeground(
                this,
                SERVICE_NOTIFICATION_ID,
                notification,
                ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE,
            )
        } else {
            startForeground(SERVICE_NOTIFICATION_ID, notification)
        }
        true
    } catch (e: Exception) {
        // OEM/Android 12+ могут запретить старт FGS из фона.
        Log.e(TAG, "Не удалось перейти в foreground", e)
        false
    }

    private fun updateServiceNotification(text: String) {
        if (!NotificationManagerCompat.from(this).areNotificationsEnabled()) return
        runCatching {
            NotificationManagerCompat.from(this)
                .notify(SERVICE_NOTIFICATION_ID, buildServiceNotification(text))
        }
    }

    private fun buildServiceNotification(text: String): Notification {
        val stopIntent = PendingIntent.getService(
            this,
            REQUEST_STOP,
            Intent(this, ChatService::class.java).setAction(ACTION_STOP),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
        )
        return NotificationCompat.Builder(this, NotificationChannels.SERVICE)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(getString(R.string.service_notification_title))
            .setContentText(text)
            .setContentIntent(openAppPendingIntent())
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setCategory(NotificationCompat.CATEGORY_SERVICE)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .addAction(0, getString(R.string.service_action_stop), stopIntent)
            .build()
    }

    private fun openAppPendingIntent(): PendingIntent = PendingIntent.getActivity(
        this,
        REQUEST_OPEN_APP,
        Intent(this, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP
        },
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
    )

    private fun stopEverything() {
        loopJob?.cancel()
        loopJob = null
        webSocket?.cancel()
        webSocket = null
        ChatSyncWorker.cancel(this)
        stopForeground(Service.STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    private sealed interface WsEvent {
        data object Open : WsEvent
        data class Message(val text: String) : WsEvent
        data class Closed(val code: Int) : WsEvent
        data class Failure(val cause: Throwable, val responseCode: Int? = null) : WsEvent
    }

    /** WS 4401: access истёк, нужен refresh. */
    private class AccessTokenExpiredException : Exception()

    /** WS 4403: сессия отозвана/пользователь отключён. */
    private class SessionRevokedException : Exception()

    companion object {
        const val ACTION_START = "com.lanchat.android.action.START"
        const val ACTION_STOP = "com.lanchat.android.action.STOP"

        private const val TAG = "ChatService"
        private const val SERVICE_NOTIFICATION_ID = 101
        private const val MESSAGE_NOTIFICATION_ID = 201
        private const val TASK_NOTIFICATION_ID = 202
        private const val SESSION_NOTIFICATION_ID = 203
        private const val REQUEST_OPEN_APP = 11
        private const val REQUEST_STOP = 12
        private const val NETWORK_WAIT_MS = 5_000L
        private const val PING_INTERVAL_MS = 25_000L
        private const val PONG_TIMEOUT_MS = 90_000L
        private const val WS_CLOSE_NORMAL = 1000
        private const val WS_CLOSE_UNAUTHORIZED = 4401
        private const val WS_CLOSE_FORBIDDEN = 4403
        private val BACKOFF_SECONDS = longArrayOf(1, 2, 5, 10, 30)
    }
}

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
import com.lanchat.android.data.PairingStore
import com.lanchat.android.data.StoredSession
import com.lanchat.android.net.LanNetwork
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

/**
 * Foreground service с постоянным WebSocket-соединением (без FCM).
 *
 * API 29–33: startForeground без типа; в манифесте тип specialUse, старые
 * платформы неизвестный флаг игнорируют.
 * API 34+: ServiceCompat.startForeground(..., FOREGROUND_SERVICE_TYPE_SPECIAL_USE).
 *
 * Reconnect: 1/2/5/10/30 секунд, ожидание Wi-Fi/LAN. Heartbeat — прикладной ping,
 * 90 секунд без входящих сообщений → разрыв и reconnect.
 */
class ChatService : Service() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val store by lazy { PairingStore(applicationContext) }
    private var loopJob: Job? = null
    private var webSocket: WebSocket? = null
    private var authFailed = false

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
        authFailed = false

        loopJob = scope.launch {
            var attempt = 0
            while (isActive) {
                val stored = store.currentSession()
                if (stored == null) {
                    updateServiceNotification(getString(R.string.service_session_expired))
                    delay(2_000)
                    stopEverything()
                    break
                }

                if (!LanNetwork.isAvailable(this@ChatService)) {
                    updateServiceNotification(getString(R.string.service_waiting_wifi))
                    delay(NETWORK_WAIT_MS)
                    continue
                }

                try {
                    updateServiceNotification(getString(R.string.service_connecting))
                    connectOnce(stored)
                    attempt = 0
                } catch (e: SessionExpiredException) {
                    authFailed = true
                    break
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Log.w(TAG, "WebSocket error: ${e.message}")
                }

                if (authFailed) break

                attempt += 1
                updateServiceNotification(getString(R.string.service_reconnecting))
                val seconds = BACKOFF_SECONDS[(attempt - 1).coerceIn(0, BACKOFF_SECONDS.lastIndex)]
                delay(seconds * 1000L)
            }

            if (authFailed) {
                // Refresh-токен в скелете не реализован: сессию, которую сервер
                // уже отозвал, хранить бессмысленно. Пользователь войдёт заново.
                try {
                    store.clearSession()
                } catch (e: Exception) {
                    Log.w(TAG, "Не удалось очистить отозванную сессию", e)
                }
                ChatSyncWorker.cancel(this@ChatService)
                notifySessionExpired()
                updateServiceNotification(getString(R.string.service_session_expired))
                delay(1_000)
                stopEverything()
            }
        }
    }

    /**
     * Одно WS-подключение. Возвращается при закрытии/ошибке; reconnect делает
     * внешний цикл. Бросает [SessionExpiredException] только при 4401/4403.
     */
    private suspend fun connectOnce(stored: StoredSession) = coroutineScope {
        val events = Channel<WsEvent>(Channel.UNLIMITED)
        val api = ApiClient(stored.server, stored.session.accessToken)
        val listener = object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                events.trySend(WsEvent.Open)
            }

            override fun onMessage(webSocket: WebSocket, text: String) {
                events.trySend(WsEvent.Message(text))
            }

            override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                // Код закрытия от сервера важен: 4401/4403 означают отзыв сессии.
                // onClosed уже может содержать наш код 1000, поэтому фиксируем здесь.
                events.trySend(WsEvent.Closed(code))
                webSocket.close(WS_CLOSE_NORMAL, null)
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                events.trySend(WsEvent.Closed(code))
            }

            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                events.trySend(WsEvent.Failure(t))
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
                        // TODO: since_seq из Room/DataStore после появления sync.
                        socket.send("""{"type":"subscribe","since_seq":0}""")
                    }

                    is WsEvent.Message -> {
                        lastIncomingAt = System.currentTimeMillis()
                        handleServerMessage(event.text)
                    }

                    is WsEvent.Closed -> {
                        if (event.code == WS_CLOSE_UNAUTHORIZED || event.code == WS_CLOSE_FORBIDDEN) {
                            throw SessionExpiredException()
                        }
                        break
                    }

                    is WsEvent.Failure -> {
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

    private fun handleServerMessage(text: String) {
        val json = runCatching { JSONObject(text) }.getOrNull() ?: return
        when (json.optString("type")) {
            "event" -> when (json.optString("event_type")) {
                "message.created" -> notify(
                    channelId = NotificationChannels.MESSAGES,
                    notificationId = MESSAGE_NOTIFICATION_ID,
                    title = getString(R.string.new_message_title),
                    text = getString(R.string.new_message_text),
                    category = NotificationCompat.CATEGORY_MESSAGE,
                    priority = NotificationCompat.PRIORITY_DEFAULT,
                )

                "task.created" -> notify(
                    channelId = NotificationChannels.TASKS,
                    notificationId = TASK_NOTIFICATION_ID,
                    title = getString(R.string.new_task_title),
                    text = getString(R.string.new_task_text),
                    category = NotificationCompat.CATEGORY_REMINDER,
                    priority = NotificationCompat.PRIORITY_HIGH,
                )
            }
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
        data class Failure(val cause: Throwable) : WsEvent
    }

    private class SessionExpiredException : Exception()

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

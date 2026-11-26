package com.lanchat.android.sync

import android.content.Context
import android.util.Log
import com.lanchat.android.data.ApiClient
import com.lanchat.android.data.ApiException
import com.lanchat.android.data.ChatDto
import com.lanchat.android.data.ChatPinDto
import com.lanchat.android.data.ChatRepository
import com.lanchat.android.data.SessionManager
import com.lanchat.android.data.SnapshotDto
import com.lanchat.android.data.StoredSession
import com.lanchat.android.data.SyncEvent
import com.lanchat.android.data.SyncResponseDto
import com.lanchat.android.data.TaskCreateRequest
import com.lanchat.android.data.TaskCreateResponseDto
import com.lanchat.android.data.TaskDto
import com.lanchat.android.data.TaskUpdateRequest
import com.lanchat.android.data.UserDto
import com.lanchat.android.data.attachmentIdsFromJson
import com.lanchat.android.data.toUserMessage
import com.lanchat.android.net.LanNetwork
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import java.io.IOException
import kotlin.math.max

/**
 * Оркестратор синхронизации:
 *  - первичный snapshot (или fallback /chats + /messages);
 *  - догон /sync?since_seq&server_epoch, сохранение server_epoch/last_seq;
 *  - сброс кэша при 409 SNAPSHOT_REQUIRED и повторный snapshot;
 *  - отправка offline outbox с client_msg_id (идемпотентно);
 *  - отправка отложенных отметок прочтения.
 *
 * Все сетевые методы сериализованы Mutex: UI и foreground service не делают
 * /sync параллельно и не перетирают курсор.
 */
class SyncEngine(
    context: Context,
    private val repository: ChatRepository = ChatRepository(context),
) {
    private val appContext = context.applicationContext
    private val sessions = SessionManager.get(context)
    private val mutex = GLOBAL_MUTEX

    private suspend fun currentStored(): StoredSession? =
        sessions.current() ?: sessions.load()

    private fun apiFor(stored: StoredSession): ApiClient =
        ApiClient(stored.server, sessions = sessions)

    suspend fun onHello(serverSeq: Long, serverEpoch: String?): HelloResult {
        val stored = currentStored() ?: return HelloResult(0, false)
        val userId = stored.session.userId
        repository.ensureAccount(userId)
        val state = repository.syncState()

        if (state == null || state.userId.isBlank()) {
            return HelloResult(state?.lastSeq ?: 0, needsSync = true)
        }

        if (state.fallbackMode) {
            if (!state.serverEpoch.isNullOrBlank() &&
                !serverEpoch.isNullOrBlank() &&
                state.serverEpoch != serverEpoch
            ) {
                repository.resetForSnapshot(userId)
                return HelloResult(0, needsSync = true)
            }
            // Snapshot недоступен: кэш собран через /chats+/messages,
            // hello даёт корректную границу для /sync.
            repository.setHelloBaseline(userId, serverEpoch, serverSeq)
            return HelloResult(
                sinceSeq = max(serverSeq, state.lastSeq),
                needsSync = false,
            )
        }

        if (state.serverEpoch.isNullOrBlank()) {
            return HelloResult(state.lastSeq, needsSync = true)
        }

        if (!serverEpoch.isNullOrBlank() && state.serverEpoch != serverEpoch) {
            // Сервер восстановлен из бэкапа/пересоздан: старый кэш невалиден.
            repository.resetForSnapshot(userId)
            return HelloResult(0, needsSync = true)
        }

        return HelloResult(state.lastSeq, needsSync = false)
    }

    suspend fun currentLastSeq(): Long = repository.syncState()?.lastSeq ?: 0

    suspend fun syncNow(): SyncReport = mutex.withLock { syncLocked() }

    suspend fun pushReadsNow(): Boolean = mutex.withLock {
        val stored = currentStored() ?: return@withLock false
        if (!LanNetwork.isAvailable(appContext)) return@withLock false
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        flushReads(api, stored.session.userId)
        true
    }

    suspend fun sendPendingNow(): Boolean = mutex.withLock {
        val stored = currentStored() ?: return@withLock false
        if (!LanNetwork.isAvailable(appContext)) return@withLock false
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        flushOutbox(api, stored.session.userId)
        true
    }

    suspend fun loadUsers(query: String? = null): List<UserDto> {
        val stored = currentStored() ?: return emptyList()
        if (!LanNetwork.isAvailable(appContext)) {
            throw IOException("Нет Wi-Fi/LAN")
        }
        val api = apiFor(stored)
        return api.getUsers(query = query, limit = 100).items
    }

    suspend fun startDirectChat(userId: String): ChatDto {
        val stored = currentStored()
            ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) {
            throw IOException("Нет Wi-Fi/LAN")
        }
        val api = apiFor(stored)
        val chat = api.createDirectChat(userId)
        repository.ensureAccount(stored.session.userId)
        repository.upsertChats(listOf(chat), stored.session.userId)
        try {
            val page = api.listMessages(chat.id, limit = 50)
            repository.upsertServerMessages(page.items, stored.session.userId)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Log.w(TAG, "Не удалось загрузить историю нового чата: ${e.message}")
        }
        return chat
    }

    suspend fun startGroupChat(title: String, memberIds: List<String>): ChatDto {
        val stored = currentStored()
            ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) {
            throw IOException("Нет Wi-Fi/LAN")
        }
        val api = apiFor(stored)
        val chat = api.createGroupChat(title, memberIds)
        repository.ensureAccount(stored.session.userId)
        repository.upsertChats(listOf(chat), stored.session.userId)
        try {
            val page = api.listMessages(chat.id, limit = 50)
            repository.upsertServerMessages(page.items, stored.session.userId)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Log.w(TAG, "Не удалось загрузить историю новой группы: ${e.message}")
        }
        return chat
    }

    suspend fun setPinned(chatId: String, pinned: Boolean) {
        val stored = currentStored()
            ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) {
            throw IOException("Нет Wi-Fi/LAN")
        }
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        if (pinned) {
            val pin: ChatPinDto = api.pinChat(chatId)
            repository.setPin(
                chatId = pin.chatId.ifBlank { chatId },
                userId = pin.userId.ifBlank { stored.session.userId },
                pinnedAt = pin.pinnedAt.takeIf { it > 0 } ?: System.currentTimeMillis(),
                position = pin.position,
            )
        } else {
            api.unpinChat(chatId)
            repository.removePin(chatId)
        }
    }

    // ---------------------------------------------------------------------
    // Задания
    // ---------------------------------------------------------------------

    /** Первая/следующие страницы /tasks для выбранной роли; кэш только дополняется. */
    suspend fun loadTasks(role: String): List<TaskDto> {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val result = ArrayList<TaskDto>()
        var cursor: String? = null
        var pages = 0
        while (pages < MAX_TASK_PAGES) {
            pages += 1
            val page = api.listTasks(role = role, limit = 100, cursor = cursor)
            result.addAll(page.items)
            repository.upsertTasks(page.items)
            if (!page.hasMore) break
            cursor = page.nextCursor ?: break
        }
        return result
    }

    /** Детали задания с аудитом; заменяет локальные sync-заглушки истории. */
    suspend fun loadTask(taskId: String): TaskDto {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val task = api.getTask(taskId)
        repository.upsertTask(task, replaceEvents = task.events.isNotEmpty())
        return task
    }

    suspend fun createTask(
        request: TaskCreateRequest,
        idempotencyKey: String,
    ): TaskCreateResponseDto {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val response = api.createTask(request, idempotencyKey)
        repository.confirmTaskCreated(response, stored.session.userId)
        return response
    }

    suspend fun updateTask(taskId: String, request: TaskUpdateRequest): TaskDto {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val task = api.updateTask(taskId, request)
        repository.upsertTask(task, replaceEvents = task.events.isNotEmpty())
        return task
    }

    suspend fun changeTaskStatus(taskId: String, status: String, comment: String? = null): TaskDto {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val task = api.changeTaskStatus(taskId, status, comment)
        repository.upsertTask(task, replaceEvents = task.events.isNotEmpty())
        return task
    }

    suspend fun cancelTask(taskId: String, reason: String? = null): TaskDto {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val task = api.cancelTask(taskId, reason)
        repository.upsertTask(task, replaceEvents = task.events.isNotEmpty())
        return task
    }

    suspend fun reopenTask(taskId: String, comment: String? = null): TaskDto {
        val stored = currentStored() ?: throw IOException("Требуется повторный вход")
        if (!LanNetwork.isAvailable(appContext)) throw IOException("Нет Wi-Fi/LAN")
        val api = apiFor(stored)
        repository.ensureAccount(stored.session.userId)
        val task = api.reopenTask(taskId, comment)
        repository.upsertTask(task, replaceEvents = task.events.isNotEmpty())
        return task
    }

    // ---------------------------------------------------------------------
    // Внутренняя синхронизация
    // ---------------------------------------------------------------------

    private suspend fun syncLocked(): SyncReport {
        val stored = currentStored() ?: return SyncReport.NoSession
        if (!LanNetwork.isAvailable(appContext)) return SyncReport.Offline
        val userId = stored.session.userId
        val api = apiFor(stored)
        repository.ensureAccount(userId)

        var state = repository.syncState()
        if (state?.fallbackMode == true) {
            // /snapshot недоступен: курсор выставит hello WS. Пока успеваем
            // отправить outbox/read, но не крутим /sync с неверным since_seq.
            flushReads(api, userId)
            flushOutbox(api, userId)
            return SyncReport.Fallback(state.lastSeq)
        }
        if (state == null || state.serverEpoch.isNullOrBlank()) {
            val snapshot = trySnapshot(api, userId, stored.session.role)
            if (snapshot == null) {
                flushReads(api, userId)
                flushOutbox(api, userId)
                return SyncReport.Fallback(repository.syncState()?.lastSeq ?: 0)
            }
            state = repository.syncState()
            if (state?.serverEpoch.isNullOrBlank()) {
                // Сервер не отдал epoch — работаем как в fallback.
                repository.markFallback(userId, snapshot.serverEpoch)
                flushReads(api, userId)
                flushOutbox(api, userId)
                return SyncReport.Fallback(0)
            }
        }

        flushReads(api, userId)
        flushOutbox(api, userId)

        try {
            catchUp(api, userId)
        } catch (e: SnapshotRequired) {
            Log.i(TAG, "SNAPSHOT_REQUIRED: сбрасываем кэш и делаем snapshot")
            repository.resetForSnapshot(userId)
            val snapshot = trySnapshot(api, userId, stored.session.role)
            if (snapshot == null) {
                flushReads(api, userId)
                flushOutbox(api, userId)
                return SyncReport.Fallback(repository.syncState()?.lastSeq ?: 0)
            }
            if (snapshot.serverEpoch.isNullOrBlank()) {
                repository.markFallback(userId, snapshot.serverEpoch)
                flushReads(api, userId)
                flushOutbox(api, userId)
                return SyncReport.Fallback(0)
            }
            // Outbox пережил resetForSnapshot; отправляем после snapshot.
            flushReads(api, userId)
            flushOutbox(api, userId)
            catchUp(api, userId)
        }

        val lastSeq = repository.syncState()?.lastSeq ?: 0
        return SyncReport.Done(lastSeq)
    }

    /**
     * @return SnapshotDto при успехе; null, если /snapshot недоступен и кэш
     *         собран fallback-путём /chats + /messages.
     */
    private suspend fun trySnapshot(
        api: ApiClient,
        userId: String,
        role: String,
    ): SnapshotDto? {
        return try {
            val snapshot = api.snapshot(messageLimitPerChat = 50)
            repository.replaceWithSnapshot(snapshot, userId)
            snapshot
        } catch (e: ApiException) {
            if (e.httpCode == 404 || e.httpCode == 405 || e.code == "NOT_FOUND") {
                Log.w(TAG, "GET /snapshot недоступен, fallback на /chats + /messages")
                populateFallback(api, userId, role)
                null
            } else {
                throw e
            }
        }
    }

    /** Fallback-первичная загрузка, пока сервер не реализовал /snapshot. */
    private suspend fun populateFallback(api: ApiClient, userId: String, role: String) {
        val chats = ArrayList<ChatDto>()
        var cursor: String? = null
        var guard = 0
        while (guard < MAX_CHAT_PAGES) {
            guard += 1
            val page = api.listChats(limit = 100, cursor = cursor)
            chats.addAll(page.items)
            if (!page.hasMore) break
            cursor = page.nextCursor ?: break
        }
        repository.upsertChats(chats, userId)
        for (chat in chats) {
            try {
                val page = api.listMessages(chat.id, limit = 50)
                repository.upsertServerMessages(page.items, userId)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                Log.w(TAG, "Не удалось загрузить историю ${chat.id}: ${e.message}")
            }
        }
        val epoch = runCatching { api.serverInfo().serverEpoch }.getOrNull()
        repository.markFallback(userId, epoch)
        loadTasksForFallback(api, userId, role)
    }

    private suspend fun loadTasksForFallback(api: ApiClient, userId: String, role: String) {
        val roles = buildList {
            add("assignee")
            if (role == "manager" || role == "admin") add("creator")
            if (role == "admin") add("all")
        }
        for (taskRole in roles) {
            var cursor: String? = null
            var pages = 0
            while (pages < MAX_TASK_PAGES) {
                pages += 1
                val page = try {
                    api.listTasks(role = taskRole, limit = 100, cursor = cursor)
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Log.w(TAG, "Fallback /tasks ($taskRole) недоступен: ${e.message}")
                    break
                }
                repository.upsertTasks(page.items)
                if (!page.hasMore) break
                cursor = page.nextCursor ?: break
            }
        }
    }

    private suspend fun catchUp(api: ApiClient, userId: String) {
        var pages = 0
        while (pages < MAX_SYNC_PAGES) {
            pages += 1
            val state = repository.syncState() ?: return
            val response: SyncResponseDto = try {
                api.sync(
                    sinceSeq = state.lastSeq,
                    serverEpoch = state.serverEpoch,
                    limit = 500,
                )
            } catch (e: ApiException) {
                if (e.httpCode == 409 &&
                    (e.code == "SNAPSHOT_REQUIRED" || e.code == "OFFSET_MISMATCH")
                ) {
                    throw SnapshotRequired()
                }
                throw e
            }

            if (!response.serverEpoch.isNullOrBlank() &&
                !state.serverEpoch.isNullOrBlank() &&
                response.serverEpoch != state.serverEpoch
            ) {
                throw SnapshotRequired()
            }

            repository.applyEvents(
                events = response.events,
                myUserId = userId,
                nextSeq = max(response.nextSeq, state.lastSeq),
                serverEpoch = response.serverEpoch,
            )
            if (!response.hasMore) return
            if (response.nextSeq <= state.lastSeq && response.events.isEmpty()) {
                Log.w(TAG, "/sync не двигает next_seq, прекращаем догон")
                return
            }
        }
        Log.w(TAG, "Достигнут лимит страниц /sync ($MAX_SYNC_PAGES)")
    }

    private suspend fun flushReads(api: ApiClient, userId: String) {
        for (chat in repository.pendingReads()) {
            try {
                api.markRead(chat.id, chat.lastReadSeq)
                repository.markReadSynced(chat.id, chat.lastReadSeq)
            } catch (e: CancellationException) {
                throw e
            } catch (e: ApiException) {
                if (e.httpCode == 429 || e.httpCode >= 500 || e.httpCode == 401) {
                    return
                }
                // Чат удалён/нет прав: не повторяем бесконечно.
                repository.markReadSynced(chat.id, chat.lastReadSeq)
            } catch (e: IOException) {
                return
            }
        }
    }

    private suspend fun flushOutbox(api: ApiClient, userId: String) {
        for (message in repository.pendingOutbox()) {
            val clientMsgId = message.clientMsgId ?: continue
            val text = message.text
            val attachmentIds = attachmentIdsFromJson(message.attachmentIdsJson)
            if (text.isNullOrBlank() && attachmentIds.isEmpty()) {
                repository.markOutboxFailed(message.id, "Сообщение пустое")
                continue
            }
            repository.markSending(message.id)
            try {
                val dto = api.sendMessage(
                    chatId = message.chatId,
                    clientMsgId = clientMsgId,
                    text = text,
                    attachmentIds = attachmentIds,
                )
                repository.confirmSent(dto, userId, clientMsgId)
            } catch (e: CancellationException) {
                throw e
            } catch (e: ApiException) {
                when {
                    e.httpCode == 429 || e.httpCode >= 500 -> {
                        repository.markOutboxPending(message.id)
                        return
                    }

                    e.code == "IDEMPOTENCY_MISMATCH" -> {
                        repository.markOutboxFailed(message.id, e.toUserMessage())
                    }

                    e.httpCode == 401 -> {
                        repository.markOutboxPending(message.id)
                        return
                    }

                    else -> repository.markOutboxFailed(message.id, e.toUserMessage())
                }
            } catch (e: IOException) {
                // Нет сети/таймаут: оставляем в outbox до следующего reconnect.
                repository.markOutboxPending(message.id)
                return
            }
        }
    }

    data class HelloResult(
        val sinceSeq: Long,
        val needsSync: Boolean,
    )

    sealed interface SyncReport {
        data class Done(val lastSeq: Long) : SyncReport
        data class Fallback(val lastSeq: Long) : SyncReport
        data object Offline : SyncReport
        data object NoSession : SyncReport
    }

    private class SnapshotRequired : Exception()

    companion object {
        private const val TAG = "SyncEngine"
        private const val MAX_CHAT_PAGES = 50
        private const val MAX_SYNC_PAGES = 200
        private const val MAX_TASK_PAGES = 10

        /** Один процесс — один курсор: UI, FGS и WorkManager не идут в /sync параллельно. */
        private val GLOBAL_MUTEX = Mutex()
    }
}

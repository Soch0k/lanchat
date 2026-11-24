package com.lanchat.android.data

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/**
 * Single-flight обновление access/refresh-токенов.
 *
 * Двадцать параллельных запросов, получивших 401, должны сделать ровно один
 * `/auth/refresh`: первый берёт Mutex и ротирует refresh-токен, остальные ждут
 * и замечают, что access-токен уже изменился. Повторное использование старого
 * refresh-токена сервер считает компрометацией, поэтому гонка здесь недопустима.
 *
 * Отказ сервера (`401/403`) означает logout: токены очищаются, [onRejected]
 * вызывается один раз. Сетевые ошибки и `5xx` НЕ очищают сессию — токены
 * остаются, следующий запрос/переподключение попробует снова.
 */
class SingleFlightTokenRefresher(
    private val refreshCall: suspend (refreshToken: String) -> AuthSession,
    private val persist: suspend (AuthSession) -> Unit = {},
    private val onRejected: suspend () -> Unit = {},
) {
    private val mutex = Mutex()

    @Volatile
    private var active: AuthSession? = null

    /** Меняется при login/logout: старый refresh не должен перетереть новую сессию. */
    @Volatile
    private var generation = 0

    fun activate(session: AuthSession) {
        active = session
        generation++
    }

    fun clear() {
        active = null
        generation++
    }

    fun current(): AuthSession? = active

    fun accessToken(): String? = active?.accessToken

    fun refreshToken(): String? = active?.refreshToken

    /**
     * @param staleAccessToken токен, с которым только что получен 401. Если
     *        другой корутине уже удалось обновить сессию, refresh не повторяется.
     * @return новая сессия или null, если refresh отклонён/невозможен.
     * @throws ApiException при 5xx/429 и IOException при сетевой ошибке —
     *         сессия при этом сохраняется.
     */
    suspend fun refresh(staleAccessToken: String?): AuthSession? {
        val fast = active
        if (fast != null &&
            staleAccessToken != null &&
            fast.accessToken != staleAccessToken
        ) {
            return fast
        }

        return mutex.withLock {
            val current = active ?: return@withLock null
            if (staleAccessToken != null && current.accessToken != staleAccessToken) {
                return@withLock current
            }
            val refreshToken = current.refreshToken?.takeIf { it.isNotBlank() }
                ?: return@withLock null
            val requestGeneration = generation

            val refreshed = try {
                refreshCall(refreshToken)
            } catch (e: ApiException) {
                if (e.httpCode == 401 || e.httpCode == 403 ||
                    e.code == "AUTH_INVALID" ||
                    e.code == "AUTH_EXPIRED" ||
                    e.code == "SESSION_REVOKED"
                ) {
                    if (generation == requestGeneration) {
                        active = null
                        generation++
                        onRejected()
                    }
                    return@withLock null
                }
                // 429/5xx: сервер/сеть временно недоступны. Сессию не теряем.
                throw e
            }

            // Пока шёл запрос, пользователь вышел или вошёл заново: результат
            // старого refresh нельзя применять — refresh-токен уже ротирован.
            if (generation != requestGeneration) {
                return@withLock active
            }

            val merged = current.copy(
                accessToken = refreshed.accessToken,
                // Сервер ротирует refresh при каждом обновлении. Если поле не
                // пришло (не должно), сохраняем прежний, чтобы не потерять вход.
                refreshToken = refreshed.refreshToken?.takeIf { it.isNotBlank() }
                    ?: current.refreshToken,
                // После /me/password сервер отдаёт false: обязательная смена
                // завершена, и UI больше не должен блокировать чаты.
                mustChangePassword = refreshed.mustChangePassword,
            )
            active = merged
            generation++
            // Ошибка записи в DataStore не должна ронять уже успешный запрос:
            // в памяти токен актуален, а следующий refresh/перезапуск восстановит.
            runCatching { persist(merged) }
            merged
        }
    }

    /** Принудительный refresh для WS 4401 (access истёк, refresh ещё жив). */
    suspend fun refreshNow(): AuthSession? = refresh(active?.accessToken)
}

/**
 * Процесс-синглтон вокруг [PairingStore]: держит актуальную сессию в памяти и
 * обновляет зашифрованные токены в DataStore через [SingleFlightTokenRefresher].
 *
 * Экземпляр общий для UI, FGS и WorkManager; это гарантирует один refresh на
 * процесс и одинаковый access-токен во всех запросах.
 */
class SessionManager private constructor(context: Context) {

    private val store = PairingStore(context.applicationContext)

    @Volatile
    private var active: StoredSession? = null

    /** Меняется при login/logout, чтобы не применить устаревший refresh. */
    @Volatile
    private var authGeneration = 0

    private val stateMutex = Mutex()

    private val _sessionExpired = MutableStateFlow(0)

    /** Счётчик принудительных logout (4403/отказ refresh) для UI. */
    val sessionExpired: StateFlow<Int> = _sessionExpired.asStateFlow()

    private val refresher = SingleFlightTokenRefresher(
        refreshCall = { refreshToken ->
            val server = active?.server
                ?: throw SessionRejectedException()
            ApiClient(server).refreshSession(refreshToken)
        },
        onRejected = {
            stateMutex.withLock {
                authGeneration++
                active = null
                runCatching { store.clearSession() }
                _sessionExpired.value = _sessionExpired.value + 1
            }
        },
    )

    /** Читает сессию из зашифрованного DataStore (после старта процесса). */
    suspend fun load(): StoredSession? = stateMutex.withLock {
        // Не перетираем только что обновлённые refresh-токены старым снимком.
        active?.let { return@withLock it }
        val stored = store.currentSession()
        if (stored != null) {
            activate(stored)
        } else {
            active = null
            refresher.clear()
        }
        stored
    }

    fun activate(stored: StoredSession) {
        active = stored
        authGeneration++
        refresher.activate(stored.session)
        _sessionExpired.value = 0
    }

    fun activate(session: AuthSession, server: ServerConfig, deviceName: String) {
        activate(StoredSession(server = server, session = session, deviceName = deviceName))
    }

    fun current(): StoredSession? = active

    /** После logout не откатываемся к токенам refresher'а — только active. */
    fun currentSession(): AuthSession? = active?.session

    fun currentAccessToken(): String? = active?.session?.accessToken

    /** Возвращает актуальную сессию, при необходимости обновляя токены. */
    suspend fun refresh(staleAccessToken: String? = currentAccessToken()): AuthSession? {
        val generation = authGeneration
        val refreshed = refresher.refresh(staleAccessToken) ?: return null
        return stateMutex.withLock {
            // Пока шёл refresh, пользователь вышел/вошёл заново: старую пару
            // нельзя ни применить в памяти, ни записать в DataStore.
            if (authGeneration != generation) return@withLock refresher.current()
            val stored = active ?: return@withLock null
            val merged = stored.copy(session = refreshed)
            active = merged
            // Запись и logout сериализованы stateMutex: после logout токены
            // не «воскреснут» на следующем запуске. Ошибка DataStore не должна
            // ронять уже успешный refresh: в памяти токен актуален.
            runCatching {
                store.saveTokens(
                    refreshed.accessToken,
                    refreshed.refreshToken,
                    refreshed.mustChangePassword,
                )
            }
            refreshed
        }
    }

    /** WS 4401: refresh ещё жив, access истёк. */
    suspend fun refreshNow(): AuthSession? = refresh(currentAccessToken())

    /**
     * 4403 или подтверждённый отказ refresh: локальный logout.
     * @param expectedAccessToken если задан, очищает только эту сессию — старый
     *        сервис не должен стирать только что выполненный повторный вход.
     * @return true, если сессия действительно очищена.
     */
    suspend fun logoutLocal(expectedAccessToken: String? = null): Boolean =
        stateMutex.withLock {
            if (expectedAccessToken != null) {
                val currentToken = active?.session?.accessToken
                if (currentToken != null && currentToken != expectedAccessToken) {
                    return@withLock false
                }
            }
            active = null
            authGeneration++
            refresher.clear()
            store.clearSession()
            true
        }

    /** Сервер отклонил только что выданный access-токен. */
    suspend fun invalidate() = stateMutex.withLock {
        active = null
        authGeneration++
        refresher.clear()
        store.clearSession()
        Unit
    }

    /** Background-сервис сообщает UI, что сессия отозвана (4403). */
    fun notifySessionExpired() {
        _sessionExpired.value = _sessionExpired.value + 1
    }

    companion object {
        @Volatile
        private var instance: SessionManager? = null

        fun get(context: Context): SessionManager =
            instance ?: synchronized(this) {
                instance ?: SessionManager(context.applicationContext).also { instance = it }
            }
    }
}

/** Refresh/повторный запрос отклонён: нужен повторный вход. */
class SessionRejectedException(
    message: String = "Сессия истекла. Войдите заново",
) : java.io.IOException(message)

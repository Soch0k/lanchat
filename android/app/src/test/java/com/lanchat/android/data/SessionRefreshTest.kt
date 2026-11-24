package com.lanchat.android.data

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.atomic.AtomicInteger

/**
 * Refresh-токен ротируется сервером: повторное использование старого токена
 * означает отзыв сессии. Поэтому 20 параллельных 401 обязаны дать ровно один
 * `/auth/refresh`, а 5xx/сеть не должны очищать сессию.
 */
@OptIn(ExperimentalCoroutinesApi::class)
class SessionRefreshTest {

    @Test
    fun concurrent401RefreshesOnlyOnce() = runTest {
        val calls = AtomicInteger()
        val persisted = AtomicInteger()
        val gate = CompletableDeferred<Unit>()
        val refresher = SingleFlightTokenRefresher(
            refreshCall = {
                calls.incrementAndGet()
                gate.await()
                session(access = "access-2", refresh = "refresh-2")
            },
            persist = { persisted.incrementAndGet() },
        )
        refresher.activate(session(access = "access-1", refresh = "refresh-1"))

        val jobs = (1..20).map {
            async { refresher.refresh("access-1") }
        }
        runCurrent()
        gate.complete(Unit)
        val results = jobs.awaitAll()

        assertEquals(1, calls.get())
        assertEquals(1, persisted.get())
        assertTrue(results.all { it?.accessToken == "access-2" })
        assertEquals("refresh-2", refresher.current()?.refreshToken)
    }

    @Test
    fun staleCallerReusesFreshTokenWithoutSecondRefresh() = runTest {
        val calls = AtomicInteger()
        val refresher = SingleFlightTokenRefresher(
            refreshCall = {
                calls.incrementAndGet()
                session(access = "access-2", refresh = "refresh-2")
            },
        )
        refresher.activate(session(access = "access-1", refresh = "refresh-1"))

        val first = refresher.refresh("access-1")
        val second = refresher.refresh("access-1")

        assertEquals("access-2", first?.accessToken)
        assertEquals("access-2", second?.accessToken)
        assertEquals(1, calls.get())
    }

    @Test
    fun rejectedRefreshClearsSessionOnce() = runTest {
        val rejected = AtomicInteger()
        val calls = AtomicInteger()
        val refresher = SingleFlightTokenRefresher(
            refreshCall = {
                calls.incrementAndGet()
                throw ApiException(401, "AUTH_INVALID", "refresh отозван")
            },
            onRejected = { rejected.incrementAndGet() },
        )
        refresher.activate(session(access = "access-1", refresh = "refresh-1"))

        val results = (1..10).map {
            async { refresher.refresh("access-1") }
        }.awaitAll()

        assertTrue(results.all { it == null })
        assertEquals(1, calls.get())
        assertEquals(1, rejected.get())
        assertNull(refresher.current())
    }

    @Test
    fun serverErrorKeepsSessionForRetry() = runTest {
        val rejected = AtomicInteger()
        val refresher = SingleFlightTokenRefresher(
            refreshCall = {
                throw ApiException(503, "CLEANUP_IN_PROGRESS", "занято")
            },
            onRejected = { rejected.incrementAndGet() },
        )
        refresher.activate(session(access = "access-1", refresh = "refresh-1"))

        val error = runCatching { refresher.refresh("access-1") }.exceptionOrNull()

        assertTrue(error is ApiException)
        assertEquals(503, (error as ApiException).httpCode)
        assertEquals(0, rejected.get())
        assertNotNull(refresher.current())
        assertEquals("access-1", refresher.current()?.accessToken)
    }

    @Test
    fun refreshClearsTemporaryPasswordFlagAfterChange() = runTest {
        val refresher = SingleFlightTokenRefresher(
            refreshCall = {
                session(access = "access-2", refresh = "refresh-2", mustChange = false)
            },
        )
        refresher.activate(
            session(access = "access-1", refresh = "refresh-1", mustChange = true),
        )

        val refreshed = refresher.refresh("access-1")

        assertEquals("access-2", refreshed?.accessToken)
        assertEquals(false, refreshed?.mustChangePassword)
        assertEquals(false, refresher.current()?.mustChangePassword)
    }

    @Test
    fun refreshKeepsTemporaryPasswordFlagWhileServerRequiresChange() = runTest {
        val refresher = SingleFlightTokenRefresher(
            refreshCall = {
                session(access = "access-2", refresh = "refresh-2", mustChange = true)
            },
        )
        refresher.activate(
            session(access = "access-1", refresh = "refresh-1", mustChange = true),
        )

        val refreshed = refresher.refresh("access-1")

        assertEquals(true, refreshed?.mustChangePassword)
        assertEquals(true, refresher.current()?.mustChangePassword)
    }

    private fun session(
        access: String,
        refresh: String,
        mustChange: Boolean = false,
    ) = AuthSession(
        userId = "user-1",
        username = "user",
        fullName = "Сотрудник",
        role = "employee",
        accessToken = access,
        refreshToken = refresh,
        deviceId = "device-1",
        mustChangePassword = mustChange,
    )
}

package com.lanchat.android.data

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AuthProtocolTest {

    private val user = JSONObject()
        .put("id", "user-1")
        .put("username", "ivanov")
        .put("full_name", "Иванов Иван")
        .put("role", "manager")

    @Test
    fun loginParsesMustChangePasswordAndProfile() {
        val session = AuthProtocol.parse(
            JSONObject()
                .put("access_token", "access-1")
                .put("refresh_token", "refresh-1")
                .put("device_id", "device-1")
                .put("must_change_password", true)
                .put("user", user),
        )

        assertEquals("user-1", session.userId)
        assertEquals("ivanov", session.username)
        assertEquals("Иванов Иван", session.fullName)
        assertEquals("manager", session.role)
        assertEquals("access-1", session.accessToken)
        assertEquals("refresh-1", session.refreshToken)
        assertEquals("device-1", session.deviceId)
        assertTrue(session.mustChangePassword)
    }

    @Test
    fun redeemWithoutFlagDefaultsToFalse() {
        val session = AuthProtocol.parse(
            JSONObject()
                .put("access_token", "access-2")
                .put("user_id", "user-2")
                .put("user", JSONObject().put("username", "petrov")),
        )

        assertEquals("user-2", session.userId)
        assertEquals("petrov", session.username)
        assertEquals("employee", session.role)
        assertFalse(session.mustChangePassword)
    }

    @Test
    fun refreshWithoutMustChangeClearsTemporaryPasswordFlag() {
        val session = AuthProtocol.parse(
            JSONObject()
                .put("access_token", "access-3")
                .put("refresh_token", "refresh-3")
                .put("must_change_password", false),
        )

        assertEquals("access-3", session.accessToken)
        assertEquals("", session.userId)
        assertFalse(session.mustChangePassword)
    }

    @Test
    fun missingAccessTokenIsAnAuthError() {
        val error = runCatching {
            AuthProtocol.parse(JSONObject().put("must_change_password", true))
        }.exceptionOrNull()

        assertTrue(error is ApiException)
        assertEquals("AUTH_INVALID", (error as ApiException).code)
    }
}

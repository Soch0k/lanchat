package com.lanchat.android.data

import org.json.JSONObject

/**
 * Разбор ответов `/auth/login`, `/auth/pairing/redeem` и `/auth/refresh`.
 *
 * `must_change_password` — обязательный флаг для сценария временного пароля:
 * пока он `true`, сервер разрешает только `GET /me` и `POST /me/password`.
 */
object AuthProtocol {

    fun parse(json: JSONObject): AuthSession {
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
}

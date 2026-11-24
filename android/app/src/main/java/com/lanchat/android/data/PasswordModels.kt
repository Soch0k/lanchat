package com.lanchat.android.data

import java.nio.charset.StandardCharsets

/** Клиентская валидация формы обязательной смены временного пароля. */
enum class PasswordChangeError {
    CURRENT_REQUIRED,
    NEW_REQUIRED,
    NEW_TOO_SHORT,
    NEW_TOO_LONG,
    SAME_AS_CURRENT,
    CONFIRM_MISMATCH,
}

object PasswordChangeRules {
    const val MIN_LENGTH = 10
    const val MAX_LENGTH = 256

    /**
     * Сервер проверяет те же ограничения (минимум 10 символов), но клиент
     * обязан показать ошибку до запроса — иначе при `must_change_password`
     * каждое действие получало бы повторяющийся `403`.
     */
    fun validate(
        currentPassword: String,
        newPassword: String,
        confirmation: String,
    ): PasswordChangeError? {
        if (currentPassword.isEmpty()) return PasswordChangeError.CURRENT_REQUIRED
        if (newPassword.isEmpty()) return PasswordChangeError.NEW_REQUIRED
        if (newPassword.codePointCount(0, newPassword.length) < MIN_LENGTH) {
            return PasswordChangeError.NEW_TOO_SHORT
        }
        if (newPassword.codePointCount(0, newPassword.length) > MAX_LENGTH ||
            newPassword.toByteArray(StandardCharsets.UTF_8).size > 1024
        ) {
            return PasswordChangeError.NEW_TOO_LONG
        }
        if (newPassword == currentPassword) return PasswordChangeError.SAME_AS_CURRENT
        if (newPassword != confirmation) return PasswordChangeError.CONFIRM_MISMATCH
        return null
    }
}

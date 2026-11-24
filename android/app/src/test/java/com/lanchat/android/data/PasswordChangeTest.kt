package com.lanchat.android.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class PasswordChangeTest {

    private val current = "temporary-123"

    @Test
    fun requiresCurrentAndNewPassword() {
        assertEquals(
            PasswordChangeError.CURRENT_REQUIRED,
            PasswordChangeRules.validate("", "new-password-1", "new-password-1"),
        )
        assertEquals(
            PasswordChangeError.NEW_REQUIRED,
            PasswordChangeRules.validate(current, "", ""),
        )
    }

    @Test
    fun enforcesMinimumAndMaximumLength() {
        assertEquals(
            PasswordChangeError.NEW_TOO_SHORT,
            PasswordChangeRules.validate(current, "123456789", "123456789"),
        )
        assertNull(
            PasswordChangeRules.validate(current, "1234567890", "1234567890"),
        )
        assertEquals(
            PasswordChangeError.NEW_TOO_LONG,
            PasswordChangeRules.validate(current, "x".repeat(257), "x".repeat(257)),
        )
        assertNull(
            PasswordChangeRules.validate(current, "x".repeat(256), "x".repeat(256)),
        )
    }

    @Test
    fun acceptsCyrillicPasswordOfTenCodePoints() {
        assertNull(
            PasswordChangeRules.validate(
                current,
                "пароль-из-десяти",
                "пароль-из-десяти",
            ),
        )
    }

    @Test
    fun rejectsSamePasswordAndMismatchedConfirmation() {
        assertEquals(
            PasswordChangeError.SAME_AS_CURRENT,
            PasswordChangeRules.validate(current, current, current),
        )
        assertEquals(
            PasswordChangeError.CONFIRM_MISMATCH,
            PasswordChangeRules.validate(current, "new-password-1", "new-password-2"),
        )
    }
}

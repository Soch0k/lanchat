package com.lanchat.android.data

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class UpdateProtocolTest {

    @Test
    fun parsesAvailableUpdateFromServerManifest() {
        val update = UpdateProtocol.parse(
            JSONObject()
                .put("update_available", true)
                .put("latest_version", "0.3.0")
                .put(
                    "download_url",
                    "/api/v1/client/update/file/android",
                )
                .put("sha256", "AB:CD")
                .put("mandatory", true)
                .put("notes", "Критичные исправления"),
        )

        assertTrue(update.updateAvailable)
        assertEquals("0.3.0", update.latestVersion)
        assertEquals("abcd", update.sha256)
        assertTrue(update.mandatory)
        assertEquals("Критичные исправления", update.notes)
    }

    @Test
    fun emptyNoContentResponseMeansNoUpdate() {
        val update = UpdateProtocol.parse(JSONObject())

        assertFalse(update.updateAvailable)
        assertFalse(update.mandatory)
        assertEquals("", update.latestVersion)
        assertNull(update.sha256)
    }

    @Test
    fun updateAvailableWithoutVersionIsIgnored() {
        val update = UpdateProtocol.parse(
            JSONObject()
                .put("update_available", true)
                .put("latest_version", "   ")
                .put("download_url", "/api/v1/client/update/file/android"),
        )

        assertFalse(update.updateAvailable)
    }

    @Test
    fun resolvesRelativeAndTrustedAbsoluteDownloadUrl() {
        val origin = "https://192.168.10.6:8443"
        assertEquals(
            "https://192.168.10.6:8443/api/v1/client/update/file/android",
            UpdateProtocol.resolveDownloadUrl(
                origin,
                "/api/v1/client/update/file/android",
            ),
        )
        assertEquals(
            "https://cdn.example/lanchat.apk",
            UpdateProtocol.resolveDownloadUrl(origin, "https://cdn.example/lanchat.apk"),
        )
        assertEquals(
            "https://192.168.10.6:8443/files/lanchat.apk",
            UpdateProtocol.resolveDownloadUrl(origin, "files/lanchat.apk"),
        )
    }

    @Test
    fun rejectsUnsafeDownloadUrls() {
        val origin = "https://192.168.10.6:8443"
        assertNull(UpdateProtocol.resolveDownloadUrl(origin, "http://192.168.10.6/lanchat.apk"))
        assertNull(UpdateProtocol.resolveDownloadUrl(origin, "javascript:alert(1)"))
        assertNull(UpdateProtocol.resolveDownloadUrl(origin, "   "))
        assertNull(UpdateProtocol.resolveDownloadUrl("http://insecure", "/lanchat.apk"))
    }

    @Test
    fun buildsEncodedAndroidVersionCheckUrl() {
        assertEquals(
            "https://192.168.10.6:8443/api/v1/client/update" +
                "?platform=android&version=0.1.0-debug",
            UpdateProtocol.updateCheckUrl(
                "https://192.168.10.6:8443/",
                "0.1.0-debug",
            ),
        )
        assertEquals(
            "https://192.168.10.6:8443/api/v1/client/update" +
                "?platform=android&version=0.1.0%2B2",
            UpdateProtocol.updateCheckUrl("https://192.168.10.6:8443", "0.1.0+2"),
        )
    }

    @Test
    fun sanitizesApkFileName() {
        assertEquals("LanChat-0.3.0.apk", UpdateProtocol.safeApkFileName("0.3.0"))
        assertEquals(
            "LanChat-0.3.0_debug.apk",
            UpdateProtocol.safeApkFileName("0.3.0/debug"),
        )
        assertEquals("LanChat-latest.apk", UpdateProtocol.safeApkFileName("///"))
    }
}

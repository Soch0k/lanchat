package com.lanchat.android.data

import org.junit.Assert.assertEquals
import org.junit.Assert.fail
import org.junit.Test

class PairingPayloadTest {

    private val fingerprint = "a".repeat(64)

    @Test
    fun parsesV2PayloadWithUserId() {
        val payload = PairingPayload.parse(
            "lanchat://192.168.1.10:8443?fp=$fingerprint&pair=one-time&v=2&uid=user-1",
        )

        assertEquals("192.168.1.10", payload.server.host)
        assertEquals(8443, payload.server.port)
        assertEquals(fingerprint, payload.server.fingerprint)
        assertEquals("one-time", payload.pairingToken)
        assertEquals("user-1", payload.userId)
    }

    @Test
    fun prefersCaFingerprintOverLeafPin() {
        val caFingerprint = "b".repeat(64)
        val payload = PairingPayload.parse(
            "lanchat://host:8443?fp=$fingerprint&cafp=$caFingerprint&pair=t&v=2",
        )
        assertEquals(caFingerprint, payload.server.fingerprint)
    }

    @Test
    fun preservesPlusInPairingToken() {
        val payload = PairingPayload.parse("lanchat://host:8443?fp=$fingerprint&pair=abc+def&v=2")
        assertEquals("abc+def", payload.pairingToken)
    }

    @Test
    fun parsesV1PayloadAndDefaultPort() {
        val payload = PairingPayload.parse("lanchat://server.local?fp=$fingerprint&pair=t&v=1")

        assertEquals("server.local", payload.server.host)
        assertEquals(ServerConfig.DEFAULT_PORT, payload.server.port)
    }

    @Test
    fun parsesIpv6AndRemovesBrackets() {
        val payload = PairingPayload.parse("lanchat://[fe80::1]:9443?fp=$fingerprint&pair=t&v=2")

        assertEquals("fe80::1", payload.server.host)
        assertEquals(9443, payload.server.port)
    }

    @Test
    fun rejectsForeignSchemeAndBadFingerprint() {
        assertFails { PairingPayload.parse("https://host:8443?fp=$fingerprint&pair=t&v=2") }
        assertFails { PairingPayload.parse("lanchat://host:8443?fp=not-a-hash&pair=t&v=2") }
        assertFails { PairingPayload.parse("lanchat://host:8443?fp=$fingerprint&pair=t&v=3") }
    }

    @Test
    fun serverInputParsing() {
        val config = ServerConfig.fromUserInput("https://192.168.1.10:9443/api/v1", fingerprint)
        assertEquals("192.168.1.10", config.host)
        assertEquals(9443, config.port)
        assertEquals("https://192.168.1.10:9443/api/v1", config.apiBaseUrl)
        assertEquals("wss://192.168.1.10:9443/api/v1/ws", config.webSocketUrl)
    }

    @Test
    fun defaultServerInputIsReadyForFallbackLogin() {
        val config = ServerConfig.fromUserInput(ServerConfig.DEFAULT_SERVER_INPUT, fingerprint)
        assertEquals("192.168.10.6", config.host)
        assertEquals(8443, config.port)
        assertEquals("https://192.168.10.6:8443/api/v1", config.apiBaseUrl)
        assertEquals("https://192.168.10.6:8443", config.originUrl)
    }

    @Test
    fun fingerprintNormalizationAcceptsColonsAndPrefix() {
        val grouped = fingerprint.chunked(2).joinToString(":")
        assertEquals(fingerprint, PairingPayload.normalizeFingerprint("SHA256:$grouped"))
    }

    private fun assertFails(block: () -> Unit) {
        try {
            block()
            fail("Ожидалось исключение")
        } catch (expected: IllegalArgumentException) {
            // ok
        }
    }
}

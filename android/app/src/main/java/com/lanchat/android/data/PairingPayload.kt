package com.lanchat.android.data

import java.net.URI
import java.net.URLDecoder

class PairingFormatException(message: String) : IllegalArgumentException(message)

/**
 * Разбор QR-кода `lanchat://host:port?fp=<leaf SHA-256>&cafp=<CA SHA-256>&pair=<token>&v=2`.
 * Новые QR содержат `cafp` — стабильный отпечаток CA; `fp` оставлен для
 * совместимости со старыми клиентами. Пароль в QR не входит.
 */
object PairingPayload {

    fun parse(rawPayload: String): PairingConfig {
        val raw = rawPayload.trim()
        if (raw.isEmpty()) throw PairingFormatException("Пустой QR-код")

        val uri = try {
            URI(raw)
        } catch (e: Exception) {
            throw PairingFormatException("Некорректный QR-код: не удалось прочитать адрес")
        }

        if (uri.scheme?.equals("lanchat", ignoreCase = true) != true) {
            throw PairingFormatException("Это не QR-код LanChat")
        }

        val host = extractHost(uri)
        if (host.isNullOrBlank()) {
            throw PairingFormatException("В QR-коде не указан адрес сервера")
        }

        val port = if (uri.port == -1) ServerConfig.DEFAULT_PORT else uri.port
        if (port !in 1..65535) throw PairingFormatException("В QR-коде неверный порт")

        val params = parseQuery(uri.rawQuery)
        val version = params["v"]?.toIntOrNull() ?: SUPPORTED_QR_VERSION
        if (version !in MIN_QR_VERSION..SUPPORTED_QR_VERSION) {
            throw PairingFormatException("Версия QR-кода не поддерживается: $version")
        }

        // cafp (CA pin) переживает перевыпуск leaf-сертификата. Старые QR
        // содержат только fp — принимаем их как leaf-pin.
        val fingerprint = normalizeFingerprint(
            params["cafp"] ?: params["fp"]
            ?: throw PairingFormatException(
                "В QR-коде нет отпечатка CA или сертификата (cafp/fp)",
            ),
        )
        val pairingToken = params["pair"]?.takeIf { it.isNotBlank() }
            ?: params["pairing_token"]?.takeIf { it.isNotBlank() }
            ?: throw PairingFormatException("В QR-коде нет одноразового токена (pair)")
        val userId = (params["uid"] ?: params["user_id"])?.takeIf { it.isNotBlank() }

        return PairingConfig(
            server = ServerConfig(host = host, port = port, fingerprint = fingerprint),
            pairingToken = pairingToken,
            userId = userId,
            rawPayload = raw,
        )
    }

    /** Приводит SHA-256 fingerprint к 64 hex-символам нижнего регистра. */
    fun normalizeFingerprint(raw: String): String {
        var value = raw.trim()
        if (value.startsWith("sha256:", ignoreCase = true)) {
            value = value.substring("sha256:".length)
        }
        value = value.replace(":", "").replace(" ", "").replace("-", "")
        if (value.length != 64 || value.any { it !in HEX_DIGITS }) {
            throw PairingFormatException("Неверный отпечаток сертификата: нужно 64 hex-символа SHA-256")
        }
        return value.lowercase()
    }

    /**
     * Java URI может вернуть IPv6-host с квадратными скобками. Храним host
     * без скобок; ServerConfig добавит их при построении URL.
     */
    private fun extractHost(uri: URI): String? {
        uri.host?.let { return it.trim().removeSurrounding("[", "]") }
        val authority = uri.authority?.substringAfterLast('@') ?: return null
        return if (authority.startsWith("[")) {
            authority.substringAfter('[').substringBefore(']').trim()
        } else {
            authority.substringBefore(':').trim()
        }
    }

    private fun parseQuery(rawQuery: String?): Map<String, String> {
        if (rawQuery.isNullOrBlank()) return emptyMap()
        return buildMap {
            rawQuery.split('&').forEach { pair ->
                val index = pair.indexOf('=')
                if (index <= 0) return@forEach
                val key = decode(pair.substring(0, index))
                val value = decode(pair.substring(index + 1))
                put(key, value)
            }
        }
    }

    private fun decode(value: String): String = try {
        // '+' в query — часть токена, а не пробел: экранируем его перед URLDecoder.
        URLDecoder.decode(value.replace("+", "%2B"), "UTF-8")
    } catch (e: Exception) {
        value
    }

    private const val HEX_DIGITS = "0123456789abcdefABCDEF"
    private const val MIN_QR_VERSION = 1
    private const val SUPPORTED_QR_VERSION = 2
}

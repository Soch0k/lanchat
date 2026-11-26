package com.lanchat.android.data

/** Адрес сервера и SHA-256 fingerprint CA (или leaf для старых QR). */
data class ServerConfig(
    val host: String,
    val port: Int,
    val fingerprint: String,
) {
    val apiBaseUrl: String
        get() = "https://${hostForUrl(host)}:$port/api/v1"

    val webSocketUrl: String
        get() = "wss://${hostForUrl(host)}:$port/api/v1/ws"

    /** Корень сервера без `/api/v1`: для публичных ссылок обновлений и CA. */
    val originUrl: String
        get() = "https://${hostForUrl(host)}:$port"

    val displayAddress: String
        get() = if (host.contains(':')) "[$host]:$port" else "$host:$port"

    companion object {
        const val DEFAULT_PORT = 8443

        /** Подставляется в резервный вход, если QR ещё не сканировали. */
        const val DEFAULT_SERVER_INPUT = "https://192.168.10.6:8443"

        fun hostForUrl(host: String): String {
            val trimmed = host.trim().removeSurrounding("[", "]")
            return if (trimmed.contains(':')) "[$trimmed]" else trimmed
        }

        /**
         * Ручной ввод для fallback-входа: `host`, `host:port`, `https://host:port`.
         * Отпечаток обязателен: сервер использует собственный CA.
         */
        fun fromUserInput(input: String, fingerprint: String): ServerConfig {
            val normalizedFingerprint = PairingPayload.normalizeFingerprint(fingerprint)
            val (host, port) = parseAddress(input)
            return ServerConfig(host = host, port = port, fingerprint = normalizedFingerprint)
        }

        /** Разбирает адрес без отпечатка: нужен для первичного получения CA. */
        fun parseAddress(input: String): Pair<String, Int> {
            var value = input.trim()
            for (prefix in listOf("https://", "http://", "wss://", "ws://")) {
                if (value.startsWith(prefix, ignoreCase = true)) {
                    value = value.substring(prefix.length)
                    break
                }
            }
            value = value.substringBefore('/').substringBefore('?').trim()
            require(value.isNotBlank()) { "Укажите адрес сервера" }

            val (host, port) = splitHostPort(value)
            require(host.isNotBlank()) { "Укажите адрес сервера" }
            require(port in 1..65535) { "Порт должен быть от 1 до 65535" }
            return host to port
        }

        private fun splitHostPort(value: String): Pair<String, Int> {
            if (value.startsWith("[")) {
                val closing = value.indexOf(']')
                require(closing > 1) { "Неверный адрес IPv6" }
                val host = value.substring(1, closing)
                val rest = value.substring(closing + 1)
                val port = when {
                    rest.isEmpty() -> DEFAULT_PORT
                    rest.startsWith(":") -> rest.drop(1).toIntOrNull()
                        ?: throw IllegalArgumentException("Неверный порт")
                    else -> throw IllegalArgumentException("Неверный адрес сервера")
                }
                return host to port
            }

            val colonCount = value.count { it == ':' }
            return when (colonCount) {
                0 -> value to DEFAULT_PORT
                1 -> {
                    val host = value.substringBefore(':')
                    val port = value.substringAfter(':').toIntOrNull()
                        ?: throw IllegalArgumentException("Неверный порт")
                    host to port
                }
                else -> throw IllegalArgumentException("Для IPv6 укажите адрес в квадратных скобках: [адрес]:порт")
            }
        }
    }
}

/** Содержимое QR-кода до redeem. Токен одноразовый, TTL около 10 минут. */
data class PairingConfig(
    val server: ServerConfig,
    val pairingToken: String,
    val userId: String?,
    val rawPayload: String,
)

/** Ответ /auth/login или /auth/pairing/redeem. */
data class AuthSession(
    val userId: String,
    val username: String,
    val fullName: String,
    val role: String,
    val accessToken: String,
    val refreshToken: String?,
    val deviceId: String?,
    val mustChangePassword: Boolean = false,
) {
    val displayName: String
        get() = fullName.ifBlank { username.ifBlank { "Сотрудник" } }
}

data class StoredSession(
    val server: ServerConfig,
    val session: AuthSession,
    val deviceName: String,
)

/** Снимок DataStore для загрузки UI и сервиса. */
data class StoreSnapshot(
    val server: ServerConfig?,
    val pendingPairingToken: String?,
    val userId: String?,
    val deviceName: String,
    val session: AuthSession?,
)

data class HealthInfo(
    val status: String,
    val version: String?,
)

data class ServerInfoDto(
    val name: String,
    val version: String,
    val protocol: Int,
    val serverEpoch: String?,
)

/** Ответ `GET /me` после смены пароля; токены здесь не возвращаются. */
data class MeProfileDto(
    val userId: String,
    val username: String,
    val fullName: String,
    val role: String,
    val mustChangePassword: Boolean,
)

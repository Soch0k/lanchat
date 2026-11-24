package com.lanchat.android.data

import android.content.Context
import android.os.Build
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.emptyPreferences
import androidx.datastore.preferences.core.intPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.flow.catch
import kotlinx.coroutines.flow.first
import java.io.IOException

private val Context.lanChatDataStore: DataStore<Preferences> by preferencesDataStore(
    name = "lanchat_config",
)

/**
 * Конфигурация сервера + токены. Токены шифруются Android Keystore (TokenCipher)
 * и лежат в DataStore только в виде ciphertext.
 *
 * Backup приложения выключен в manifest: перенос ciphertext без ключа Keystore
 * бессмысленен, а восстанавливать сессию на другом устройстве не требуется.
 */
class PairingStore(context: Context) {

    private val appContext = context.applicationContext
    private val dataStore = appContext.lanChatDataStore
    private val tokenCipher = TokenCipher()

    suspend fun snapshot(): StoreSnapshot {
        val prefs = readPreferences()
        val server = readServer(prefs)
        return StoreSnapshot(
            server = server,
            pendingPairingToken = prefs[Keys.PAIRING_TOKEN]?.let { tokenCipher.decrypt(it) },
            userId = prefs[Keys.USER_ID],
            deviceName = prefs[Keys.DEVICE_NAME] ?: defaultDeviceName(),
            // Сессия без сервера/отпечатка бессмысленна: не пускаем в чаты.
            session = if (server != null) readSession(prefs) else null,
        )
    }

    suspend fun currentSession(): StoredSession? {
        val snapshot = snapshot()
        val server = snapshot.server ?: return null
        val session = snapshot.session ?: return null
        return StoredSession(server = server, session = session, deviceName = snapshot.deviceName)
    }

    suspend fun savePairing(config: PairingConfig, deviceName: String) {
        val encryptedPairingToken = tokenCipher.encrypt(config.pairingToken)
        dataStore.edit { prefs ->
            prefs[Keys.HOST] = config.server.host
            prefs[Keys.PORT] = config.server.port
            prefs[Keys.FINGERPRINT] = config.server.fingerprint
            prefs[Keys.PAIRING_TOKEN] = encryptedPairingToken
            prefs[Keys.DEVICE_NAME] = deviceName
            val userId = config.userId?.takeIf { it.isNotBlank() }
            if (userId != null) {
                prefs[Keys.USER_ID] = userId
            } else {
                prefs.remove(Keys.USER_ID)
            }

            // Новый QR — это новый сервер/пользователь; старую сессию не смешиваем.
            prefs.remove(Keys.ACCESS_TOKEN)
            prefs.remove(Keys.REFRESH_TOKEN)
            prefs.remove(Keys.USERNAME)
            prefs.remove(Keys.FULL_NAME)
            prefs.remove(Keys.ROLE)
            prefs.remove(Keys.MUST_CHANGE_PASSWORD)
        }
    }

    suspend fun saveSession(
        session: AuthSession,
        server: ServerConfig,
        deviceName: String,
    ) {
        val encryptedAccess = tokenCipher.encrypt(session.accessToken)
        val encryptedRefresh = session.refreshToken
            ?.takeIf { it.isNotBlank() }
            ?.let { tokenCipher.encrypt(it) }

        dataStore.edit { prefs ->
            prefs[Keys.HOST] = server.host
            prefs[Keys.PORT] = server.port
            prefs[Keys.FINGERPRINT] = server.fingerprint
            prefs[Keys.DEVICE_NAME] = deviceName
            prefs[Keys.USER_ID] = session.userId
            prefs[Keys.USERNAME] = session.username
            prefs[Keys.FULL_NAME] = session.fullName
            prefs[Keys.ROLE] = session.role
            prefs[Keys.MUST_CHANGE_PASSWORD] = session.mustChangePassword
            prefs[Keys.ACCESS_TOKEN] = encryptedAccess
            if (encryptedRefresh != null) {
                prefs[Keys.REFRESH_TOKEN] = encryptedRefresh
            } else {
                prefs.remove(Keys.REFRESH_TOKEN)
            }

            // Pairing-токен одноразовый: после успешного redeem он больше не нужен.
            prefs.remove(Keys.PAIRING_TOKEN)
        }
    }

    /**
     * Обновляет только токены после `/auth/refresh`. Остальные поля сессии
     * (userId, ФИО, роль) не перезаписываются: refresh-ответ их не содержит.
     * `mustChangePassword` записывается, если сервер прислал флаг в refresh:
     * после успешной смены пароля он должен сброситься и на диске.
     */
    suspend fun saveTokens(
        accessToken: String,
        refreshToken: String?,
        mustChangePassword: Boolean? = null,
    ) {
        val encryptedAccess = tokenCipher.encrypt(accessToken)
        val encryptedRefresh = refreshToken
            ?.takeIf { it.isNotBlank() }
            ?.let { tokenCipher.encrypt(it) }
        dataStore.edit { prefs ->
            prefs[Keys.ACCESS_TOKEN] = encryptedAccess
            if (encryptedRefresh != null) {
                prefs[Keys.REFRESH_TOKEN] = encryptedRefresh
            } else {
                prefs.remove(Keys.REFRESH_TOKEN)
            }
            if (mustChangePassword != null) {
                prefs[Keys.MUST_CHANGE_PASSWORD] = mustChangePassword
            }
        }
    }

    /** Выход: сервер и отпечаток сохраняются для повторного входа. */
    suspend fun clearSession() {
        dataStore.edit { prefs ->
            prefs.remove(Keys.ACCESS_TOKEN)
            prefs.remove(Keys.REFRESH_TOKEN)
            prefs.remove(Keys.PAIRING_TOKEN)
            prefs.remove(Keys.USERNAME)
            prefs.remove(Keys.FULL_NAME)
            prefs.remove(Keys.ROLE)
            prefs.remove(Keys.MUST_CHANGE_PASSWORD)
        }
    }

    suspend fun clearAll() {
        dataStore.edit { prefs -> prefs.clear() }
    }

    suspend fun updateDeviceName(deviceName: String) {
        dataStore.edit { prefs -> prefs[Keys.DEVICE_NAME] = deviceName }
    }

    private suspend fun readPreferences(): Preferences =
        dataStore.data
            .catch { exception ->
                if (exception is IOException) {
                    emit(emptyPreferences())
                } else {
                    throw exception
                }
            }
            .first()

    private fun readServer(prefs: Preferences): ServerConfig? {
        val host = prefs[Keys.HOST]?.takeIf { it.isNotBlank() } ?: return null
        val fingerprint = prefs[Keys.FINGERPRINT]?.takeIf { it.isNotBlank() } ?: return null
        val normalizedFingerprint = runCatching {
            PairingPayload.normalizeFingerprint(fingerprint)
        }.getOrNull() ?: return null
        return ServerConfig(
            host = host,
            port = prefs[Keys.PORT] ?: ServerConfig.DEFAULT_PORT,
            fingerprint = normalizedFingerprint,
        )
    }

    private fun readSession(prefs: Preferences): AuthSession? {
        val encryptedAccess = prefs[Keys.ACCESS_TOKEN] ?: return null
        val accessToken = tokenCipher.decrypt(encryptedAccess) ?: return null
        return AuthSession(
            userId = prefs[Keys.USER_ID].orEmpty(),
            username = prefs[Keys.USERNAME].orEmpty(),
            fullName = prefs[Keys.FULL_NAME].orEmpty(),
            role = prefs[Keys.ROLE].orEmpty().ifBlank { "employee" },
            accessToken = accessToken,
            refreshToken = prefs[Keys.REFRESH_TOKEN]?.let { tokenCipher.decrypt(it) },
            deviceId = null,
            mustChangePassword = prefs[Keys.MUST_CHANGE_PASSWORD] ?: false,
        )
    }

    private object Keys {
        val HOST = stringPreferencesKey("server_host")
        val PORT = intPreferencesKey("server_port")
        val FINGERPRINT = stringPreferencesKey("server_fingerprint")
        val PAIRING_TOKEN = stringPreferencesKey("pairing_token_enc")
        val USER_ID = stringPreferencesKey("user_id")
        val USERNAME = stringPreferencesKey("username")
        val FULL_NAME = stringPreferencesKey("full_name")
        val ROLE = stringPreferencesKey("role")
        val DEVICE_NAME = stringPreferencesKey("device_name")
        val MUST_CHANGE_PASSWORD = booleanPreferencesKey("must_change_password")
        val ACCESS_TOKEN = stringPreferencesKey("access_token_enc")
        val REFRESH_TOKEN = stringPreferencesKey("refresh_token_enc")
    }

    companion object {
        fun defaultDeviceName(): String {
            val model = Build.MODEL?.trim().orEmpty()
            return if (model.isBlank()) "Android" else "Android · ${model.take(48)}"
        }
    }
}

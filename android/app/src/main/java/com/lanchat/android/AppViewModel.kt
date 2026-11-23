package com.lanchat.android

import android.app.Application
import androidx.core.app.NotificationManagerCompat
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.lanchat.android.data.ApiClient
import com.lanchat.android.data.ApiException
import com.lanchat.android.data.AuthSession
import com.lanchat.android.data.PairingPayload
import com.lanchat.android.data.PairingStore
import com.lanchat.android.data.ServerConfig
import com.lanchat.android.data.toUserMessage
import com.lanchat.android.net.LanNetwork
import com.lanchat.android.service.ServiceController
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.catch
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

enum class Screen {
    Loading,
    Pairing,
    Login,
    Chats,
}

data class AppUiState(
    val screen: Screen = Screen.Loading,
    val server: ServerConfig? = null,
    val pendingPairingToken: String? = null,
    val session: AuthSession? = null,
    val deviceName: String = "Android",
    val onLan: Boolean = false,
    val busy: Boolean = false,
    val statusMessage: String? = null,
    val error: String? = null,
    val notificationsEnabled: Boolean = true,
)

class AppViewModel(application: Application) : AndroidViewModel(application) {

    private val app = application
    private val store = PairingStore(application)
    private val _uiState = MutableStateFlow(AppUiState())
    val uiState: StateFlow<AppUiState> = _uiState.asStateFlow()

    init {
        loadFromStore()
        observeNetwork()
        refreshNotifications()
    }

    fun onQrScanned(rawPayload: String) {
        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update { it.copy(busy = true, error = null, statusMessage = null) }
            try {
                val pairing = PairingPayload.parse(rawPayload)
                val deviceName = currentDeviceName()
                store.savePairing(pairing, deviceName)
                _uiState.update {
                    it.copy(
                        screen = Screen.Pairing,
                        server = pairing.server,
                        pendingPairingToken = pairing.pairingToken,
                        session = null,
                        busy = false,
                        statusMessage = null,
                        error = null,
                    )
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update { it.copy(busy = false, error = e.toUserMessage()) }
            }
        }
    }

    fun retryRedeem() {
        val state = _uiState.value
        val server = state.server
        if (server == null) {
            showError("Сначала отсканируйте QR-код в desktop-клиенте")
            return
        }
        val token = state.pendingPairingToken
        if (token == null) {
            showError("Сохранённый QR-код больше не действителен. Отсканируйте новый")
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update {
                it.copy(
                    onLan = false,
                    error = null,
                    statusMessage = "Подключитесь к Wi-Fi или локальной сети. Мобильный интернет для сервера не используется.",
                )
            }
            return
        }

        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update { it.copy(busy = true, error = null, statusMessage = null) }
            try {
                val session = ApiClient(server).redeemPairing(token, currentDeviceName())
                store.saveSession(session, server, currentDeviceName())
                _uiState.update {
                    it.copy(
                        screen = Screen.Chats,
                        session = session,
                        pendingPairingToken = null,
                        busy = false,
                        statusMessage = null,
                        error = null,
                    )
                }
                if (!session.mustChangePassword) {
                    ServiceController.start(app)
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update { it.copy(busy = false, error = e.toUserMessage()) }
            }
        }
    }

    fun openLogin() {
        _uiState.update { it.copy(screen = Screen.Login, error = null, statusMessage = null) }
    }

    fun backToPairing() {
        _uiState.update { it.copy(screen = Screen.Pairing, error = null, statusMessage = null) }
    }

    fun login(serverInput: String, fingerprint: String, username: String, password: String) {
        if (username.isBlank() || password.isBlank()) {
            showError("Введите логин и пароль")
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            showError("Подключитесь к Wi-Fi или локальной сети. Мобильный интернет для сервера не используется.")
            return
        }

        val server = try {
            ServerConfig.fromUserInput(serverInput, fingerprint)
        } catch (e: IllegalArgumentException) {
            showError(e.toUserMessage())
            return
        }

        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update { it.copy(busy = true, error = null, statusMessage = null) }
            try {
                val session = ApiClient(server).login(
                    username = username.trim(),
                    password = password,
                    deviceName = currentDeviceName(),
                )
                store.saveSession(session, server, currentDeviceName())
                _uiState.update {
                    it.copy(
                        screen = Screen.Chats,
                        server = server,
                        session = session,
                        pendingPairingToken = null,
                        busy = false,
                        statusMessage = null,
                        error = null,
                    )
                }
                if (!session.mustChangePassword) {
                    ServiceController.start(app)
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                val message = if (e is ApiException && e.code == "AUTH_INVALID") {
                    "Неверный логин или пароль"
                } else {
                    e.toUserMessage()
                }
                _uiState.update { it.copy(busy = false, error = message) }
            }
        }
    }

    fun logout() {
        val state = _uiState.value
        val server = state.server
        val session = state.session
        viewModelScope.launch(Dispatchers.IO) {
            ServiceController.stop(app)
            try {
                store.clearSession()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Даже если DataStore не ответил, UI не должен зависнуть.
            }
            _uiState.update {
                it.copy(
                    screen = Screen.Pairing,
                    session = null,
                    pendingPairingToken = null,
                    busy = false,
                    statusMessage = "Вы вышли из аккаунта. Для входа отсканируйте новый QR-код.",
                    error = null,
                )
            }
            // Локальный выход уже выполнен; серверный отзыв — best effort.
            if (server != null && session != null && LanNetwork.isAvailable(app)) {
                try {
                    ApiClient(server, session.accessToken).logout(session.refreshToken)
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    // Сессия всё равно очищена локально; сервер истечёт по TTL.
                }
            }
        }
    }

    fun onCameraDenied() {
        showError(app.getString(R.string.camera_denied))
    }

    fun refreshNotifications() {
        val enabled = NotificationManagerCompat.from(app).areNotificationsEnabled()
        _uiState.update { it.copy(notificationsEnabled = enabled) }
    }

    private fun loadFromStore() {
        viewModelScope.launch(Dispatchers.IO) {
            val snapshot = try {
                store.snapshot()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        screen = Screen.Pairing,
                        error = "Не удалось прочитать сохранённые настройки: ${e.toUserMessage()}",
                    )
                }
                return@launch
            }

            _uiState.update {
                it.copy(
                    screen = if (snapshot.session != null) Screen.Chats else Screen.Pairing,
                    server = snapshot.server,
                    pendingPairingToken = snapshot.pendingPairingToken,
                    session = snapshot.session,
                    deviceName = snapshot.deviceName,
                    busy = false,
                )
            }

            if (snapshot.session != null && !snapshot.session.mustChangePassword) {
                ServiceController.start(app)
            }
        }
    }

    private fun observeNetwork() {
        viewModelScope.launch {
            LanNetwork.observe(app)
                .catch { emit(false) }
                .collect { available ->
                    _uiState.update { it.copy(onLan = available) }
                }
        }
    }

    private fun currentDeviceName(): String {
        val stateName = _uiState.value.deviceName
        return stateName.takeIf { it.isNotBlank() } ?: PairingStore.defaultDeviceName()
    }

    private fun showError(message: String) {
        _uiState.update { it.copy(error = message, statusMessage = null) }
    }
}

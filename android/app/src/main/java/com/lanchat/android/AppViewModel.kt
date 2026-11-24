package com.lanchat.android

import android.app.Application
import androidx.core.app.NotificationManagerCompat
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.lanchat.android.data.ApiClient
import com.lanchat.android.data.ApiException
import com.lanchat.android.data.AuthSession
import com.lanchat.android.data.ChatRepository
import com.lanchat.android.data.PairingPayload
import com.lanchat.android.data.PairingStore
import com.lanchat.android.data.ServerConfig
import com.lanchat.android.data.UserDto
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.ChatListRow
import com.lanchat.android.data.db.MessageEntity
import com.lanchat.android.data.toUserMessage
import com.lanchat.android.net.LanNetwork
import com.lanchat.android.service.ServiceController
import com.lanchat.android.sync.SyncEngine
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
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
    // Кэш чатов/сообщений.
    val chats: List<ChatListRow> = emptyList(),
    val selectedChat: ChatEntity? = null,
    val messages: List<MessageEntity> = emptyList(),
    val syncing: Boolean = false,
    val syncError: String? = null,
    val sendError: String? = null,
    val newChatVisible: Boolean = false,
    val newChatUsers: List<UserDto> = emptyList(),
    val newChatBusy: Boolean = false,
    val newChatError: String? = null,
)

class AppViewModel(application: Application) : AndroidViewModel(application) {

    private val app = application
    private val store = PairingStore(application)
    private val repository = ChatRepository(application)
    private val syncEngine = SyncEngine(application, repository, store)

    private val _uiState = MutableStateFlow(AppUiState())
    val uiState: StateFlow<AppUiState> = _uiState.asStateFlow()

    private var chatsJob: Job? = null
    private var messagesJob: Job? = null
    private var readPushJob: Job? = null
    private var observedUserId: String? = null
    private var networkAvailable = false
    private var appForeground = false

    init {
        loadFromStore()
        observeNetwork()
        refreshNotifications()
    }

    // ---------------------------------------------------------------------
    // Пейринг / вход
    // ---------------------------------------------------------------------

    fun onQrScanned(rawPayload: String) {
        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update { it.copy(busy = true, error = null, statusMessage = null) }
            try {
                val pairing = PairingPayload.parse(rawPayload)
                val deviceName = currentDeviceName()
                store.savePairing(pairing, deviceName)
                ServiceController.stop(app)
                stopChatObservers()
                // Новый сервер/аккаунт не должен показывать чужой кэш.
                repository.clearAll()
                _uiState.update {
                    it.copy(
                        screen = Screen.Pairing,
                        server = pairing.server,
                        pendingPairingToken = pairing.pairingToken,
                        session = null,
                        chats = emptyList(),
                        selectedChat = null,
                        messages = emptyList(),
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
                onAuthenticated(session, server)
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
                onAuthenticated(session, server)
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

    private fun onAuthenticated(session: AuthSession, server: ServerConfig) {
        _uiState.update {
            it.copy(
                screen = Screen.Chats,
                server = server,
                session = session,
                pendingPairingToken = null,
                busy = false,
                statusMessage = null,
                error = null,
                selectedChat = null,
                messages = emptyList(),
            )
        }
        if (session.mustChangePassword) return
        startChatObservers(session)
        ServiceController.start(app)
    }

    fun logout() {
        val state = _uiState.value
        val server = state.server
        val session = state.session
        viewModelScope.launch(Dispatchers.IO) {
            ServiceController.stop(app)
            stopChatObservers()
            try {
                store.clearSession()
                repository.clearAll()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Даже если DataStore/Room не ответили, UI не должен зависнуть.
            }
            _uiState.update {
                it.copy(
                    screen = Screen.Pairing,
                    session = null,
                    pendingPairingToken = null,
                    chats = emptyList(),
                    selectedChat = null,
                    messages = emptyList(),
                    busy = false,
                    statusMessage = "Вы вышли из аккаунта. Для входа отсканируйте новый QR-код.",
                    error = null,
                    syncError = null,
                    sendError = null,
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

    // ---------------------------------------------------------------------
    // Чаты
    // ---------------------------------------------------------------------

    fun refreshChats() {
        val session = _uiState.value.session ?: return
        if (session.mustChangePassword) return
        if (_uiState.value.syncing) return
        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update { it.copy(syncing = true, syncError = null) }
            try {
                syncEngine.syncNow()
                _uiState.update { it.copy(syncing = false) }
            } catch (e: CancellationException) {
                _uiState.update { it.copy(syncing = false) }
                throw e
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        syncing = false,
                        syncError = if (LanNetwork.isAvailable(app)) e.toUserMessage() else null,
                    )
                }
            }
        }
    }

    fun openChat(chatId: String) {
        val state = _uiState.value
        val userId = state.session?.userId ?: return
        val fromList = state.chats.firstOrNull { it.chat.id == chatId }?.chat
        messagesJob?.cancel()
        _uiState.update {
            it.copy(
                selectedChat = fromList ?: it.selectedChat?.takeIf { chat ->
                    chat.id == chatId
                },
                messages = emptyList(),
                sendError = null,
            )
        }

        messagesJob = viewModelScope.launch(Dispatchers.IO) {
            if (fromList == null) {
                repository.chat(chatId)?.let { chat ->
                    _uiState.update { current ->
                        if (current.selectedChat?.id == chatId || current.selectedChat == null) {
                            current.copy(selectedChat = chat)
                        } else {
                            current
                        }
                    }
                }
            }
            repository.observeMessages(chatId)
                .catch { }
                .collect { messages ->
                    val chatNow = repository.chat(chatId)
                    _uiState.update { current ->
                        if (current.selectedChat?.id != chatId) {
                            current
                        } else {
                            current.copy(
                                messages = messages,
                                selectedChat = chatNow ?: current.selectedChat,
                            )
                        }
                    }
                    val maxSeq = messages.maxOfOrNull { if (it.seq > 0) it.seq else 0 } ?: 0
                    if (appForeground && chatNow != null && maxSeq > chatNow.lastReadSeq) {
                        repository.markReadLocal(chatId, maxSeq, userId)
                        scheduleReadPush()
                    }
                }
        }

        if (state.onLan) refreshChats()
    }

    fun closeChat() {
        messagesJob?.cancel()
        messagesJob = null
        _uiState.update {
            it.copy(selectedChat = null, messages = emptyList(), sendError = null)
        }
    }

    /** Activity сообщает о видимости: в фоне не отмечаем сообщения прочитанными. */
    fun setAppForeground(foreground: Boolean) {
        appForeground = foreground
        if (foreground) markSelectedChatRead()
    }

    private fun markSelectedChatRead() {
        val state = _uiState.value
        val chat = state.selectedChat ?: return
        val userId = state.session?.userId ?: return
        if (!appForeground) return
        viewModelScope.launch(Dispatchers.IO) {
            val latest = repository.latestMessage(chat.id) ?: return@launch
            if (latest.seq > 0 && latest.seq > chat.lastReadSeq) {
                repository.markReadLocal(chat.id, latest.seq, userId)
                scheduleReadPush()
            }
        }
    }

    fun sendMessage(text: String) {
        val state = _uiState.value
        val chat = state.selectedChat ?: return
        val userId = state.session?.userId ?: return
        val trimmed = text.trim()
        if (trimmed.isEmpty()) return

        viewModelScope.launch(Dispatchers.IO) {
            try {
                repository.enqueueOutgoing(chat.id, trimmed, userId)
                _uiState.update { it.copy(sendError = null) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update { it.copy(sendError = e.toUserMessage()) }
                return@launch
            }

            try {
                syncEngine.sendPendingNow()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Сообщение осталось в outbox; отправится при следующем подключении.
                _uiState.update { it.copy(sendError = null) }
            }
        }
    }

    fun retryOutbox() {
        viewModelScope.launch(Dispatchers.IO) {
            try {
                syncEngine.sendPendingNow()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update { it.copy(sendError = e.toUserMessage()) }
            }
        }
    }

    fun togglePin(chatId: String) {
        val row = _uiState.value.chats.firstOrNull { it.chat.id == chatId } ?: return
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update { it.copy(syncError = "Нет Wi-Fi/LAN: закрепление изменится после подключения") }
            return
        }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                syncEngine.setPinned(chatId, !row.isPinned)
                _uiState.update { it.copy(syncError = null) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update { it.copy(syncError = e.toUserMessage()) }
            }
        }
    }

    // ---------------------------------------------------------------------
    // Новый direct-чат
    // ---------------------------------------------------------------------

    fun showNewChat() {
        val userId = _uiState.value.session?.userId ?: return
        _uiState.update {
            it.copy(
                newChatVisible = true,
                newChatBusy = true,
                newChatError = null,
                newChatUsers = emptyList(),
            )
        }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val users = syncEngine.loadUsers()
                    .filter { it.id != userId && it.status != "disabled" }
                    .distinctBy { it.id }
                _uiState.update { it.copy(newChatBusy = false, newChatUsers = users) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        newChatBusy = false,
                        newChatError = e.toUserMessage(),
                    )
                }
            }
        }
    }

    fun hideNewChat() {
        _uiState.update { it.copy(newChatVisible = false, newChatError = null) }
    }

    fun startDirectChat(userId: String) {
        _uiState.update { it.copy(newChatBusy = true, newChatError = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val chat = syncEngine.startDirectChat(userId)
                val local = repository.chat(chat.id)
                _uiState.update {
                    it.copy(
                        newChatVisible = false,
                        newChatBusy = false,
                        selectedChat = local,
                    )
                }
                openChat(chat.id)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(newChatBusy = false, newChatError = e.toUserMessage())
                }
            }
        }
    }

    // ---------------------------------------------------------------------
    // Наблюдатели
    // ---------------------------------------------------------------------

    private fun startChatObservers(session: AuthSession) {
        val userId = session.userId
        if (observedUserId == userId && chatsJob?.isActive == true) {
            refreshChats()
            return
        }
        stopChatObservers()
        observedUserId = userId
        chatsJob = viewModelScope.launch(Dispatchers.IO) {
            try {
                repository.ensureAccount(userId)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update { it.copy(syncError = e.toUserMessage()) }
            }
            repository.observeChatList()
                .catch { }
                .collect { rows ->
                    val current = _uiState.value
                    val selected = current.selectedChat
                    if (selected != null && rows.none { it.chat.id == selected.id }) {
                        messagesJob?.cancel()
                        messagesJob = null
                        _uiState.update {
                            it.copy(
                                chats = rows,
                                selectedChat = null,
                                messages = emptyList(),
                            )
                        }
                    } else {
                        _uiState.update {
                            it.copy(
                                chats = rows,
                                selectedChat = rows.firstOrNull {
                                    row -> row.chat.id == selected?.id
                                }?.chat ?: selected,
                            )
                        }
                    }
                }
        }
        refreshChats()
    }

    private fun stopChatObservers() {
        chatsJob?.cancel()
        chatsJob = null
        messagesJob?.cancel()
        messagesJob = null
        readPushJob?.cancel()
        readPushJob = null
        observedUserId = null
    }

    private fun scheduleReadPush() {
        readPushJob?.cancel()
        readPushJob = viewModelScope.launch(Dispatchers.IO) {
            delay(600)
            try {
                syncEngine.pushReadsNow()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Прочтение останется локальным и отправится при следующем sync.
            }
        }
    }

    private fun observeNetwork() {
        viewModelScope.launch {
            LanNetwork.observe(app)
                .catch { emit(false) }
                .collect { available ->
                    val cameOnline = available && !networkAvailable
                    networkAvailable = available
                    _uiState.update { it.copy(onLan = available) }
                    if (cameOnline &&
                        _uiState.value.screen == Screen.Chats &&
                        _uiState.value.session != null
                    ) {
                        refreshChats()
                    }
                }
        }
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

            val session = snapshot.session
            if (session != null && !session.mustChangePassword) {
                startChatObservers(session)
                ServiceController.start(app)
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

    private fun currentDeviceName(): String {
        val stateName = _uiState.value.deviceName
        return stateName.takeIf { it.isNotBlank() } ?: PairingStore.defaultDeviceName()
    }

    private fun showError(message: String) {
        _uiState.update { it.copy(error = message, statusMessage = null) }
    }
}

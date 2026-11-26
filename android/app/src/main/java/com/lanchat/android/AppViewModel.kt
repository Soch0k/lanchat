package com.lanchat.android

import android.app.Application
import android.content.ClipData
import android.content.Intent
import android.net.Uri
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.FileProvider
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.lanchat.android.data.ApiClient
import com.lanchat.android.data.ApiException
import com.lanchat.android.data.AttachmentDto
import com.lanchat.android.data.AuthSession
import com.lanchat.android.data.ChatRepository
import com.lanchat.android.data.ClientUpdateDto
import com.lanchat.android.data.FileRepository
import com.lanchat.android.data.PairingPayload
import com.lanchat.android.data.PairingStore
import com.lanchat.android.data.PasswordChangeError
import com.lanchat.android.data.PasswordChangeRules
import com.lanchat.android.data.SavedRetention
import com.lanchat.android.data.ServerConfig
import com.lanchat.android.data.ServerDiscovery
import com.lanchat.android.data.SessionManager
import com.lanchat.android.data.SessionRejectedException
import com.lanchat.android.data.TaskCreateRequest
import com.lanchat.android.data.TaskDates
import com.lanchat.android.data.TaskDraftError
import com.lanchat.android.data.TaskDraftRules
import com.lanchat.android.data.TaskDto
import com.lanchat.android.data.TaskListFilters
import com.lanchat.android.data.TaskPermissions
import com.lanchat.android.data.TaskPriority
import com.lanchat.android.data.TaskRoleFilter
import com.lanchat.android.data.TaskStatus
import com.lanchat.android.data.TaskUpdateRequest
import com.lanchat.android.data.UpdateProtocol
import com.lanchat.android.data.UploadProtocol
import com.lanchat.android.data.UserDto
import com.lanchat.android.data.attachmentsFromJson
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.ChatListRow
import com.lanchat.android.data.db.MessageEntity
import com.lanchat.android.data.db.SavedItemEntity
import com.lanchat.android.data.db.TaskEntity
import com.lanchat.android.data.db.TaskEventEntity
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
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import java.io.File
import java.util.UUID

enum class Screen {
    Loading,
    Pairing,
    Login,
    ChangePassword,
    Chats,
}

/** Нижняя навигация: чаты и задания. */
enum class MainTab {
    Chats,
    Tasks,
}

enum class TaskDialogMode {
    Create,
    Edit,
}

/** Состояние формы задания. Исполнитель read-only, idempotencyKey — на всю попытку. */
data class TaskDialogUi(
    val mode: TaskDialogMode,
    val chatId: String,
    val assigneeId: String,
    val assigneeName: String,
    val taskId: String? = null,
    val chatTitle: String? = null,
    val sourceMessageId: String? = null,
    val sourceText: String? = null,
    val title: String = "",
    val description: String = "",
    val priority: String = TaskPriority.NORMAL,
    val dueDate: String? = null,
    val idempotencyKey: String = UUID.randomUUID().toString(),
    val error: String? = null,
    val saving: Boolean = false,
)

object AttachmentUploadStatus {
    const val PREPARING = "PREPARING"
    const val UPLOADING = "UPLOADING"
    const val UPLOADED = "UPLOADED"
    const val FAILED = "FAILED"
    const val CANCELLED = "CANCELLED"
    const val REMOVED = "REMOVED"
}

/** Вложение, выбранное через SAF и ещё не отправленное. Байты не хранятся. */
data class PendingAttachmentUi(
    val localId: String,
    val uri: Uri,
    val filename: String,
    val mime: String,
    val size: Long,
    val sha256: String,
    val uploadedBytes: Long = 0,
    val status: String = AttachmentUploadStatus.PREPARING,
    val error: String? = null,
    val attachmentId: String? = null,
    val uploadId: String? = null,
    val retryCount: Int = 0,
    val attachment: AttachmentDto? = null,
) {
    val isUploading: Boolean
        get() = status == AttachmentUploadStatus.PREPARING ||
            status == AttachmentUploadStatus.UPLOADING
    val isUploaded: Boolean get() = status == AttachmentUploadStatus.UPLOADED
    val canRetry: Boolean
        get() = (status == AttachmentUploadStatus.FAILED ||
            status == AttachmentUploadStatus.CANCELLED) &&
            retryCount < UploadProtocol.MAX_UPLOAD_RETRIES

    val progress: Float
        get() = if (size <= 0) 0f else (uploadedBytes.toDouble() / size).toFloat()
}

data class ShareRequestUi(
    val uri: Uri,
    val mime: String,
    val filename: String,
)

data class AppUiState(
    val screen: Screen = Screen.Loading,
    val server: ServerConfig? = null,
    val pendingPairingToken: String? = null,
    // Первичное получение CA-отпечатка без QR/desktop.
    val discoveringFingerprint: Boolean = false,
    val discoveredFingerprint: String? = null,
    val session: AuthSession? = null,
    val deviceName: String = "Android",
    val onLan: Boolean = false,
    val busy: Boolean = false,
    val statusMessage: String? = null,
    val error: String? = null,
    val notificationsEnabled: Boolean = true,
    // Обязательная смена временного пароля.
    val passwordChanging: Boolean = false,
    val passwordError: String? = null,
    // Проверка обновлений после входа: диалог, скачивание, установка.
    val updateInfo: ClientUpdateDto? = null,
    val updateDialogVisible: Boolean = false,
    val updateDownloading: Boolean = false,
    val updateProgress: Int = 0,
    val updateFilePath: String? = null,
    val updateReady: Boolean = false,
    val updateError: String? = null,
    val updateInstallPermissionRequired: Boolean = false,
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
    // Файлы.
    val pendingAttachments: List<PendingAttachmentUi> = emptyList(),
    val attachmentError: String? = null,
    val savedItems: List<SavedItemEntity> = emptyList(),
    val savedVisible: Boolean = false,
    val savedBusy: Boolean = false,
    val savedError: String? = null,
    val savedNotice: String = SavedRetention.NOTICE,
    val savedHasMore: Boolean = false,
    val shareRequest: ShareRequestUi? = null,
    // Задания.
    val mainTab: MainTab = MainTab.Chats,
    val tasks: List<TaskEntity> = emptyList(),
    val taskFilters: TaskListFilters = TaskListFilters(),
    val tasksLoading: Boolean = false,
    val tasksError: String? = null,
    val taskDialog: TaskDialogUi? = null,
    val taskDialogOpening: Boolean = false,
    val selectedTaskId: String? = null,
    val taskEvents: List<TaskEventEntity> = emptyList(),
    val taskActionBusy: Boolean = false,
    val taskActionError: String? = null,
)

class AppViewModel(application: Application) : AndroidViewModel(application) {

    private val app = application
    private val store = PairingStore(application)
    private val repository = ChatRepository(application)
    private val sessions = SessionManager.get(application)
    private val files = FileRepository(application, sessions)
    private val syncEngine = SyncEngine(application, repository)

    private val _uiState = MutableStateFlow(AppUiState())
    val uiState: StateFlow<AppUiState> = _uiState.asStateFlow()

    private var chatsJob: Job? = null
    private var messagesJob: Job? = null
    private var readPushJob: Job? = null
    private var savedJob: Job? = null
    private var tasksJob: Job? = null
    private var taskEventsJob: Job? = null
    private var tasksRefreshGeneration = 0
    private var observedUserId: String? = null
    private var networkAvailable = false
    private var appForeground = false

    @Volatile
    private var updateCheckAttempted = false
    private var updateCheckJob: Job? = null
    private var updateDownloadJob: Job? = null
    @Volatile
    private var sessionExpiryHandled = false
    private val uploadSemaphore = Semaphore(3)
    private val prepareSemaphore = Semaphore(3)
    private val uploadJobs = java.util.concurrent.ConcurrentHashMap<String, Job>()

    init {
        loadFromStore()
        observeNetwork()
        refreshNotifications()
        observeSessionExpiry()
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
                sessions.logoutLocal()
                store.savePairing(pairing, deviceName)
                ServiceController.stop(app)
                stopChatObservers()
                tasksRefreshGeneration += 1
                cancelAllUploads()
                updateCheckAttempted = false
                updateCheckJob?.cancel()
                updateCheckJob = null
                updateDownloadJob?.cancel()
                updateDownloadJob = null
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
                        pendingAttachments = emptyList(),
                        savedItems = emptyList(),
                        savedVisible = false,
                        tasks = emptyList(),
                        taskDialog = null,
                        selectedTaskId = null,
                        taskEvents = emptyList(),
                        tasksError = null,
                        tasksLoading = false,
                        taskDialogOpening = false,
                        taskActionError = null,
                        mainTab = MainTab.Chats,
                        taskFilters = TaskListFilters(),
                        busy = false,
                        statusMessage = null,
                        error = null,
                        passwordChanging = false,
                        passwordError = null,
                        updateInfo = null,
                        updateDialogVisible = false,
                        updateDownloading = false,
                        updateProgress = 0,
                        updateFilePath = null,
                        updateReady = false,
                        updateError = null,
                        updateInstallPermissionRequired = false,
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

    fun discoverCaFingerprint(serverInput: String) {
        if (serverInput.isBlank()) {
            showError("Введите адрес сервера")
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            showError("Подключитесь к Wi-Fi или локальной сети, чтобы получить CA")
            return
        }
        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update {
                it.copy(
                    discoveringFingerprint = true,
                    error = null,
                    statusMessage = "Получаю CA-сертификат с сервера…",
                )
            }
            try {
                val fingerprint = ServerDiscovery.caFingerprint(serverInput)
                _uiState.update {
                    it.copy(
                        discoveringFingerprint = false,
                        discoveredFingerprint = fingerprint,
                        statusMessage = "Отпечаток CA: $fingerprint. Сверьте его с сервером.",
                    )
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        discoveringFingerprint = false,
                        error = e.toUserMessage(),
                        statusMessage = null,
                    )
                }
            }
        }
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
        sessionExpiryHandled = false
        sessions.activate(session, server, currentDeviceName())
        updateCheckAttempted = false
        updateCheckJob?.cancel()
        updateCheckJob = null
        updateDownloadJob?.cancel()
        updateDownloadJob = null
        _uiState.update {
            it.copy(
                screen = if (session.mustChangePassword) {
                    Screen.ChangePassword
                } else {
                    Screen.Chats
                },
                server = server,
                session = session,
                pendingPairingToken = null,
                busy = false,
                statusMessage = null,
                error = null,
                passwordChanging = false,
                passwordError = null,
                updateInfo = null,
                updateDialogVisible = false,
                updateDownloading = false,
                updateProgress = 0,
                updateFilePath = null,
                updateReady = false,
                updateError = null,
                updateInstallPermissionRequired = false,
                selectedChat = null,
                messages = emptyList(),
                tasks = emptyList(),
                taskDialog = null,
                selectedTaskId = null,
                taskEvents = emptyList(),
                tasksError = null,
                tasksLoading = false,
                taskDialogOpening = false,
                taskActionError = null,
                mainTab = MainTab.Chats,
                taskFilters = TaskListFilters(),
            )
        }
        if (session.mustChangePassword) return
        startChatObservers(session)
        ServiceController.start(app)
        maybeCheckForUpdate(server)
    }

    /**
     * Обязательная смена временного пароля. Пароль нигде не сохраняется:
     * после успеха профиль перечитывается через `GET /me`, токены ротируются.
     */
    fun changeTemporaryPassword(
        currentPassword: String,
        newPassword: String,
        confirmation: String,
    ) {
        val state = _uiState.value
        val session = state.session ?: return
        val server = state.server ?: return
        val validation = PasswordChangeRules.validate(
            currentPassword = currentPassword,
            newPassword = newPassword,
            confirmation = confirmation,
        )
        if (validation != null) {
            _uiState.update { it.copy(passwordError = validation.toUserMessage()) }
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update {
                it.copy(
                    passwordError = "Подключитесь к Wi-Fi или локальной сети. " +
                        "Мобильный интернет для сервера не используется.",
                )
            }
            return
        }
        if (state.passwordChanging) return

        viewModelScope.launch(Dispatchers.IO) {
            _uiState.update { it.copy(passwordChanging = true, passwordError = null) }
            try {
                val api = ApiClient(server, sessions = sessions)
                api.changePassword(currentPassword, newPassword)
                val profile = api.getMe()
                if (profile.mustChangePassword) {
                    _uiState.update {
                        it.copy(
                            passwordChanging = false,
                            passwordError = "Сервер всё ещё требует сменить пароль. " +
                                "Проверьте требования к новому паролю и повторите.",
                        )
                    }
                    return@launch
                }
                var updated = session.copy(
                    userId = profile.userId.ifBlank { session.userId },
                    username = profile.username.ifBlank { session.username },
                    fullName = profile.fullName.ifBlank { session.fullName },
                    role = profile.role.ifBlank { session.role },
                    mustChangePassword = false,
                )
                // Сначала сохраняем профиль и снимаем флаг, затем (best effort)
                // ротируем токены. Даже если refresh недоступен по сети, вход
                // с текущим access-токеном уже разрешён сервером.
                runCatching {
                    store.saveSession(updated, server, currentDeviceName())
                }
                sessions.activate(updated, server, currentDeviceName())

                val rotated = try {
                    sessions.refreshNow()
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    null
                }
                if (rotated != null) {
                    updated = rotated.copy(
                        userId = profile.userId.ifBlank { rotated.userId },
                        username = profile.username.ifBlank { rotated.username },
                        fullName = profile.fullName.ifBlank { rotated.fullName },
                        role = profile.role.ifBlank { rotated.role },
                        mustChangePassword = false,
                    )
                } else if (sessions.currentSession() == null) {
                    // Refresh отклонён (сессия отозвана). Не воскрешаем токены.
                    _uiState.update {
                        it.copy(
                            passwordChanging = false,
                            passwordError = "Пароль изменён, но сессия была отозвана. " +
                                "Войдите заново с новым паролем.",
                        )
                    }
                    handleSessionRejected()
                    return@launch
                }
                onAuthenticated(updated, server)
                _uiState.update {
                    it.copy(statusMessage = "Пароль изменён. Доступ к чатам открыт.")
                }
            } catch (e: CancellationException) {
                _uiState.update { it.copy(passwordChanging = false) }
                throw e
            } catch (e: SessionRejectedException) {
                _uiState.update { it.copy(passwordChanging = false) }
                handleSessionRejected()
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        passwordChanging = false,
                        passwordError = e.toPasswordChangeMessage(),
                    )
                }
            }
        }
    }

    private fun PasswordChangeError.toUserMessage(): String = when (this) {
        PasswordChangeError.CURRENT_REQUIRED -> "Введите текущий временный пароль"
        PasswordChangeError.NEW_REQUIRED -> "Введите новый пароль"
        PasswordChangeError.NEW_TOO_SHORT ->
            "Новый пароль должен содержать не менее ${PasswordChangeRules.MIN_LENGTH} символов"
        PasswordChangeError.NEW_TOO_LONG ->
            "Новый пароль слишком длинный (не более ${PasswordChangeRules.MAX_LENGTH} символов)"
        PasswordChangeError.SAME_AS_CURRENT ->
            "Новый пароль должен отличаться от временного"
        PasswordChangeError.CONFIRM_MISMATCH -> "Пароли не совпадают"
    }

    /**
     * Сервер мог выставить `must_change_password` уже после входа (например,
     * администратор сбросил пароль). В этом случае не показываем одинаковую
     * ошибку на каждое действие, а один раз переводим в обязательную смену.
     */
    private suspend fun handlePasswordChangeRequired(error: Throwable): Boolean {
        val api = error as? ApiException ?: return false
        if (api.code != "PASSWORD_CHANGE_REQUIRED") return false
        val state = _uiState.value
        val server = state.server ?: return true
        val session = state.session ?: return true
        if (state.screen == Screen.ChangePassword) return true
        val updated = session.copy(mustChangePassword = true)
        cancelAllUploads()
        ServiceController.stop(app)
        stopChatObservers()
        tasksRefreshGeneration += 1
        runCatching { store.saveSession(updated, server, currentDeviceName()) }
        sessions.activate(updated, server, currentDeviceName())
        _uiState.update {
            it.copy(
                screen = Screen.ChangePassword,
                session = updated,
                busy = false,
                syncing = false,
                tasksLoading = false,
                passwordChanging = false,
                passwordError = "Сервер требует сменить временный пароль. " +
                    "После смены доступ к чатам откроется автоматически.",
                error = null,
                syncError = null,
                sendError = null,
                attachmentError = null,
                tasksError = null,
                savedError = null,
                taskActionError = null,
                taskDialog = null,
                taskDialogOpening = false,
                newChatVisible = false,
                newChatBusy = false,
                newChatError = null,
                selectedTaskId = null,
                taskEvents = emptyList(),
            )
        }
        return true
    }

    private fun Throwable.toPasswordChangeMessage(): String {
        val api = this as? ApiException
        return when {
            api?.httpCode == 401 || api?.code == "AUTH_INVALID" ->
                "Неверный текущий пароль"
            api?.code == "VALIDATION" ->
                api.message.ifBlank { "Сервер отклонил новый пароль" }
            else -> toUserMessage()
        }
    }

    // ---------------------------------------------------------------------
    // Обновления APK
    // ---------------------------------------------------------------------

    /**
     * Проверка не блокирует вход: запускается после перехода в чаты и молча
     * игнорирует сетевые ошибки. Диалог показывается только при update_available.
     */
    private fun maybeCheckForUpdate(server: ServerConfig) {
        if (updateCheckAttempted || updateCheckJob?.isActive == true) return
        if (!LanNetwork.isAvailable(app)) return
        updateCheckAttempted = true
        updateCheckJob = viewModelScope.launch(Dispatchers.IO) {
            try {
                val update = ApiClient(server).checkForUpdate()
                if (update.updateAvailable && update.latestVersion.isNotBlank()) {
                    _uiState.update {
                        it.copy(
                            updateInfo = update,
                            updateDialogVisible = true,
                            updateError = null,
                            updateInstallPermissionRequired = false,
                        )
                    }
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Проверка обновлений — необязательная функция; чат не ломаем.
                updateCheckAttempted = false
            }
        }
    }

    fun dismissUpdateDialog() {
        _uiState.update { it.copy(updateDialogVisible = false) }
    }

    fun downloadUpdate() {
        val state = _uiState.value
        val server = state.server ?: return
        val update = state.updateInfo ?: return
        if (state.updateDownloading || state.updateReady) return
        if (update.downloadUrl.isBlank()) {
            _uiState.update {
                it.copy(
                    updateDialogVisible = true,
                    updateError = "Сервер не вернул ссылку на APK обновления",
                )
            }
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update {
                it.copy(
                    updateDialogVisible = true,
                    updateError = "Подключитесь к Wi-Fi или локальной сети, чтобы скачать обновление",
                )
            }
            return
        }
        val directory = File(app.filesDir, "updates")
        val target = File(directory, UpdateProtocol.safeApkFileName(update.latestVersion))
        updateDownloadJob?.cancel()
        updateDownloadJob = viewModelScope.launch(Dispatchers.IO) {
            _uiState.update {
                it.copy(
                    updateDownloading = true,
                    updateProgress = 0,
                    updateError = null,
                    updateInstallPermissionRequired = false,
                )
            }
            try {
                val file = ApiClient(server).downloadUpdate(
                    downloadUrl = update.downloadUrl,
                    target = target,
                    expectedSha256 = update.sha256,
                ) { received, total ->
                    val percent = if (total > 0) {
                        ((received * 100) / total).toInt().coerceIn(0, 100)
                    } else {
                        -1
                    }
                    _uiState.update { current ->
                        if (current.updateProgress == percent) {
                            current
                        } else {
                            current.copy(updateProgress = percent)
                        }
                    }
                }
                _uiState.update {
                    it.copy(
                        updateDownloading = false,
                        updateProgress = 100,
                        updateFilePath = file.absolutePath,
                        updateReady = true,
                        updateDialogVisible = true,
                        updateError = null,
                        statusMessage = "Обновление скачано: ${update.latestVersion}",
                    )
                }
            } catch (e: CancellationException) {
                _uiState.update { it.copy(updateDownloading = false) }
                throw e
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        updateDownloading = false,
                        updateDialogVisible = true,
                        updateError = e.toUserMessage(),
                    )
                }
            }
        }
    }

    /**
     * content:// на скачанный APK через FileProvider. Вызывающая Activity
     * проверяет разрешение «неизвестные источники» и запускает установщик.
     */
    fun updateInstallIntent(): Intent? {
        val path = _uiState.value.updateFilePath ?: return null
        val file = File(path)
        if (!file.exists() || file.length() <= 0) {
            _uiState.update {
                it.copy(
                    updateDialogVisible = true,
                    updateError = "Скачанный APK не найден. Скачайте обновление заново.",
                    updateReady = false,
                    updateFilePath = null,
                )
            }
            return null
        }
        val uri = try {
            FileProvider.getUriForFile(app, "${app.packageName}.files", file)
        } catch (e: IllegalArgumentException) {
            _uiState.update {
                it.copy(
                    updateDialogVisible = true,
                    updateError = "Не удалось открыть APK для установки",
                )
            }
            return null
        }
        return Intent(Intent.ACTION_VIEW)
            .setDataAndType(uri, APK_MIME_TYPE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            .also { intent ->
                // Некоторые системные установщики читают URI только из ClipData.
                intent.clipData = ClipData.newRawUri("apk", uri)
            }
    }

    fun onUpdateInstallPermissionMissing() {
        _uiState.update {
            it.copy(
                updateDialogVisible = true,
                updateInstallPermissionRequired = true,
                updateError = "Разрешите установку из этого источника в настройках Android",
            )
        }
    }

    fun refreshUpdateInstallPermission(granted: Boolean) {
        if (granted && _uiState.value.updateInstallPermissionRequired) {
            _uiState.update {
                it.copy(
                    updateInstallPermissionRequired = false,
                    updateError = null,
                )
            }
        }
    }

    fun onUpdateInstallLaunched() {
        _uiState.update { it.copy(updateDialogVisible = false) }
    }

    fun logout() {
        val state = _uiState.value
        val server = state.server
        val session = state.session ?: sessions.currentSession()
        viewModelScope.launch(Dispatchers.IO) {
            ServiceController.stop(app)
            stopChatObservers()
            tasksRefreshGeneration += 1
            cancelAllUploads()
            updateCheckAttempted = false
            updateCheckJob?.cancel()
            updateCheckJob = null
            updateDownloadJob?.cancel()
            updateDownloadJob = null
            try {
                sessions.logoutLocal()
                repository.clearAll()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Даже если DataStore/Room не ответили, UI не должен зависнуть.
            }
            sessionExpiryHandled = true
            _uiState.update {
                it.copy(
                    screen = Screen.Pairing,
                    session = null,
                    pendingPairingToken = null,
                    chats = emptyList(),
                    selectedChat = null,
                    messages = emptyList(),
                    pendingAttachments = emptyList(),
                    savedItems = emptyList(),
                    savedVisible = false,
                    tasks = emptyList(),
                    taskDialog = null,
                    selectedTaskId = null,
                    taskEvents = emptyList(),
                    tasksError = null,
                    tasksLoading = false,
                    taskDialogOpening = false,
                    taskActionError = null,
                    mainTab = MainTab.Chats,
                    taskFilters = TaskListFilters(),
                    busy = false,
                    statusMessage = "Вы вышли из аккаунта. Для входа отсканируйте новый QR-код.",
                    error = null,
                    syncError = null,
                    sendError = null,
                    attachmentError = null,
                    passwordChanging = false,
                    passwordError = null,
                    updateInfo = null,
                    updateDialogVisible = false,
                    updateDownloading = false,
                    updateProgress = 0,
                    updateFilePath = null,
                    updateReady = false,
                    updateError = null,
                    updateInstallPermissionRequired = false,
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
                if (e is SessionRejectedException) {
                    handleSessionRejected()
                } else if (handlePasswordChangeRequired(e)) {
                    // Переключились на обязательную смену пароля без повторной ошибки.
                } else {
                    _uiState.update {
                        it.copy(
                            syncing = false,
                            syncError = if (LanNetwork.isAvailable(app)) e.toUserMessage() else null,
                        )
                    }
                }
            }
        }
    }

    fun openChat(chatId: String) {
        val state = _uiState.value
        val userId = state.session?.userId ?: return
        val fromList = state.chats.firstOrNull { it.chat.id == chatId }?.chat
        if (state.selectedChat?.id != null && state.selectedChat.id != chatId) {
            cancelAllUploads()
            _uiState.update {
                it.copy(
                    pendingAttachments = emptyList(),
                    attachmentError = null,
                )
            }
        }
        messagesJob?.cancel()
        _uiState.update {
            it.copy(
                selectedChat = fromList ?: it.selectedChat?.takeIf { chat ->
                    chat.id == chatId
                },
                messages = emptyList(),
                sendError = null,
                attachmentError = null,
                statusMessage = null,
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
        cancelAllUploads()
        _uiState.update {
            it.copy(
                selectedChat = null,
                messages = emptyList(),
                sendError = null,
                pendingAttachments = emptyList(),
                attachmentError = null,
            )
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
        val pending = state.pendingAttachments
        val active = pending.filter { it.status != AttachmentUploadStatus.REMOVED }
        if (active.any { it.isUploading }) {
            _uiState.update {
                it.copy(
                    sendError = "Дождитесь окончания загрузки файлов. " +
                        "Сообщение не отправлено.",
                )
            }
            return
        }
        if (active.any { it.status == AttachmentUploadStatus.FAILED }) {
            _uiState.update {
                it.copy(
                    sendError = "Не удалось загрузить файл. Удалите его или повторите " +
                        "загрузку — сообщение не отправлено.",
                )
            }
            return
        }
        if (active.any { it.status != AttachmentUploadStatus.UPLOADED }) {
            _uiState.update {
                it.copy(
                    sendError = "Удалите отменённые вложения или загрузите их заново. " +
                        "Сообщение не отправлено.",
                )
            }
            return
        }
        val attachments = active.mapNotNull { it.attachment }
        if (attachments.size != active.size) {
            _uiState.update {
                it.copy(sendError = "Вложение ещё не готово к отправке.")
            }
            return
        }
        if (trimmed.isEmpty() && attachments.isEmpty()) return
        if (attachments.size > UploadProtocol.MAX_ATTACHMENTS) {
            _uiState.update {
                it.copy(sendError = "К сообщению можно прикрепить не более 10 файлов")
            }
            return
        }

        viewModelScope.launch(Dispatchers.IO) {
            try {
                repository.enqueueOutgoing(chat.id, trimmed, userId, attachments)
                _uiState.update {
                    it.copy(
                        sendError = null,
                        pendingAttachments = emptyList(),
                        attachmentError = null,
                    )
                }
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
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                // Сообщение осталось в outbox; если нужна смена пароля —
                // переключимся на неё, иначе отправим при следующем подключении.
                handlePasswordChangeRequired(e)
            }
        }
    }

    fun retryOutbox() {
        viewModelScope.launch(Dispatchers.IO) {
            try {
                syncEngine.sendPendingNow()
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update { it.copy(sendError = e.toUserMessage()) }
                }
            }
        }
    }

    // ---------------------------------------------------------------------
    // Файлы: выбор через SAF, загрузка, прогресс, отмена/повтор
    // ---------------------------------------------------------------------

    fun onFilesPicked(uris: List<Uri>) {
        if (uris.isEmpty()) return
        val currentCount = _uiState.value.pendingAttachments
            .count { it.status != AttachmentUploadStatus.REMOVED }
        val free = UploadProtocol.MAX_ATTACHMENTS - currentCount
        if (free <= 0) {
            _uiState.update {
                it.copy(attachmentError = "К сообщению можно прикрепить не более 10 файлов")
            }
            return
        }
        val selected = uris.distinct().take(free)
        _uiState.update {
            it.copy(
                attachmentError = if (uris.size > free) {
                    "Можно прикрепить не более 10 файлов: лишние не добавлены"
                } else {
                    null
                },
                sendError = null,
            )
        }

        for (uri in selected) {
            viewModelScope.launch(Dispatchers.IO) {
                runCatching {
                    app.contentResolver.takePersistableUriPermission(
                        uri,
                        Intent.FLAG_GRANT_READ_URI_PERMISSION,
                    )
                }
                val prepared = try {
                    prepareSemaphore.withPermit { files.prepare(uri) }
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    _uiState.update {
                        it.copy(attachmentError = e.toUserMessage())
                    }
                    return@launch
                }

                var accepted: PendingAttachmentUi? = null
                _uiState.update { state ->
                    val count = state.pendingAttachments
                        .count { it.status != AttachmentUploadStatus.REMOVED }
                    if (count >= UploadProtocol.MAX_ATTACHMENTS) {
                        state
                    } else {
                        val item = PendingAttachmentUi(
                            localId = UUID.randomUUID().toString(),
                            uri = prepared.uri,
                            filename = prepared.filename,
                            mime = prepared.mime,
                            size = prepared.size,
                            sha256 = prepared.sha256,
                        )
                        accepted = item
                        state.copy(
                            pendingAttachments = state.pendingAttachments + item,
                            attachmentError = null,
                        )
                    }
                }
                val pending = accepted ?: return@launch
                startUploadJob(pending, prepared)
            }
        }
    }

    private fun startUploadJob(
        pending: PendingAttachmentUi,
        prepared: FileRepository.PreparedFile,
    ) {
        val job = viewModelScope.launch(Dispatchers.IO) {
            uploadSemaphore.withPermit {
                updatePendingAttachment(pending.localId) {
                    it.copy(
                        status = AttachmentUploadStatus.UPLOADING,
                        uploadedBytes = 0,
                        error = null,
                        attachment = null,
                        attachmentId = null,
                    )
                }
                try {
                    val attachment = files.upload(
                        prepared = prepared,
                        idempotencyKey = pending.localId,
                        onStarted = { uploadId ->
                            updatePendingAttachment(pending.localId) {
                                it.copy(uploadId = uploadId)
                            }
                        },
                        onProgress = { received ->
                            updatePendingAttachment(pending.localId) {
                                it.copy(
                                    uploadedBytes = received.coerceAtMost(it.size),
                                )
                            }
                        },
                    )
                    updatePendingAttachment(pending.localId) {
                        it.copy(
                            status = AttachmentUploadStatus.UPLOADED,
                            uploadedBytes = it.size,
                            attachmentId = attachment.id,
                            attachment = attachment,
                            error = null,
                        )
                    }
                } catch (e: CancellationException) {
                    updatePendingAttachment(pending.localId) { current ->
                        if (current.status == AttachmentUploadStatus.REMOVED) {
                            current
                        } else {
                            current.copy(status = AttachmentUploadStatus.CANCELLED)
                        }
                    }
                    throw e
                } catch (e: SessionRejectedException) {
                    updatePendingAttachment(pending.localId) {
                        it.copy(
                            status = AttachmentUploadStatus.FAILED,
                            error = e.toUserMessage(),
                        )
                    }
                    handleSessionRejected()
                } catch (e: Exception) {
                    updatePendingAttachment(pending.localId) {
                        it.copy(
                            status = AttachmentUploadStatus.FAILED,
                            error = e.toUserMessage(),
                        )
                    }
                    handlePasswordChangeRequired(e)
                }
            }
        }
        uploadJobs[pending.localId] = job
        job.invokeOnCompletion {
            uploadJobs.remove(pending.localId, job)
        }
    }

    fun cancelAttachment(localId: String) {
        val pending = _uiState.value.pendingAttachments
            .firstOrNull { it.localId == localId } ?: return
        uploadJobs.remove(localId)?.cancel()
        updatePendingAttachment(localId) {
            it.copy(status = AttachmentUploadStatus.CANCELLED, error = null)
        }
        val uploadId = pending.uploadId
        if (uploadId != null) {
            viewModelScope.launch(Dispatchers.IO) {
                files.cancelUpload(uploadId)
            }
        }
    }

    fun retryAttachment(localId: String) {
        val pending = _uiState.value.pendingAttachments
            .firstOrNull { it.localId == localId } ?: return
        if (!pending.canRetry) {
            _uiState.update {
                it.copy(
                    attachmentError = "Повторить загрузку можно не более " +
                        "${UploadProtocol.MAX_UPLOAD_RETRIES} раз. Выберите файл заново.",
                )
            }
            return
        }
        val updated = pending.copy(
            status = AttachmentUploadStatus.UPLOADING,
            uploadedBytes = 0,
            error = null,
            attachment = null,
            attachmentId = null,
            uploadId = null,
            retryCount = pending.retryCount + 1,
        )
        updatePendingAttachment(localId) { updated }
        val oldUploadId = pending.uploadId
        if (oldUploadId != null) {
            viewModelScope.launch(Dispatchers.IO) {
                files.cancelUpload(oldUploadId)
            }
        }
        startUploadJob(
            updated,
            FileRepository.PreparedFile(
                uri = pending.uri,
                filename = pending.filename,
                mime = pending.mime,
                size = pending.size,
                sha256 = pending.sha256,
            ),
        )
    }

    fun removeAttachment(localId: String) {
        val pending = _uiState.value.pendingAttachments
            .firstOrNull { it.localId == localId } ?: return
        uploadJobs.remove(localId)?.cancel()
        _uiState.update { state ->
            state.copy(
                pendingAttachments = state.pendingAttachments.filterNot {
                    it.localId == localId
                },
            )
        }
        val uploadId = pending.uploadId
        if (uploadId != null) {
            viewModelScope.launch(Dispatchers.IO) {
                files.cancelUpload(uploadId)
            }
        }
    }

    private fun updatePendingAttachment(
        localId: String,
        transform: (PendingAttachmentUi) -> PendingAttachmentUi,
    ) {
        _uiState.update { state ->
            state.copy(
                pendingAttachments = state.pendingAttachments.map { item ->
                    if (item.localId == localId) transform(item) else item
                },
            )
        }
    }

    private fun cancelAllUploads() {
        val jobs = uploadJobs.values.toList()
        uploadJobs.clear()
        jobs.forEach { it.cancel() }
    }

    // ---------------------------------------------------------------------
    // Файлы: скачивание, share, «Избранное»
    // ---------------------------------------------------------------------

    fun downloadAttachment(attachment: AttachmentDto, target: Uri) {
        viewModelScope.launch(Dispatchers.IO) {
            try {
                files.downloadTo(attachment, target)
                _uiState.update {
                    it.copy(statusMessage = "Файл сохранён: ${attachment.displayName}")
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update { it.copy(attachmentError = e.toUserMessage()) }
                }
            }
        }
    }

    fun shareAttachment(attachment: AttachmentDto) {
        if (attachment.isDeleted) {
            _uiState.update {
                it.copy(attachmentError = "Файл удалён автоочисткой и недоступен")
            }
            return
        }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val uri = files.cacheForShare(attachment)
                _uiState.update {
                    it.copy(
                        shareRequest = ShareRequestUi(
                            uri = uri,
                            mime = attachment.mime.ifBlank { "application/octet-stream" },
                            filename = attachment.displayName,
                        ),
                        attachmentError = null,
                    )
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update { it.copy(attachmentError = e.toUserMessage()) }
                }
            }
        }
    }

    fun consumeShareRequest() {
        _uiState.update { it.copy(shareRequest = null) }
    }

    fun saveAttachmentToSaved(attachment: AttachmentDto) {
        if (attachment.isDeleted) {
            _uiState.update {
                it.copy(attachmentError = "Файл удалён и не может быть сохранён")
            }
            return
        }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val item = files.saveFile(attachment.id)
                repository.upsertSavedItem(item)
                _uiState.update {
                    it.copy(
                        statusMessage = "Файл сохранён в «Избранное». ${SavedRetention.NOTICE}",
                        attachmentError = null,
                    )
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update { it.copy(attachmentError = e.toUserMessage()) }
                }
            }
        }
    }

    fun showSaved() {
        _uiState.update {
            it.copy(savedVisible = true, savedError = null)
        }
        refreshSaved()
    }

    fun hideSaved() {
        _uiState.update { it.copy(savedVisible = false, savedError = null) }
    }

    fun refreshSaved() {
        if (_uiState.value.savedBusy) return
        _uiState.update { it.copy(savedBusy = true, savedError = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val page = files.listSaved(limit = 100)
                repository.replaceSavedItems(page.items)
                _uiState.update {
                    it.copy(
                        savedBusy = false,
                        savedError = null,
                        savedNotice = page.retentionNotice.ifBlank {
                            SavedRetention.NOTICE
                        },
                        savedHasMore = page.hasMore,
                    )
                }
            } catch (e: CancellationException) {
                _uiState.update { it.copy(savedBusy = false) }
                throw e
            } catch (e: SessionRejectedException) {
                _uiState.update { it.copy(savedBusy = false) }
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update {
                        it.copy(savedBusy = false, savedError = e.toUserMessage())
                    }
                } else {
                    _uiState.update { it.copy(savedBusy = false) }
                }
            }
        }
    }

    fun deleteSavedItem(savedId: String) {
        viewModelScope.launch(Dispatchers.IO) {
            try {
                files.unsave(savedId)
                repository.deleteSavedItem(savedId)
                _uiState.update { it.copy(savedError = null) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update { it.copy(savedError = e.toUserMessage()) }
                }
            }
        }
    }

    private suspend fun handleSessionRejected() {
        if (sessionExpiryHandled) return
        sessionExpiryHandled = true
        ServiceController.stop(app)
        stopChatObservers()
        tasksRefreshGeneration += 1
        cancelAllUploads()
        updateCheckAttempted = false
        updateCheckJob?.cancel()
        updateCheckJob = null
        updateDownloadJob?.cancel()
        updateDownloadJob = null
        runCatching { sessions.logoutLocal() }
        runCatching { repository.clearAll() }
        _uiState.update {
            it.copy(
                screen = Screen.Pairing,
                session = null,
                pendingPairingToken = null,
                chats = emptyList(),
                selectedChat = null,
                messages = emptyList(),
                pendingAttachments = emptyList(),
                savedItems = emptyList(),
                savedVisible = false,
                tasks = emptyList(),
                taskDialog = null,
                selectedTaskId = null,
                taskEvents = emptyList(),
                tasksError = null,
                tasksLoading = false,
                taskDialogOpening = false,
                taskActionError = null,
                mainTab = MainTab.Chats,
                taskFilters = TaskListFilters(),
                busy = false,
                syncing = false,
                statusMessage = "Сессия истекла. Отсканируйте новый QR-код в desktop-клиенте.",
                error = null,
                syncError = null,
                sendError = null,
                attachmentError = null,
                passwordChanging = false,
                passwordError = null,
                updateInfo = null,
                updateDialogVisible = false,
                updateDownloading = false,
                updateProgress = 0,
                updateFilePath = null,
                updateReady = false,
                updateError = null,
                updateInstallPermissionRequired = false,
            )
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
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update { it.copy(syncError = e.toUserMessage()) }
                }
            }
        }
    }

    // ---------------------------------------------------------------------
    // Задания
    // ---------------------------------------------------------------------

    fun selectMainTab(tab: MainTab) {
        _uiState.update {
            it.copy(
                mainTab = tab,
                taskActionError = null,
                selectedTaskId = null,
                taskEvents = emptyList(),
            )
        }
        if (tab == MainTab.Tasks && _uiState.value.onLan) refreshTasks()
    }

    fun setTaskRoleFilter(role: TaskRoleFilter) {
        val userRole = _uiState.value.session?.role.orEmpty()
        if (role == TaskRoleFilter.CREATOR && !TaskPermissions.canViewCreated(userRole)) return
        if (role == TaskRoleFilter.ALL && !TaskPermissions.canViewAll(userRole)) return
        _uiState.update { it.copy(taskFilters = it.taskFilters.copy(role = role)) }
        refreshTasks()
    }

    fun setTaskStatusFilter(status: String?) {
        _uiState.update {
            it.copy(taskFilters = it.taskFilters.copy(status = status))
        }
    }

    fun setTaskPriorityFilter(priority: String?) {
        _uiState.update {
            it.copy(taskFilters = it.taskFilters.copy(priority = priority))
        }
    }

    fun toggleTaskOverdueFilter() {
        _uiState.update {
            it.copy(taskFilters = it.taskFilters.copy(overdueOnly = !it.taskFilters.overdueOnly))
        }
    }

    fun clearTaskFilters() {
        _uiState.update { it.copy(taskFilters = TaskListFilters(role = it.taskFilters.role)) }
    }

    fun refreshTasks() {
        val state = _uiState.value
        val session = state.session ?: return
        if (session.mustChangePassword) return
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update { it.copy(tasksLoading = false, tasksError = null) }
            return
        }
        val role = when {
            state.taskFilters.role == TaskRoleFilter.ALL &&
                !TaskPermissions.canViewAll(session.role) -> TaskRoleFilter.ASSIGNEE
            state.taskFilters.role == TaskRoleFilter.CREATOR &&
                !TaskPermissions.canViewCreated(session.role) -> TaskRoleFilter.ASSIGNEE
            else -> state.taskFilters.role
        }
        val generation = ++tasksRefreshGeneration
        _uiState.update {
            it.copy(
                tasksLoading = true,
                tasksError = null,
                taskFilters = it.taskFilters.copy(role = role),
            )
        }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                syncEngine.loadTasks(role.wire)
                if (generation == tasksRefreshGeneration) {
                    _uiState.update { it.copy(tasksLoading = false, tasksError = null) }
                }
            } catch (e: CancellationException) {
                if (generation == tasksRefreshGeneration) {
                    _uiState.update { it.copy(tasksLoading = false) }
                }
                throw e
            } catch (e: SessionRejectedException) {
                if (generation == tasksRefreshGeneration) {
                    _uiState.update { it.copy(tasksLoading = false) }
                }
                handleSessionRejected()
            } catch (e: Exception) {
                if (generation == tasksRefreshGeneration) {
                    if (handlePasswordChangeRequired(e)) {
                        _uiState.update { it.copy(tasksLoading = false) }
                    } else {
                        _uiState.update {
                            it.copy(
                                tasksLoading = false,
                                tasksError = if (LanNetwork.isAvailable(app)) {
                                    e.toUserMessage()
                                } else {
                                    null
                                },
                            )
                        }
                    }
                }
            }
        }
    }

    /**
     * Долгое нажатие на сообщении. Исполнитель не выбирается вручную:
     * direct — собеседник, группа — автор сообщения.
     */
    fun startTaskFromMessage(message: MessageEntity) {
        val state = _uiState.value
        val chat = state.selectedChat ?: return
        val session = state.session ?: return
        if (!TaskPermissions.canCreate(session.role)) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_forbidden))
            }
            return
        }
        if (!TaskPermissions.canCreateFromChat(chat.type)) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_saved_chat_forbidden))
            }
            return
        }
        if (message.type == "task" || message.taskId != null) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_from_card_forbidden))
            }
            return
        }
        val members = com.lanchat.android.data.ProtocolJson.membersFromJson(chat.membersJson)
        val assigneeId = if (chat.type == ChatEntity.TYPE_DIRECT) {
            members.firstOrNull { it.userId != session.userId }?.userId
        } else {
            message.senderId
        }
        if (assigneeId.isNullOrBlank()) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_assignee_missing))
            }
            return
        }
        val sourceMessageId = message.id.takeIf { !it.startsWith(ChatRepository.LOCAL_PREFIX) }
        if (chat.type != ChatEntity.TYPE_DIRECT && sourceMessageId == null) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_message_not_sent))
            }
            return
        }
        val assigneeName = members.firstOrNull { it.userId == assigneeId }?.displayName
            ?: message.senderName
            ?: app.getString(R.string.task_employee_fallback)
        val sourceText = when {
            !message.text.isNullOrBlank() -> message.text
            attachmentsFromJson(message.attachmentsJson).isNotEmpty() ->
                app.getString(R.string.chat_attachment)
            else -> null
        }
        _uiState.update {
            it.copy(
                taskDialog = TaskDialogUi(
                    mode = TaskDialogMode.Create,
                    chatId = chat.id,
                    chatTitle = chat.displayTitle(),
                    assigneeId = assigneeId,
                    assigneeName = assigneeName,
                    sourceMessageId = sourceMessageId,
                    sourceText = sourceText,
                ),
                taskActionError = null,
                selectedTaskId = null,
            )
        }
    }

    /** Долгое нажатие на участнике/строке сотрудника: сначала direct-чат. */
    fun startTaskForUser(userId: String, displayName: String) {
        val state = _uiState.value
        val session = state.session ?: return
        if (!TaskPermissions.canCreate(session.role)) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_forbidden))
            }
            return
        }
        if (userId == session.userId) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_self_forbidden))
            }
            return
        }
        if (state.taskDialogOpening) return
        val cached = state.chats.firstOrNull {
            it.chat.type == ChatEntity.TYPE_DIRECT && it.chat.counterpartId == userId
        }?.chat
        if (cached != null) {
            _uiState.update {
                it.copy(
                    taskDialog = TaskDialogUi(
                        mode = TaskDialogMode.Create,
                        chatId = cached.id,
                        chatTitle = cached.displayTitle(),
                        assigneeId = userId,
                        assigneeName = displayName,
                    ),
                    taskActionError = null,
                    selectedTaskId = null,
                    newChatVisible = false,
                )
            }
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_open_chat_offline))
            }
            return
        }
        _uiState.update { it.copy(taskDialogOpening = true, taskActionError = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val chat = syncEngine.startDirectChat(userId)
                _uiState.update {
                    it.copy(
                        taskDialogOpening = false,
                        taskDialog = TaskDialogUi(
                            mode = TaskDialogMode.Create,
                            chatId = chat.id,
                            chatTitle = chat.title ?: displayName,
                            assigneeId = userId,
                            assigneeName = displayName,
                        ),
                        newChatVisible = false,
                    )
                }
            } catch (e: CancellationException) {
                _uiState.update { it.copy(taskDialogOpening = false) }
                throw e
            } catch (e: SessionRejectedException) {
                _uiState.update { it.copy(taskDialogOpening = false) }
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update {
                        it.copy(
                            taskDialogOpening = false,
                            taskActionError = e.toUserMessage(),
                        )
                    }
                }
            }
        }
    }

    fun openTask(taskId: String) {
        _uiState.update {
            it.copy(selectedTaskId = taskId, taskActionError = null)
        }
        taskEventsJob?.cancel()
        taskEventsJob = viewModelScope.launch(Dispatchers.IO) {
            repository.observeTaskEvents(taskId)
                .catch { }
                .collect { events ->
                    _uiState.update {
                        if (it.selectedTaskId == taskId) {
                            it.copy(taskEvents = events)
                        } else {
                            it
                        }
                    }
                }
        }
        if (!LanNetwork.isAvailable(app)) return
        viewModelScope.launch(Dispatchers.IO) {
            try {
                syncEngine.loadTask(taskId)
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                handleSessionRejected()
            } catch (e: Exception) {
                // Детали могли уже быть в кэше; не мешаем офлайн-просмотру.
            }
        }
    }

    fun closeTask() {
        taskEventsJob?.cancel()
        taskEventsJob = null
        _uiState.update {
            it.copy(selectedTaskId = null, taskEvents = emptyList(), taskActionError = null)
        }
    }

    fun startEditTask(taskId: String) {
        val state = _uiState.value
        val session = state.session ?: return
        val task = state.tasks.firstOrNull { it.id == taskId } ?: return
        if (!TaskPermissions.canEdit(task.creatorId, session.userId, session.role)) {
            _uiState.update { it.copy(taskActionError = app.getString(R.string.task_forbidden)) }
            return
        }
        taskEventsJob?.cancel()
        taskEventsJob = null
        val chatTitle = state.chats.firstOrNull { it.chat.id == task.chatId }?.chat?.displayTitle()
        _uiState.update {
            it.copy(
                taskDialog = TaskDialogUi(
                    mode = TaskDialogMode.Edit,
                    taskId = task.id,
                    chatId = task.chatId,
                    chatTitle = chatTitle,
                    assigneeId = task.assigneeId,
                    assigneeName = state.taskAssigneeName(task.assigneeId),
                    title = task.title,
                    description = task.description.orEmpty(),
                    priority = task.priority,
                    dueDate = task.dueDate,
                ),
                selectedTaskId = null,
                taskEvents = emptyList(),
                taskActionError = null,
            )
        }
    }

    fun setTaskTitle(value: String) {
        updateTaskDialog { it.copy(title = value.take(TaskDraftRules.MAX_TITLE_LENGTH + 20)) }
    }

    fun setTaskDescription(value: String) {
        updateTaskDialog {
            it.copy(description = value.take(TaskDraftRules.MAX_DESCRIPTION_LENGTH + 100))
        }
    }

    fun setTaskPriority(priority: String) {
        if (!TaskPriority.isKnown(priority)) return
        updateTaskDialog {
            it.copy(
                priority = priority,
                // «Срочно»/«Обычное» блокируют и очищают дату.
                dueDate = TaskDraftRules.dueDateAfterPriorityChange(priority, it.dueDate),
            )
        }
    }

    fun setTaskDueDate(value: String?) {
        val dialog = _uiState.value.taskDialog ?: return
        if (dialog.priority != TaskPriority.DEADLINE) return
        if (value != null && TaskDates.isPast(value)) {
            updateTaskDialog { it.copy(error = app.getString(R.string.task_due_past)) }
            return
        }
        updateTaskDialog { it.copy(dueDate = value, error = null) }
    }

    fun dismissTaskDialog() {
        if (_uiState.value.taskDialog?.saving == true) return
        _uiState.update { it.copy(taskDialog = null) }
    }

    fun submitTask() {
        val state = _uiState.value
        val dialog = state.taskDialog ?: return
        val session = state.session ?: return
        if (dialog.saving) return
        if (dialog.mode == TaskDialogMode.Create && !TaskPermissions.canCreate(session.role)) {
            updateTaskDialog { it.copy(error = app.getString(R.string.task_forbidden)) }
            return
        }
        val validation = TaskDraftRules.validate(
            title = dialog.title,
            description = dialog.description,
            priority = dialog.priority,
            dueDate = dialog.dueDate,
        )
        if (validation != null) {
            updateTaskDialog { it.copy(error = taskDraftErrorText(validation)) }
            return
        }
        if (!LanNetwork.isAvailable(app)) {
            updateTaskDialog { it.copy(error = app.getString(R.string.task_create_offline)) }
            return
        }
        updateTaskDialog { it.copy(saving = true, error = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                if (dialog.mode == TaskDialogMode.Create) {
                    syncEngine.createTask(
                        request = TaskCreateRequest(
                            chatId = dialog.chatId,
                            sourceMessageId = dialog.sourceMessageId,
                            assigneeId = dialog.assigneeId,
                            title = dialog.title.trim(),
                            description = dialog.description.trim().takeIf { it.isNotEmpty() },
                            priority = dialog.priority,
                            dueDate = dialog.dueDate.takeIf {
                                dialog.priority == TaskPriority.DEADLINE
                            },
                        ),
                        idempotencyKey = dialog.idempotencyKey,
                    )
                } else {
                    val taskId = dialog.taskId
                        ?: throw IllegalArgumentException("Не выбрано задание")
                    syncEngine.updateTask(
                        taskId = taskId,
                        request = TaskUpdateRequest(
                            title = dialog.title.trim(),
                            description = dialog.description.trim().takeIf { it.isNotEmpty() },
                            priority = dialog.priority,
                            dueDate = dialog.dueDate.takeIf {
                                dialog.priority == TaskPriority.DEADLINE
                            },
                        ),
                    )
                }
                _uiState.update {
                    it.copy(
                        taskDialog = null,
                        taskActionError = null,
                        statusMessage = app.getString(
                            if (dialog.mode == TaskDialogMode.Create) {
                                R.string.task_created
                            } else {
                                R.string.task_updated
                            },
                        ),
                    )
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: SessionRejectedException) {
                updateTaskDialog { it.copy(saving = false) }
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    updateTaskDialog {
                        it.copy(saving = false, error = e.toUserMessage())
                    }
                }
            }
        }
    }

    fun changeTaskStatus(taskId: String, status: String) {
        val state = _uiState.value
        val session = state.session ?: return
        val task = state.tasks.firstOrNull { it.id == taskId } ?: return
        if (!TaskPermissions.statusActions(
                task.status,
                task.assigneeId,
                task.creatorId,
                session.userId,
                session.role,
            ).contains(status)
        ) {
            _uiState.update { it.copy(taskActionError = app.getString(R.string.task_forbidden)) }
            return
        }
        runTaskAction(taskId) { syncEngine.changeTaskStatus(taskId, status) }
    }

    fun cancelTask(taskId: String) {
        val state = _uiState.value
        val session = state.session ?: return
        val task = state.tasks.firstOrNull { it.id == taskId } ?: return
        if (!TaskPermissions.canCancel(
                task.creatorId,
                task.status,
                session.userId,
                session.role,
            )
        ) {
            _uiState.update { it.copy(taskActionError = app.getString(R.string.task_forbidden)) }
            return
        }
        runTaskAction(taskId) { syncEngine.cancelTask(taskId) }
    }

    fun reopenTask(taskId: String) {
        val state = _uiState.value
        val session = state.session ?: return
        val task = state.tasks.firstOrNull { it.id == taskId } ?: return
        if (!TaskPermissions.canReopen(
                task.creatorId,
                task.status,
                session.userId,
                session.role,
            )
        ) {
            _uiState.update { it.copy(taskActionError = app.getString(R.string.task_forbidden)) }
            return
        }
        runTaskAction(taskId) { syncEngine.reopenTask(taskId) }
    }

    fun clearTaskActionError() {
        _uiState.update { it.copy(taskActionError = null) }
    }

    private fun runTaskAction(taskId: String, action: suspend () -> Unit) {
        if (_uiState.value.taskActionBusy) return
        if (!LanNetwork.isAvailable(app)) {
            _uiState.update {
                it.copy(taskActionError = app.getString(R.string.task_action_offline))
            }
            return
        }
        _uiState.update { it.copy(taskActionBusy = true, taskActionError = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                action()
                _uiState.update {
                    it.copy(taskActionBusy = false, taskActionError = null)
                }
            } catch (e: CancellationException) {
                _uiState.update { it.copy(taskActionBusy = false) }
                throw e
            } catch (e: SessionRejectedException) {
                _uiState.update { it.copy(taskActionBusy = false) }
                handleSessionRejected()
            } catch (e: Exception) {
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update {
                        it.copy(taskActionBusy = false, taskActionError = e.toUserMessage())
                    }
                }
            }
        }
    }

    private fun updateTaskDialog(transform: (TaskDialogUi) -> TaskDialogUi) {
        _uiState.update { state ->
            val dialog = state.taskDialog ?: return@update state
            state.copy(taskDialog = transform(dialog))
        }
    }

    private fun taskDraftErrorText(error: TaskDraftError): String = when (error) {
        TaskDraftError.TITLE_REQUIRED -> app.getString(R.string.task_error_title_required)
        TaskDraftError.TITLE_TOO_LONG -> app.getString(R.string.task_error_title_long)
        TaskDraftError.DESCRIPTION_TOO_LONG -> app.getString(R.string.task_error_description_long)
        TaskDraftError.INVALID_PRIORITY -> app.getString(R.string.task_error_priority)
        TaskDraftError.DUE_REQUIRED -> app.getString(R.string.task_error_due_required)
        TaskDraftError.DUE_INVALID -> app.getString(R.string.task_error_due_invalid)
        TaskDraftError.DUE_PAST -> app.getString(R.string.task_due_past)
        TaskDraftError.DUE_NOT_ALLOWED -> app.getString(R.string.task_error_due_not_allowed)
    }

    private fun com.lanchat.android.AppUiState.taskAssigneeName(userId: String): String {
        if (userId.isBlank()) return app.getString(R.string.task_employee_fallback)
        if (userId == session?.userId) return session?.displayName ?: "Я"
        chats.forEach { row ->
            com.lanchat.android.data.ProtocolJson.membersFromJson(row.chat.membersJson)
                .firstOrNull { it.userId == userId }
                ?.displayName
                ?.takeIf { it.isNotBlank() }
                ?.let { return it }
        }
        return app.getString(R.string.task_employee_fallback)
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
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update {
                        it.copy(newChatBusy = false, newChatError = e.toUserMessage())
                    }
                }
            }
        }
    }

    fun createGroupChat(title: String, memberIds: List<String>) {
        if (title.isBlank() || memberIds.isEmpty()) {
            showError("Введите название группы и выберите участников")
            return
        }
        _uiState.update { it.copy(newChatBusy = true, newChatError = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val chat = syncEngine.startGroupChat(title.trim(), memberIds)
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
                if (!handlePasswordChangeRequired(e)) {
                    _uiState.update {
                        it.copy(newChatBusy = false, newChatError = e.toUserMessage())
                    }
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
            if (savedJob?.isActive != true) startSavedObserver()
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
        startSavedObserver()
        startTasksObserver()
        refreshChats()
    }

    private fun startTasksObserver() {
        tasksJob?.cancel()
        tasksJob = viewModelScope.launch(Dispatchers.IO) {
            repository.observeTasks()
                .catch { }
                .collect { tasks ->
                    _uiState.update { it.copy(tasks = tasks) }
                }
        }
    }

    private fun startSavedObserver() {
        savedJob?.cancel()
        savedJob = viewModelScope.launch(Dispatchers.IO) {
            repository.observeSavedItems()
                .catch { }
                .collect { items ->
                    _uiState.update { it.copy(savedItems = items) }
                }
        }
    }

    private fun stopChatObservers() {
        chatsJob?.cancel()
        chatsJob = null
        messagesJob?.cancel()
        messagesJob = null
        readPushJob?.cancel()
        readPushJob = null
        savedJob?.cancel()
        savedJob = null
        tasksJob?.cancel()
        tasksJob = null
        taskEventsJob?.cancel()
        taskEventsJob = null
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
                handlePasswordChangeRequired(e)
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
                        if (_uiState.value.mainTab == MainTab.Tasks) refreshTasks()
                        _uiState.value.server?.let { maybeCheckForUpdate(it) }
                    }
                }
        }
    }

    /** ChatService/FGS при 4403 сам очищает токены; UI переключается на QR. */
    private fun observeSessionExpiry() {
        viewModelScope.launch {
            sessions.sessionExpired.collect { event ->
                if (event > 0 && !sessionExpiryHandled) {
                    handleSessionRejected()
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
                    screen = when {
                        snapshot.session == null -> Screen.Pairing
                        snapshot.session.mustChangePassword -> Screen.ChangePassword
                        else -> Screen.Chats
                    },
                    server = snapshot.server,
                    pendingPairingToken = snapshot.pendingPairingToken,
                    session = snapshot.session,
                    deviceName = snapshot.deviceName,
                    busy = false,
                    passwordChanging = false,
                    passwordError = null,
                )
            }

            val session = snapshot.session
            if (session != null && snapshot.server != null) {
                sessions.activate(
                    session = session,
                    server = snapshot.server,
                    deviceName = snapshot.deviceName,
                )
            }
            if (session != null && !session.mustChangePassword) {
                startChatObservers(session)
                ServiceController.start(app)
                snapshot.server?.let { maybeCheckForUpdate(it) }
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

    private companion object {
        const val APK_MIME_TYPE = "application/vnd.android.package-archive"
    }
}

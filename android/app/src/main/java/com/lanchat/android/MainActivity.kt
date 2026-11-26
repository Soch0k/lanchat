package com.lanchat.android

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.runtime.getValue
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.lanchat.android.ui.AppRoot
import com.lanchat.android.ui.theme.LanChatTheme

class MainActivity : ComponentActivity() {

    private val viewModel: AppViewModel by viewModels()

    private val notificationPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) {
        viewModel.refreshNotifications()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        askForNotificationPermissionIfNeeded()

        setContent {
            LanChatTheme {
                val state by viewModel.uiState.collectAsStateWithLifecycle()
                AppRoot(
                    state = state,
                    onQrScanned = viewModel::onQrScanned,
                    onRetryRedeem = viewModel::retryRedeem,
                    onOpenLogin = viewModel::openLogin,
                    onBackToPairing = viewModel::backToPairing,
                    onLogin = viewModel::login,
                    onDiscoverFingerprint = viewModel::discoverCaFingerprint,
                    onChangePassword = viewModel::changeTemporaryPassword,
                    onLogout = viewModel::logout,
                    onCameraDenied = viewModel::onCameraDenied,
                    onOpenChat = viewModel::openChat,
                    onCloseChat = viewModel::closeChat,
                    onSendMessage = viewModel::sendMessage,
                    onRetryOutbox = viewModel::retryOutbox,
                    onTogglePin = viewModel::togglePin,
                    onShowNewChat = viewModel::showNewChat,
                    onDismissNewChat = viewModel::hideNewChat,
                    onSelectNewChatUser = viewModel::startDirectChat,
                    onCreateGroup = viewModel::createGroupChat,
                    onAttachFiles = viewModel::onFilesPicked,
                    onCancelAttachment = viewModel::cancelAttachment,
                    onRetryAttachment = viewModel::retryAttachment,
                    onRemoveAttachment = viewModel::removeAttachment,
                    onDownloadAttachment = viewModel::downloadAttachment,
                    onShareAttachment = viewModel::shareAttachment,
                    onConsumeShareRequest = viewModel::consumeShareRequest,
                    onSaveAttachment = viewModel::saveAttachmentToSaved,
                    onShowSaved = viewModel::showSaved,
                    onRefreshSaved = viewModel::refreshSaved,
                    onHideSaved = viewModel::hideSaved,
                    onDeleteSaved = viewModel::deleteSavedItem,
                    onSelectTab = viewModel::selectMainTab,
                    onRefreshTasks = viewModel::refreshTasks,
                    onTaskRoleFilter = viewModel::setTaskRoleFilter,
                    onTaskStatusFilter = viewModel::setTaskStatusFilter,
                    onTaskPriorityFilter = viewModel::setTaskPriorityFilter,
                    onTaskOverdueToggle = viewModel::toggleTaskOverdueFilter,
                    onTaskClearFilters = viewModel::clearTaskFilters,
                    onOpenTask = viewModel::openTask,
                    onCloseTask = viewModel::closeTask,
                    onCreateTaskFromMessage = viewModel::startTaskFromMessage,
                    onCreateTaskForUser = viewModel::startTaskForUser,
                    onTaskTitleChange = viewModel::setTaskTitle,
                    onTaskDescriptionChange = viewModel::setTaskDescription,
                    onTaskPriorityChange = viewModel::setTaskPriority,
                    onTaskDueDateChange = viewModel::setTaskDueDate,
                    onTaskSubmit = viewModel::submitTask,
                    onTaskDialogDismiss = viewModel::dismissTaskDialog,
                    onTaskStatus = viewModel::changeTaskStatus,
                    onTaskCancel = viewModel::cancelTask,
                    onTaskReopen = viewModel::reopenTask,
                    onTaskEdit = viewModel::startEditTask,
                    onDownloadUpdate = viewModel::downloadUpdate,
                    onInstallUpdate = ::installUpdate,
                    onDismissUpdate = viewModel::dismissUpdateDialog,
                    onOpenUpdateSettings = ::openUpdateInstallSettings,
                )
            }
        }
    }

    override fun onResume() {
        super.onResume()
        viewModel.setAppForeground(true)
        viewModel.refreshNotifications()
        viewModel.refreshUpdateInstallPermission(packageManager.canRequestPackageInstalls())
    }

    override fun onPause() {
        viewModel.setAppForeground(false)
        super.onPause()
    }

    private fun installUpdate() {
        if (!packageManager.canRequestPackageInstalls()) {
            viewModel.onUpdateInstallPermissionMissing()
            openUpdateInstallSettings()
            return
        }
        val intent = viewModel.updateInstallIntent() ?: return
        startActivity(intent)
        viewModel.onUpdateInstallLaunched()
    }

    private fun openUpdateInstallSettings() {
        startActivity(
            Intent(
                Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                Uri.parse("package:$packageName"),
            ),
        )
    }

    private fun askForNotificationPermissionIfNeeded() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(
                this,
                Manifest.permission.POST_NOTIFICATIONS,
            ) != PackageManager.PERMISSION_GRANTED
        ) {
            notificationPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
    }
}

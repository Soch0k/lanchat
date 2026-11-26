package com.lanchat.android.ui

import android.net.Uri
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.lanchat.android.AppUiState
import com.lanchat.android.MainTab
import com.lanchat.android.R
import com.lanchat.android.Screen
import com.lanchat.android.data.AttachmentDto
import com.lanchat.android.data.ProtocolJson
import com.lanchat.android.data.TaskRoleFilter
import com.lanchat.android.data.db.MessageEntity

@Composable
fun AppRoot(
    state: AppUiState,
    onQrScanned: (String) -> Unit,
    onRetryRedeem: () -> Unit,
    onOpenLogin: () -> Unit,
    onBackToPairing: () -> Unit,
    onLogin: (String, String, String, String) -> Unit,
    onDiscoverFingerprint: (String) -> Unit,
    onChangePassword: (String, String, String) -> Unit,
    onLogout: () -> Unit,
    onCameraDenied: () -> Unit,
    onOpenChat: (String) -> Unit,
    onCloseChat: () -> Unit,
    onSendMessage: (String) -> Unit,
    onRetryOutbox: () -> Unit,
    onTogglePin: (String) -> Unit,
    onShowNewChat: () -> Unit,
    onDismissNewChat: () -> Unit,
    onSelectNewChatUser: (String) -> Unit,
    onCreateGroup: (String, List<String>) -> Unit,
    onAttachFiles: (List<Uri>) -> Unit,
    onCancelAttachment: (String) -> Unit,
    onRetryAttachment: (String) -> Unit,
    onRemoveAttachment: (String) -> Unit,
    onDownloadAttachment: (AttachmentDto, Uri) -> Unit,
    onShareAttachment: (AttachmentDto) -> Unit,
    onConsumeShareRequest: () -> Unit,
    onSaveAttachment: (AttachmentDto) -> Unit,
    onShowSaved: () -> Unit,
    onRefreshSaved: () -> Unit,
    onHideSaved: () -> Unit,
    onDeleteSaved: (String) -> Unit,
    onSelectTab: (MainTab) -> Unit,
    onRefreshTasks: () -> Unit,
    onTaskRoleFilter: (TaskRoleFilter) -> Unit,
    onTaskStatusFilter: (String?) -> Unit,
    onTaskPriorityFilter: (String?) -> Unit,
    onTaskOverdueToggle: () -> Unit,
    onTaskClearFilters: () -> Unit,
    onOpenTask: (String) -> Unit,
    onCloseTask: () -> Unit,
    onCreateTaskFromMessage: (MessageEntity) -> Unit,
    onCreateTaskForUser: (String, String) -> Unit,
    onTaskTitleChange: (String) -> Unit,
    onTaskDescriptionChange: (String) -> Unit,
    onTaskPriorityChange: (String) -> Unit,
    onTaskDueDateChange: (String?) -> Unit,
    onTaskSubmit: () -> Unit,
    onTaskDialogDismiss: () -> Unit,
    onTaskStatus: (String, String) -> Unit,
    onTaskCancel: (String) -> Unit,
    onTaskReopen: (String) -> Unit,
    onTaskEdit: (String) -> Unit,
    onDownloadUpdate: () -> Unit,
    onInstallUpdate: () -> Unit,
    onDismissUpdate: () -> Unit,
    onOpenUpdateSettings: () -> Unit,
) {
    when (state.screen) {
        Screen.Loading -> LoadingScreen()
        Screen.Pairing -> PairingScreen(
            state = state,
            onQrScanned = onQrScanned,
            onRetryRedeem = onRetryRedeem,
            onOpenLogin = onOpenLogin,
            onCameraDenied = onCameraDenied,
        )

        Screen.Login -> LoginScreen(
            state = state,
            onLogin = onLogin,
            onDiscoverFingerprint = onDiscoverFingerprint,
            onBackToPairing = onBackToPairing,
        )

        Screen.ChangePassword -> ChangePasswordScreen(
            state = state,
            onChangePassword = onChangePassword,
            onLogout = onLogout,
        )

        Screen.Chats -> {
            if (state.selectedChat != null) {
                ChatScreen(
                    state = state,
                    onBack = onCloseChat,
                    onSend = onSendMessage,
                    onRetryOutbox = onRetryOutbox,
                    onAttachFiles = onAttachFiles,
                    onCancelAttachment = onCancelAttachment,
                    onRetryAttachment = onRetryAttachment,
                    onRemoveAttachment = onRemoveAttachment,
                    onDownloadAttachment = onDownloadAttachment,
                    onShareAttachment = onShareAttachment,
                    onConsumeShareRequest = onConsumeShareRequest,
                    onSaveAttachment = onSaveAttachment,
                    onCreateTaskFromMessage = onCreateTaskFromMessage,
                    onCreateTaskForUser = onCreateTaskForUser,
                    onOpenTask = onOpenTask,
                )
            } else {
                when (state.mainTab) {
                    MainTab.Chats -> ChatListScreen(
                        state = state,
                        onLogout = onLogout,
                        onOpenChat = onOpenChat,
                        onTogglePin = onTogglePin,
                        onShowNewChat = onShowNewChat,
                        onDismissNewChat = onDismissNewChat,
                        onSelectNewChatUser = onSelectNewChatUser,
                        onCreateGroup = onCreateGroup,
                        onShowSaved = onShowSaved,
                        onShowTasks = { onSelectTab(MainTab.Tasks) },
                        onCreateTaskForUser = onCreateTaskForUser,
                    )

                    MainTab.Tasks -> TasksScreen(
                        state = state,
                        onRefresh = onRefreshTasks,
                        onSelectChats = { onSelectTab(MainTab.Chats) },
                        onSelectTasks = { onSelectTab(MainTab.Tasks) },
                        onRoleFilter = onTaskRoleFilter,
                        onStatusFilter = onTaskStatusFilter,
                        onPriorityFilter = onTaskPriorityFilter,
                        onToggleOverdue = onTaskOverdueToggle,
                        onClearFilters = onTaskClearFilters,
                        onOpenTask = onOpenTask,
                    )
                }
            }
            if (state.savedVisible) {
                SavedFilesDialog(
                    state = state,
                    onDismiss = onHideSaved,
                    onRefresh = onRefreshSaved,
                    onDelete = onDeleteSaved,
                )
            }

            val selectedTask = state.selectedTaskId?.let { id ->
                state.tasks.firstOrNull { it.id == id }
            }
            if (selectedTask != null) {
                TaskDetailDialog(
                    task = selectedTask,
                    events = state.taskEvents,
                    assigneeName = userName(state, selectedTask.assigneeId),
                    creatorName = userName(state, selectedTask.creatorId),
                    chatTitle = state.chats.firstOrNull {
                        it.chat.id == selectedTask.chatId
                    }?.chat?.displayTitle(),
                    userId = state.session?.userId.orEmpty(),
                    role = state.session?.role.orEmpty(),
                    actionBusy = state.taskActionBusy,
                    actionError = state.taskActionError,
                    onDismiss = onCloseTask,
                    onStatus = { status -> onTaskStatus(selectedTask.id, status) },
                    onCancel = { onTaskCancel(selectedTask.id) },
                    onReopen = { onTaskReopen(selectedTask.id) },
                    onEdit = { onTaskEdit(selectedTask.id) },
                )
            }

            state.taskDialog?.let { dialog ->
                TaskDialog(
                    dialog = dialog,
                    onTitleChange = onTaskTitleChange,
                    onDescriptionChange = onTaskDescriptionChange,
                    onPriorityChange = onTaskPriorityChange,
                    onDueDateChange = onTaskDueDateChange,
                    onSubmit = onTaskSubmit,
                    onDismiss = onTaskDialogDismiss,
                )
            }

            if (state.updateDialogVisible && state.updateInfo != null) {
                UpdateDialog(
                    state = state,
                    onDownload = onDownloadUpdate,
                    onInstall = onInstallUpdate,
                    onDismiss = onDismissUpdate,
                    onOpenSettings = onOpenUpdateSettings,
                )
            }
        }
    }
}

@Composable
private fun userName(state: AppUiState, userId: String): String {
    val fallback = stringResource(R.string.task_employee_fallback)
    if (userId.isBlank()) return fallback
    if (userId == state.session?.userId) return state.session?.displayName ?: fallback
    for (row in state.chats) {
        ProtocolJson.membersFromJson(row.chat.membersJson)
            .firstOrNull { it.userId == userId }
            ?.displayName
            ?.takeIf { it.isNotBlank() }
            ?.let { return it }
    }
    return fallback
}

@Composable
private fun LoadingScreen() {
    Box(
        modifier = Modifier.fillMaxSize(),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            CircularProgressIndicator()
            Text(
                text = stringResource(R.string.loading),
                style = MaterialTheme.typography.bodyMedium,
                modifier = Modifier.padding(top = 4.dp),
            )
        }
    }
}

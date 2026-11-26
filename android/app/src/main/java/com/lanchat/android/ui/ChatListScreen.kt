package com.lanchat.android.ui

import android.content.Intent
import android.provider.Settings
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.automirrored.filled.ExitToApp
import androidx.compose.material.icons.filled.Star
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Badge
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Tab
import androidx.compose.material3.TabRow
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.core.net.toUri
import com.lanchat.android.AppUiState
import com.lanchat.android.BuildConfig
import com.lanchat.android.MainTab
import com.lanchat.android.R
import com.lanchat.android.data.TaskStatus
import com.lanchat.android.data.db.ChatListRow
import com.lanchat.android.data.db.TaskEntity
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ChatListScreen(
    state: AppUiState,
    onLogout: () -> Unit,
    onOpenChat: (String) -> Unit,
    onTogglePin: (String) -> Unit,
    onShowNewChat: () -> Unit,
    onDismissNewChat: () -> Unit,
    onSelectNewChatUser: (String) -> Unit,
    onCreateGroup: (String, List<String>) -> Unit,
    onShowSaved: () -> Unit,
    onShowTasks: () -> Unit,
    onCreateTaskForUser: (String, String) -> Unit,
) {
    val context = LocalContext.current
    var actionChat by remember { mutableStateOf<ChatListRow?>(null) }
    val canCreateTask = com.lanchat.android.data.TaskPermissions.canCreate(
        state.session?.role.orEmpty(),
    )
    val myUserId = state.session?.userId.orEmpty()
    val newTasksCount = state.tasks.count {
        it.assigneeId == myUserId && it.status == TaskStatus.NEW
    }
    val openNotificationSettings: () -> Unit = {
        val appContext = context.applicationContext
        val intent = Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
            .putExtra(Settings.EXTRA_APP_PACKAGE, appContext.packageName)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        try {
            appContext.startActivity(intent)
        } catch (e: Exception) {
            runCatching {
                appContext.startActivity(
                    Intent(
                        Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                        "package:${appContext.packageName}".toUri(),
                    ).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                )
            }
        }
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = {
                    Column {
                        Text(
                            text = stringResource(R.string.chats_title),
                            fontWeight = FontWeight.SemiBold,
                        )
                        state.session?.let { session ->
                            Text(
                                text = stringResource(
                                    R.string.chats_logged_in_as,
                                    session.displayName,
                                ),
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                },
                actions = {
                    if (state.syncing) {
                        CircularProgressIndicator(
                            modifier = Modifier
                                .padding(horizontal = 12.dp)
                                .size(20.dp),
                            strokeWidth = 2.dp,
                        )
                    }
                    IconButton(onClick = onShowNewChat) {
                        Icon(Icons.Default.Add, contentDescription = stringResource(R.string.chats_new_direct))
                    }
                    IconButton(onClick = onShowSaved) {
                        Icon(Icons.Default.Star, contentDescription = stringResource(R.string.saved_title))
                    }
                    IconButton(onClick = onLogout) {
                        Icon(Icons.AutoMirrored.Filled.ExitToApp, contentDescription = stringResource(R.string.chats_logout))
                    }
                },
            )
        },
        bottomBar = {
            MainNavigationBar(
                selected = MainTab.Chats,
                newTasksCount = newTasksCount,
                onSelectChats = {},
                onSelectTasks = onShowTasks,
            )
        },
    ) { innerPadding ->
        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
                .padding(horizontal = 12.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            item {
                NetworkStatusRow(available = state.onLan)
            }

            if (!state.onLan) {
                item {
                    InfoBanner(stringResource(R.string.chats_offline))
                }
            }

            state.syncError?.let { error ->
                item { ErrorBanner(error) }
            }

            state.taskActionError?.let { error ->
                item { ErrorBanner(error) }
            }

            state.statusMessage?.let { message ->
                item { InfoBanner(message) }
            }

            if (!state.notificationsEnabled) {
                item {
                    Card(
                        modifier = Modifier.fillMaxWidth(),
                        colors = CardDefaults.cardColors(
                            containerColor = MaterialTheme.colorScheme.errorContainer,
                        ),
                    ) {
                        Column(
                            modifier = Modifier.padding(16.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            Text(
                                text = stringResource(R.string.notifications_disabled_title),
                                style = MaterialTheme.typography.titleMedium,
                                fontWeight = FontWeight.SemiBold,
                                color = MaterialTheme.colorScheme.onErrorContainer,
                            )
                            Text(
                                text = stringResource(R.string.notifications_disabled_text),
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onErrorContainer,
                            )
                            TextButton(onClick = openNotificationSettings) {
                                Text(stringResource(R.string.notifications_open_settings))
                            }
                        }
                    }
                }
            }

            if (state.chats.isEmpty()) {
                item {
                    if (state.syncing) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(24.dp),
                            horizontalArrangement = Arrangement.Center,
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            CircularProgressIndicator(modifier = Modifier.size(22.dp), strokeWidth = 2.dp)
                            Spacer(Modifier.width(12.dp))
                            Text(
                                text = stringResource(R.string.chats_loading),
                                style = MaterialTheme.typography.bodyMedium,
                            )
                        }
                    } else {
                        EmptyChatsCard(onShowNewChat = onShowNewChat)
                    }
                }
            } else {
                items(state.chats, key = { it.chat.id }) { row ->
                    ChatRow(
                        row = row,
                        myUserId = state.session?.userId.orEmpty(),
                        tasks = state.tasks,
                        onClick = { onOpenChat(row.chat.id) },
                        onLongClick = { actionChat = row },
                        onPinClick = { onTogglePin(row.chat.id) },
                    )
                }
            }

            item {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(top = 12.dp, bottom = 24.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    state.server?.let { server ->
                        Text(
                            text = stringResource(R.string.chats_server, server.host, server.port),
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    Text(
                        text = "LanChat ${BuildConfig.VERSION_NAME}",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }
        }
    }

    actionChat?.let { row ->
        AlertDialog(
            onDismissRequest = { actionChat = null },
            title = { Text(row.chat.displayTitle()) },
            text = {
                Text(
                    if (row.isPinned) {
                        stringResource(R.string.chat_unpin_confirm)
                    } else {
                        stringResource(R.string.chat_pin_confirm)
                    },
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        onTogglePin(row.chat.id)
                        actionChat = null
                    },
                ) {
                    Text(
                        if (row.isPinned) {
                            stringResource(R.string.chat_unpin)
                        } else {
                            stringResource(R.string.chat_pin)
                        },
                    )
                }
            },
            dismissButton = {
                TextButton(onClick = { actionChat = null }) {
                    Text(stringResource(R.string.cancel))
                }
            },
        )
    }

    if (state.newChatVisible) {
        NewChatDialog(
            state = state,
            canCreateTask = canCreateTask,
            onDismiss = onDismissNewChat,
            onSelectUser = onSelectNewChatUser,
            onCreateGroup = onCreateGroup,
            onCreateTaskForUser = onCreateTaskForUser,
        )
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun ChatRow(
    row: ChatListRow,
    myUserId: String,
    tasks: List<TaskEntity>,
    onClick: () -> Unit,
    onLongClick: () -> Unit,
    onPinClick: () -> Unit,
) {
    val chat = row.chat
    Card(
        modifier = Modifier
            .fillMaxWidth()
            .combinedClickable(
                onClick = onClick,
                onLongClick = onLongClick,
            ),
        colors = CardDefaults.cardColors(
            containerColor = if (chat.unreadCount > 0) {
                MaterialTheme.colorScheme.secondaryContainer
            } else {
                MaterialTheme.colorScheme.surface
            },
        ),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 14.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Box(
                modifier = Modifier
                    .size(42.dp),
                contentAlignment = Alignment.Center,
            ) {
                Surface(
                    modifier = Modifier.size(42.dp),
                    shape = CircleShape,
                    color = MaterialTheme.colorScheme.primaryContainer,
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Text(
                            text = chat.displayTitle().take(1).uppercase(),
                            style = MaterialTheme.typography.titleMedium,
                            color = MaterialTheme.colorScheme.onPrimaryContainer,
                        )
                    }
                }
            }
            Spacer(Modifier.width(12.dp))
            Column(modifier = Modifier.weight(1f)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    if (row.isPinned) {
                        Icon(
                            imageVector = Icons.Default.Star,
                            contentDescription = null,
                            modifier = Modifier.size(15.dp),
                            tint = MaterialTheme.colorScheme.primary,
                        )
                        Spacer(Modifier.width(4.dp))
                    }
                    Text(
                        text = chat.displayTitle(),
                        style = MaterialTheme.typography.titleMedium,
                        fontWeight = if (chat.unreadCount > 0) FontWeight.Bold else FontWeight.Medium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                Text(
                    text = chatPreview(chat, myUserId, tasks),
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Spacer(Modifier.width(8.dp))
            Column(horizontalAlignment = Alignment.End) {
                Text(
                    text = formatChatTime(chat.lastMessageAt ?: chat.updatedAt),
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Row(verticalAlignment = Alignment.CenterVertically) {
                    if (chat.unreadCount > 0) {
                        Badge {
                            Text(
                                if (chat.unreadCount > 99) "99+" else chat.unreadCount.toString(),
                            )
                        }
                    }
                    IconButton(
                        onClick = onPinClick,
                        modifier = Modifier.size(30.dp),
                    ) {
                        Icon(
                            imageVector = Icons.Default.Star,
                            contentDescription = stringResource(
                                if (row.isPinned) R.string.chat_unpin else R.string.chat_pin,
                            ),
                            modifier = Modifier.size(16.dp),
                            tint = if (row.isPinned) {
                                MaterialTheme.colorScheme.primary
                            } else {
                                MaterialTheme.colorScheme.onSurfaceVariant
                            },
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun EmptyChatsCard(onShowNewChat: () -> Unit) {
    Card(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(
                text = stringResource(R.string.chats_empty_title),
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = stringResource(R.string.chats_empty_text),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            TextButton(onClick = onShowNewChat) {
                Text(stringResource(R.string.chats_new_direct))
            }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class, ExperimentalFoundationApi::class)
@Composable
private fun NewChatDialog(
    state: AppUiState,
    canCreateTask: Boolean,
    onDismiss: () -> Unit,
    onSelectUser: (String) -> Unit,
    onCreateGroup: (String, List<String>) -> Unit,
    onCreateTaskForUser: (String, String) -> Unit,
) {
    var groupMode by rememberSaveable { mutableStateOf(false) }
    var groupTitle by rememberSaveable { mutableStateOf("") }
    val groupMembers = remember { mutableStateListOf<String>() }

    AlertDialog(
        onDismissRequest = {
            if (!state.newChatBusy) onDismiss()
        },
        title = { Text(stringResource(R.string.new_chat_title)) },
        text = {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(max = 460.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                TabRow(selectedTabIndex = if (groupMode) 1 else 0) {
                    Tab(
                        selected = !groupMode,
                        onClick = { groupMode = false },
                        text = { Text(stringResource(R.string.new_chat_tab_direct)) },
                    )
                    Tab(
                        selected = groupMode,
                        onClick = { groupMode = true },
                        text = { Text(stringResource(R.string.new_chat_tab_group)) },
                    )
                }

                if (groupMode) {
                    OutlinedTextField(
                        value = groupTitle,
                        onValueChange = { groupTitle = it },
                        label = { Text(stringResource(R.string.new_chat_group_title)) },
                        singleLine = true,
                        enabled = !state.newChatBusy,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    Text(
                        text = stringResource(R.string.new_chat_group_hint),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                } else if (canCreateTask) {
                    Text(
                        text = stringResource(
                            if (state.taskDialogOpening) {
                                R.string.task_opening_chat
                            } else {
                                R.string.task_participants_hint
                            },
                        ),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }

                if (state.newChatBusy) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.Center,
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        CircularProgressIndicator(modifier = Modifier.size(22.dp), strokeWidth = 2.dp)
                        Spacer(Modifier.width(12.dp))
                        Text(stringResource(R.string.new_chat_loading))
                    }
                }
                state.newChatError?.let { error ->
                    Text(
                        text = error,
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                if (!state.newChatBusy &&
                    state.newChatError == null &&
                    state.newChatUsers.isEmpty()
                ) {
                    Text(
                        text = stringResource(R.string.new_chat_empty),
                        style = MaterialTheme.typography.bodyMedium,
                    )
                }
                LazyColumn(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    items(state.newChatUsers, key = { it.id }) { user ->
                        val checked = groupMembers.contains(user.id)
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(vertical = 6.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            if (groupMode) {
                                Checkbox(
                                    checked = checked,
                                    onCheckedChange = { isChecked ->
                                        if (isChecked) {
                                            if (!groupMembers.contains(user.id)) {
                                                groupMembers.add(user.id)
                                            }
                                        } else {
                                            groupMembers.remove(user.id)
                                        }
                                    },
                                    enabled = !state.newChatBusy,
                                )
                                Spacer(Modifier.width(8.dp))
                            }
                            Column(
                                modifier = Modifier
                                    .weight(1f)
                                    .combinedClickable(
                                        onClick = {
                                            if (groupMode) {
                                                if (checked) {
                                                    groupMembers.remove(user.id)
                                                } else {
                                                    groupMembers.add(user.id)
                                                }
                                            } else {
                                                onSelectUser(user.id)
                                            }
                                        },
                                        onLongClick = {
                                            if (!groupMode && canCreateTask) {
                                                onCreateTaskForUser(user.id, user.displayName)
                                            }
                                        },
                                    ),
                            ) {
                                Text(
                                    text = user.displayName,
                                    style = MaterialTheme.typography.bodyLarge,
                                    fontWeight = FontWeight.Medium,
                                )
                                if (user.username.isNotBlank()) {
                                    Text(
                                        text = "@${user.username}",
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    )
                                }
                            }
                        }
                        HorizontalDivider(modifier = Modifier.padding(top = 4.dp))
                    }
                }
            }
        },
        confirmButton = {
            if (groupMode) {
                TextButton(
                    onClick = { onCreateGroup(groupTitle.trim(), groupMembers.toList()) },
                    enabled = !state.newChatBusy &&
                        groupTitle.isNotBlank() &&
                        groupMembers.isNotEmpty(),
                ) {
                    Text(stringResource(R.string.new_chat_group_create))
                }
            } else {
                TextButton(onClick = onDismiss, enabled = !state.newChatBusy) {
                    Text(stringResource(R.string.cancel))
                }
            }
        },
        dismissButton = {
            if (groupMode) {
                TextButton(onClick = onDismiss, enabled = !state.newChatBusy) {
                    Text(stringResource(R.string.cancel))
                }
            }
        },
    )
}

private fun chatPreview(
    chat: com.lanchat.android.data.db.ChatEntity,
    myUserId: String,
    tasks: List<TaskEntity>,
): String {
    val task = chat.lastMessageTaskId?.let { id -> tasks.firstOrNull { it.id == id } }
    val text = when {
        chat.lastMessageId == null -> ""
        chat.lastMessageDeleted -> "Сообщение удалено"
        task != null -> "Задание: ${task.title}"
        chat.lastMessageTaskId != null -> "Задание"
        chat.lastMessageText.isNullOrBlank() -> "Вложение"
        else -> chat.lastMessageText
    }
    if (text.isEmpty()) return "Нет сообщений"
    val prefix = if (chat.lastMessageSenderId == myUserId) "Вы: " else ""
    return prefix + text
}

private fun formatChatTime(epochMillis: Long): String {
    if (epochMillis <= 0) return ""
    val zone = ZoneId.systemDefault()
    val date = Instant.ofEpochMilli(epochMillis).atZone(zone).toLocalDate()
    val today = LocalDate.now(zone)
    return when {
        date == today -> DateTimeFormatter.ofPattern("HH:mm").format(
            Instant.ofEpochMilli(epochMillis).atZone(zone),
        )
        date.year == today.year -> DateTimeFormatter.ofPattern("dd.MM").format(date)
        else -> DateTimeFormatter.ofPattern("dd.MM.yy").format(date)
    }
}

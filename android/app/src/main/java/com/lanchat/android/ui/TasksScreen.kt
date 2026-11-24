package com.lanchat.android.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.lanchat.android.AppUiState
import com.lanchat.android.R
import com.lanchat.android.data.ProtocolJson
import com.lanchat.android.data.TaskPermissions
import com.lanchat.android.data.TaskPriority
import com.lanchat.android.data.TaskRoleFilter
import com.lanchat.android.data.TaskStatus

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TasksScreen(
    state: AppUiState,
    onRefresh: () -> Unit,
    onSelectChats: () -> Unit,
    onSelectTasks: () -> Unit,
    onRoleFilter: (TaskRoleFilter) -> Unit,
    onStatusFilter: (String?) -> Unit,
    onPriorityFilter: (String?) -> Unit,
    onToggleOverdue: () -> Unit,
    onClearFilters: () -> Unit,
    onOpenTask: (String) -> Unit,
) {
    val userId = state.session?.userId.orEmpty()
    val role = state.session?.role.orEmpty()
    val filters = state.taskFilters
    val visible = state.tasks.filter { filters.matches(it, userId) }
    val newTasksCount = state.tasks.count {
        it.assigneeId == userId && it.status == TaskStatus.NEW
    }
    val userNames = remember(state.chats, state.session) {
        buildMap {
            state.session?.let { put(it.userId, it.displayName) }
            for (row in state.chats) {
                for (member in ProtocolJson.membersFromJson(row.chat.membersJson)) {
                    if (member.userId.isNotBlank()) put(member.userId, member.displayName)
                }
            }
        }
    }
    val employeeFallback = stringResource(R.string.task_employee_fallback)
    fun nameOf(id: String): String = userNames[id] ?: employeeFallback

    Scaffold(
        topBar = {
            TopAppBar(
                title = {
                    Column {
                        Text(
                            text = stringResource(R.string.tasks_title),
                            fontWeight = FontWeight.SemiBold,
                        )
                        Text(
                            text = when (filters.role) {
                                TaskRoleFilter.ASSIGNEE -> stringResource(R.string.tasks_role_mine)
                                TaskRoleFilter.CREATOR ->
                                    stringResource(R.string.tasks_role_created)
                                TaskRoleFilter.ALL -> stringResource(R.string.tasks_role_all)
                            },
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                },
                actions = {
                    if (state.tasksLoading) {
                        CircularProgressIndicator(
                            modifier = Modifier
                                .padding(horizontal = 12.dp)
                                .size(20.dp),
                            strokeWidth = 2.dp,
                        )
                    }
                    IconButton(onClick = onRefresh, enabled = !state.tasksLoading) {
                        Icon(
                            Icons.Default.Refresh,
                            contentDescription = stringResource(R.string.tasks_refresh),
                        )
                    }
                },
            )
        },
        bottomBar = {
            MainNavigationBar(
                selected = state.mainTab,
                newTasksCount = newTasksCount,
                onSelectChats = onSelectChats,
                onSelectTasks = onSelectTasks,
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
            item { NetworkStatusRow(available = state.onLan) }
            if (!state.onLan) {
                item { InfoBanner(stringResource(R.string.tasks_offline)) }
            }
            state.tasksError?.let { error ->
                item { ErrorBanner(error) }
            }
            state.taskActionError?.let { error ->
                item { ErrorBanner(error) }
            }
            state.statusMessage?.let { message ->
                item { InfoBanner(message) }
            }

            item {
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    FilterChip(
                        selected = filters.role == TaskRoleFilter.ASSIGNEE,
                        onClick = { onRoleFilter(TaskRoleFilter.ASSIGNEE) },
                        label = { Text(stringResource(R.string.tasks_role_mine)) },
                    )
                    if (TaskPermissions.canViewCreated(role)) {
                        FilterChip(
                            selected = filters.role == TaskRoleFilter.CREATOR,
                            onClick = { onRoleFilter(TaskRoleFilter.CREATOR) },
                            label = { Text(stringResource(R.string.tasks_role_created)) },
                        )
                    }
                    if (TaskPermissions.canViewAll(role)) {
                        FilterChip(
                            selected = filters.role == TaskRoleFilter.ALL,
                            onClick = { onRoleFilter(TaskRoleFilter.ALL) },
                            label = { Text(stringResource(R.string.tasks_role_all)) },
                        )
                    }
                }
            }

            item {
                LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    item {
                        FilterChip(
                            selected = filters.status == null,
                            onClick = { onStatusFilter(null) },
                            label = { Text(stringResource(R.string.tasks_filter_any)) },
                        )
                    }
                    items(TaskStatus.all) { status ->
                        FilterChip(
                            selected = filters.status == status,
                            onClick = { onStatusFilter(status) },
                            label = { Text(taskStatusLabel(status)) },
                        )
                    }
                }
            }

            item {
                LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    item {
                        FilterChip(
                            selected = filters.priority == null,
                            onClick = { onPriorityFilter(null) },
                            label = { Text(stringResource(R.string.tasks_filter_any)) },
                        )
                    }
                    items(TaskPriority.all) { priority ->
                        FilterChip(
                            selected = filters.priority == priority,
                            onClick = { onPriorityFilter(priority) },
                            label = { Text(taskPriorityLabel(priority)) },
                        )
                    }
                    item {
                        FilterChip(
                            selected = filters.overdueOnly,
                            onClick = onToggleOverdue,
                            label = { Text(stringResource(R.string.task_overdue)) },
                        )
                    }
                    if (filters.hasAdvancedFilters) {
                        item {
                            FilterChip(
                                selected = false,
                                onClick = onClearFilters,
                                label = { Text(stringResource(R.string.tasks_filter_clear)) },
                            )
                        }
                    }
                }
            }

            if (state.tasksLoading && visible.isEmpty()) {
                item {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(24.dp),
                        horizontalArrangement = Arrangement.Center,
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        CircularProgressIndicator(
                            modifier = Modifier.size(22.dp),
                            strokeWidth = 2.dp,
                        )
                        Spacer(Modifier.width(12.dp))
                        Text(stringResource(R.string.tasks_loading))
                    }
                }
            } else if (visible.isEmpty()) {
                item {
                    Text(
                        text = when {
                            filters.hasAdvancedFilters ->
                                stringResource(R.string.tasks_empty_filtered)
                            filters.role == TaskRoleFilter.CREATOR ->
                                stringResource(R.string.tasks_empty_created)
                            filters.role == TaskRoleFilter.ALL ->
                                stringResource(R.string.tasks_empty_all)
                            else -> stringResource(R.string.tasks_empty_mine)
                        },
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(16.dp),
                    )
                }
            } else {
                items(visible, key = { it.id }) { task ->
                    TaskCard(
                        task = task,
                        assigneeName = nameOf(task.assigneeId),
                        creatorName = nameOf(task.creatorId),
                        onClick = { onOpenTask(task.id) },
                    )
                }
            }

            item { Spacer(Modifier.size(16.dp)) }
        }
    }
}

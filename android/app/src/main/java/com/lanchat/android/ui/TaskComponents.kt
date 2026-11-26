package com.lanchat.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Badge
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DatePicker
import androidx.compose.material3.DatePickerDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberDatePickerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.lanchat.android.R
import com.lanchat.android.TaskDialogUi
import com.lanchat.android.data.TaskDates
import com.lanchat.android.data.TaskPermissions
import com.lanchat.android.data.TaskPriority
import com.lanchat.android.data.TaskStatus
import com.lanchat.android.data.db.TaskEntity
import com.lanchat.android.data.db.TaskEventEntity
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.ZoneOffset
import java.time.format.DateTimeFormatter

data class TaskPalette(
    val container: Color,
    val accent: Color,
    val onContainer: Color,
)

fun taskPalette(priority: String): TaskPalette = when (priority) {
    TaskPriority.URGENT -> TaskPalette(
        container = Color(0xFFFFEBEE),
        accent = Color(0xFFC62828),
        onContainer = Color(0xFF7F0000),
    )
    TaskPriority.DEADLINE -> TaskPalette(
        container = Color(0xFFFFF8E1),
        accent = Color(0xFFF9A825),
        onContainer = Color(0xFF5D4037),
    )
    else -> TaskPalette(
        container = Color(0xFFECEFF1),
        accent = Color(0xFF78909C),
        onContainer = Color(0xFF263238),
    )
}

/** Отменённая карточка серая, даже если приоритет был urgent/deadline. */
fun taskPalette(task: TaskEntity): TaskPalette =
    if (task.status == TaskStatus.CANCELLED) {
        TaskPalette(
            container = Color(0xFFF5F5F5),
            accent = Color(0xFF9E9E9E),
            onContainer = Color(0xFF424242),
        )
    } else {
        taskPalette(task.priority)
    }

@Composable
fun taskPriorityLabel(priority: String): String = stringResource(
    when (priority) {
        TaskPriority.URGENT -> R.string.task_priority_urgent
        TaskPriority.DEADLINE -> R.string.task_priority_deadline
        else -> R.string.task_priority_normal
    },
)

@Composable
fun taskStatusLabel(status: String): String = stringResource(
    when (status) {
        TaskStatus.IN_PROGRESS -> R.string.task_status_in_progress
        TaskStatus.DONE -> R.string.task_status_done
        TaskStatus.CANCELLED -> R.string.task_status_cancelled
        else -> R.string.task_status_new
    },
)

@Composable
fun taskEventLabel(type: String): String = stringResource(
    when (type) {
        "created" -> R.string.task_event_created
        "updated" -> R.string.task_event_updated
        "status_changed" -> R.string.task_event_status
        "cancelled" -> R.string.task_event_cancelled
        "reopened" -> R.string.task_event_reopened
        "assigned" -> R.string.task_event_assigned
        "reassigned" -> R.string.task_event_reassigned
        else -> R.string.task_event_updated
    },
)

@Composable
fun taskDueLabel(task: TaskEntity): String? {
    if (task.priority == TaskPriority.URGENT) return stringResource(R.string.task_priority_urgent)
    val due = task.dueDate ?: return null
    return stringResource(R.string.task_due_label, TaskDates.formatDueDate(due))
}

/**
 * Карточка задания для списка и сообщения kind=task. Цвет — приоритет,
 * но всегда есть текстовая метка (не только цвет). Просрочка — красный бейдж
 * и рамка; срочность остаётся красной заливкой.
 */
@Composable
fun TaskCard(
    task: TaskEntity,
    assigneeName: String,
    creatorName: String? = null,
    compact: Boolean = false,
    onClick: (() -> Unit)? = null,
) {
    val palette = taskPalette(task)
    val overdue = task.isOverdueNow()
    Card(
        modifier = Modifier.fillMaxWidth(),
        onClick = { onClick?.invoke() },
        colors = CardDefaults.cardColors(containerColor = palette.container),
        border = if (overdue) BorderStroke(1.5.dp, Color(0xFFC62828)) else null,
    ) {
        Row(modifier = Modifier.fillMaxWidth()) {
            Box(
                modifier = Modifier
                    .width(5.dp)
                    .heightIn(min = 64.dp)
                    .background(palette.accent),
            )
            Column(
                modifier = Modifier
                    .weight(1f)
                    .padding(horizontal = 12.dp, vertical = if (compact) 8.dp else 10.dp),
                verticalArrangement = Arrangement.spacedBy(3.dp),
            ) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        text = taskPriorityLabel(task.priority),
                        style = MaterialTheme.typography.labelSmall,
                        fontWeight = FontWeight.Bold,
                        color = palette.onContainer,
                    )
                    Spacer(Modifier.width(8.dp))
                    Text(
                        text = taskStatusLabel(task.status),
                        style = MaterialTheme.typography.labelSmall,
                        color = palette.onContainer.copy(alpha = 0.85f),
                    )
                    if (overdue) {
                        Spacer(Modifier.width(8.dp))
                        Badge(containerColor = Color(0xFFC62828)) {
                            Text(stringResource(R.string.task_overdue))
                        }
                    }
                }
                Text(
                    text = task.title,
                    style = if (compact) {
                        MaterialTheme.typography.bodyMedium
                    } else {
                        MaterialTheme.typography.titleMedium
                    },
                    fontWeight = FontWeight.SemiBold,
                    color = palette.onContainer,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                    textDecoration = if (task.status == TaskStatus.CANCELLED) {
                        TextDecoration.LineThrough
                    } else {
                        TextDecoration.None
                    },
                )
                Text(
                    text = stringResource(R.string.task_assignee_label, assigneeName),
                    style = MaterialTheme.typography.bodySmall,
                    color = palette.onContainer,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                val due = taskDueLabel(task)
                if (due != null) {
                    Text(
                        text = due,
                        style = MaterialTheme.typography.labelSmall,
                        color = if (task.priority == TaskPriority.URGENT || overdue) {
                            Color(0xFFB71C1C)
                        } else {
                            palette.onContainer
                        },
                    )
                }
                if (!compact && creatorName != null && creatorName.isNotBlank()) {
                    Text(
                        text = stringResource(R.string.task_creator_label, creatorName),
                        style = MaterialTheme.typography.labelSmall,
                        color = palette.onContainer.copy(alpha = 0.75f),
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TaskDialog(
    dialog: TaskDialogUi,
    onTitleChange: (String) -> Unit,
    onDescriptionChange: (String) -> Unit,
    onPriorityChange: (String) -> Unit,
    onDueDateChange: (String?) -> Unit,
    onSubmit: () -> Unit,
    onDismiss: () -> Unit,
) {
    var showDatePicker by remember { mutableStateOf(false) }
    val title = stringResource(
        if (dialog.mode == com.lanchat.android.TaskDialogMode.Edit) {
            R.string.task_dialog_edit_title
        } else {
            R.string.task_dialog_create_title
        },
    )

    AlertDialog(
        onDismissRequest = { if (!dialog.saving) onDismiss() },
        title = { Text(title) },
        text = {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(max = 520.dp)
                    .verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                Text(
                    text = stringResource(R.string.task_assignee_label, dialog.assigneeName),
                    style = MaterialTheme.typography.bodyMedium,
                    fontWeight = FontWeight.SemiBold,
                )
                Text(
                    text = stringResource(R.string.task_assignee_readonly),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                dialog.chatTitle?.let { chat ->
                    Text(
                        text = stringResource(R.string.task_chat_label, chat),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                dialog.sourceText?.let { source ->
                    Surface(
                        tonalElevation = 1.dp,
                        shape = RoundedCornerShape(8.dp),
                    ) {
                        Column(modifier = Modifier.padding(8.dp)) {
                            Text(
                                text = stringResource(R.string.task_source_label),
                                style = MaterialTheme.typography.labelSmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                            Text(
                                text = source,
                                style = MaterialTheme.typography.bodySmall,
                                maxLines = 3,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }
                }
                OutlinedTextField(
                    value = dialog.title,
                    onValueChange = onTitleChange,
                    modifier = Modifier.fillMaxWidth(),
                    label = { Text(stringResource(R.string.task_field_title)) },
                    singleLine = true,
                    enabled = !dialog.saving,
                )
                OutlinedTextField(
                    value = dialog.description,
                    onValueChange = onDescriptionChange,
                    modifier = Modifier.fillMaxWidth(),
                    label = { Text(stringResource(R.string.task_field_description)) },
                    minLines = 2,
                    maxLines = 4,
                    enabled = !dialog.saving,
                )
                Text(
                    text = stringResource(R.string.task_field_priority),
                    style = MaterialTheme.typography.labelLarge,
                )
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    for (priority in TaskPriority.all) {
                        FilterChip(
                            selected = dialog.priority == priority,
                            onClick = { onPriorityChange(priority) },
                            label = { Text(taskPriorityLabel(priority)) },
                            enabled = !dialog.saving,
                        )
                    }
                }
                if (dialog.priority == TaskPriority.DEADLINE) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        OutlinedButton(
                            onClick = { showDatePicker = true },
                            enabled = !dialog.saving,
                        ) {
                            Text(stringResource(R.string.task_pick_date))
                        }
                        Spacer(Modifier.width(8.dp))
                        Text(
                            text = dialog.dueDate
                                ?.let { TaskDates.formatDueDate(it) }
                                ?: stringResource(R.string.task_no_due),
                            style = MaterialTheme.typography.bodyMedium,
                        )
                        if (dialog.dueDate != null) {
                            TextButton(
                                onClick = { onDueDateChange(null) },
                                enabled = !dialog.saving,
                            ) {
                                Text(stringResource(R.string.task_clear_date))
                            }
                        }
                    }
                } else {
                    Text(
                        text = stringResource(R.string.task_priority_date_blocked),
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                dialog.error?.let { error ->
                    Text(
                        text = error,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onSubmit, enabled = !dialog.saving) {
                if (dialog.saving) {
                    CircularProgressIndicator(
                        modifier = Modifier.size(18.dp),
                        strokeWidth = 2.dp,
                    )
                } else {
                    Text(
                        stringResource(
                            if (dialog.mode == com.lanchat.android.TaskDialogMode.Edit) {
                                R.string.task_submit_save
                            } else {
                                R.string.task_submit_create
                            },
                        ),
                    )
                }
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, enabled = !dialog.saving) {
                Text(stringResource(R.string.cancel))
            }
        },
    )

    if (showDatePicker) {
        val initialMillis = dialog.dueDate
            ?.let { runCatching { LocalDate.parse(it) }.getOrNull() }
            ?.atStartOfDay(ZoneOffset.UTC)
            ?.toInstant()
            ?.toEpochMilli()
        val state = rememberDatePickerState(initialSelectedDateMillis = initialMillis)
        DatePickerDialog(
            onDismissRequest = { showDatePicker = false },
            confirmButton = {
                TextButton(
                    onClick = {
                        val selected = state.selectedDateMillis
                        if (selected != null) {
                            onDueDateChange(
                                Instant.ofEpochMilli(selected)
                                    .atZone(ZoneOffset.UTC)
                                    .toLocalDate()
                                    .toString(),
                            )
                        }
                        showDatePicker = false
                    },
                ) {
                    Text(stringResource(R.string.task_submit_save))
                }
            },
            dismissButton = {
                TextButton(onClick = { showDatePicker = false }) {
                    Text(stringResource(R.string.cancel))
                }
            },
        ) {
            DatePicker(state = state)
        }
    }
}

@Composable
fun TaskDetailDialog(
    task: TaskEntity,
    events: List<TaskEventEntity>,
    assigneeName: String,
    creatorName: String?,
    chatTitle: String?,
    userId: String,
    role: String,
    actionBusy: Boolean,
    actionError: String?,
    onDismiss: () -> Unit,
    onStatus: (String) -> Unit,
    onCancel: () -> Unit,
    onReopen: () -> Unit,
    onEdit: () -> Unit,
) {
    var confirmCancel by remember(task.id, task.status) { mutableStateOf(false) }
    val palette = taskPalette(task)
    val overdue = task.isOverdueNow()
    val statusActions = TaskPermissions.statusActions(
        status = task.status,
        assigneeId = task.assigneeId,
        creatorId = task.creatorId,
        userId = userId,
        role = role,
    )
    val canCancel = TaskPermissions.canCancel(task.creatorId, task.status, userId, role)
    val canReopen = TaskPermissions.canReopen(task.creatorId, task.status, userId, role)
    val canEdit = TaskPermissions.canEdit(task.creatorId, userId, role)

    AlertDialog(
        onDismissRequest = { if (!actionBusy) onDismiss() },
        title = {
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(task.title, maxLines = 2, overflow = TextOverflow.Ellipsis)
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        text = taskPriorityLabel(task.priority),
                        style = MaterialTheme.typography.labelSmall,
                        fontWeight = FontWeight.Bold,
                        color = palette.onContainer,
                    )
                    Spacer(Modifier.width(8.dp))
                    Text(
                        text = taskStatusLabel(task.status),
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    if (overdue) {
                        Spacer(Modifier.width(8.dp))
                        Badge(containerColor = Color(0xFFC62828)) {
                            Text(stringResource(R.string.task_overdue))
                        }
                    }
                }
            }
        },
        text = {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(max = 520.dp)
                    .verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                if (!task.description.isNullOrBlank()) {
                    Text(task.description, style = MaterialTheme.typography.bodyMedium)
                }
                Text(
                    text = stringResource(R.string.task_assignee_label, assigneeName),
                    style = MaterialTheme.typography.bodySmall,
                )
                creatorName?.let {
                    Text(
                        text = stringResource(R.string.task_creator_label, it),
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                chatTitle?.let {
                    Text(
                        text = stringResource(R.string.task_chat_label, it),
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                task.dueDate?.let {
                    Text(
                        text = stringResource(
                            R.string.task_due_label,
                            TaskDates.formatDueDate(it),
                        ),
                        style = MaterialTheme.typography.bodySmall,
                        color = if (overdue) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
                    )
                }
                task.sourceMessageId?.let {
                    Text(
                        text = stringResource(R.string.task_source_label),
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }

                if (actionError != null) {
                    Text(
                        text = actionError,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                }

                if (confirmCancel) {
                    Text(
                        text = stringResource(R.string.task_cancel_confirm_text),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        TextButton(
                            onClick = {
                                confirmCancel = false
                                onCancel()
                            },
                            enabled = !actionBusy,
                        ) {
                            Text(stringResource(R.string.task_action_cancel))
                        }
                        TextButton(
                            onClick = { confirmCancel = false },
                            enabled = !actionBusy,
                        ) {
                            Text(stringResource(R.string.cancel))
                        }
                    }
                } else {
                    if (statusActions.isNotEmpty()) {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            if (statusActions.contains(TaskStatus.IN_PROGRESS)) {
                                TextButton(
                                    onClick = { onStatus(TaskStatus.IN_PROGRESS) },
                                    enabled = !actionBusy,
                                ) {
                                    Text(stringResource(R.string.task_action_take))
                                }
                            }
                            if (statusActions.contains(TaskStatus.DONE)) {
                                TextButton(
                                    onClick = { onStatus(TaskStatus.DONE) },
                                    enabled = !actionBusy,
                                ) {
                                    Text(stringResource(R.string.task_action_done))
                                }
                            }
                        }
                    }
                    if (canCancel) {
                        TextButton(
                            onClick = { confirmCancel = true },
                            enabled = !actionBusy,
                        ) {
                            Text(stringResource(R.string.task_action_cancel))
                        }
                    }
                    if (canReopen) {
                        TextButton(onClick = onReopen, enabled = !actionBusy) {
                            Text(stringResource(R.string.task_action_reopen))
                        }
                    }
                    if (canEdit) {
                        TextButton(onClick = onEdit, enabled = !actionBusy) {
                            Text(stringResource(R.string.task_action_edit))
                        }
                    }
                }

                if (actionBusy) {
                    CircularProgressIndicator(
                        modifier = Modifier.size(20.dp),
                        strokeWidth = 2.dp,
                    )
                }

                if (events.isNotEmpty()) {
                    Text(
                        text = stringResource(R.string.task_history_label),
                        style = MaterialTheme.typography.labelLarge,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                    events.takeLast(6).forEach { event ->
                        Text(
                            text = "${taskEventLabel(event.type)} · " +
                                formatTaskEventTime(event.createdAt),
                            style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss, enabled = !actionBusy) {
                Text(stringResource(R.string.task_action_close))
            }
        },
    )
}

fun formatTaskEventTime(epochMillis: Long): String {
    if (epochMillis <= 0) return ""
    return DateTimeFormatter.ofPattern("dd.MM HH:mm").format(
        Instant.ofEpochMilli(epochMillis).atZone(ZoneId.systemDefault()),
    )
}

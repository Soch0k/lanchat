package com.lanchat.android.data

import com.lanchat.android.data.db.TaskEntity
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter

/**
 * Модели заданий (protocol/openapi.yaml, components.schemas.Task).
 *
 * Отдельный файл, чтобы парсинг/merge/права можно было тестировать без сети
 * и без Compose. Даты срока — ISO `YYYY-MM-DD` (DATE, без времени).
 */
data class TaskDto(
    val id: String,
    val chatId: String,
    val sourceMessageId: String?,
    val creatorId: String,
    val assigneeId: String,
    val title: String,
    val description: String?,
    val priority: String,
    val dueDate: String?,
    val status: String,
    val createdAt: Long,
    val updatedAt: Long,
    val completedAt: Long?,
    val cancelledAt: Long?,
    val overdue: Boolean,
    val taskCardMessageId: String?,
    val lastEventSeq: Long = 0,
    val attachments: List<AttachmentDto> = emptyList(),
    val events: List<TaskEventDto> = emptyList(),
)

data class TaskEventDto(
    val id: String,
    val taskId: String,
    val actorId: String?,
    val type: String,
    val fromStatus: String?,
    val toStatus: String?,
    val payload: String,
    val createdAt: Long,
)

data class TaskPageDto(
    val items: List<TaskDto>,
    val hasMore: Boolean,
    val nextCursor: String?,
)

data class TaskCreateResponseDto(
    val task: TaskDto,
    val message: MessageDto?,
    val seq: Long,
)

/** Тело POST /tasks. В UI исполнитель read-only, поэтому assignee_id обязателен. */
data class TaskCreateRequest(
    val chatId: String,
    val sourceMessageId: String?,
    val assigneeId: String,
    val title: String,
    val description: String?,
    val priority: String,
    val dueDate: String?,
)

/** Тело PATCH /tasks/{id}: Android отправляет полный набор редактируемых полей. */
data class TaskUpdateRequest(
    val title: String,
    val description: String?,
    val priority: String,
    val dueDate: String?,
)

object TaskPriority {
    const val NORMAL = "normal"
    const val DEADLINE = "deadline"
    const val URGENT = "urgent"

    val all: List<String> = listOf(NORMAL, DEADLINE, URGENT)

    fun isKnown(value: String): Boolean = value in all

    fun requiresDueDate(value: String): Boolean = value == DEADLINE

    fun allowsDueDate(value: String): Boolean = value == DEADLINE
}

object TaskStatus {
    const val NEW = "new"
    const val IN_PROGRESS = "in_progress"
    const val DONE = "done"
    const val CANCELLED = "cancelled"

    val all: List<String> = listOf(NEW, IN_PROGRESS, DONE, CANCELLED)

    fun isActive(value: String): Boolean = value == NEW || value == IN_PROGRESS

    fun isKnown(value: String): Boolean = value in all
}

/** Ошибки клиентской валидации формы. Текст подставляет Compose из strings.xml. */
enum class TaskDraftError {
    TITLE_REQUIRED,
    TITLE_TOO_LONG,
    DESCRIPTION_TOO_LONG,
    INVALID_PRIORITY,
    DUE_REQUIRED,
    DUE_INVALID,
    DUE_PAST,
    DUE_NOT_ALLOWED,
}

object TaskDraftRules {
    const val MAX_TITLE_LENGTH = 200
    const val MAX_DESCRIPTION_LENGTH = 10_000

    /**
     * «Срочно» и «Обычное» всегда очищают дату; «К сроку» оставляет выбранную.
     * Возвращает due_date, который должен остаться в форме.
     */
    fun dueDateAfterPriorityChange(priority: String, currentDueDate: String?): String? =
        if (priority == TaskPriority.DEADLINE) currentDueDate else null

    fun validate(
        title: String,
        description: String,
        priority: String,
        dueDate: String?,
        today: String = TaskDates.todayIso(),
    ): TaskDraftError? {
        val cleanTitle = title.trim()
        if (cleanTitle.isEmpty()) return TaskDraftError.TITLE_REQUIRED
        if (cleanTitle.length > MAX_TITLE_LENGTH) return TaskDraftError.TITLE_TOO_LONG
        if (description.length > MAX_DESCRIPTION_LENGTH) {
            return TaskDraftError.DESCRIPTION_TOO_LONG
        }
        if (!TaskPriority.isKnown(priority)) return TaskDraftError.INVALID_PRIORITY
        if (TaskPriority.requiresDueDate(priority)) {
            if (dueDate.isNullOrBlank()) return TaskDraftError.DUE_REQUIRED
            if (!TaskDates.isValid(dueDate)) return TaskDraftError.DUE_INVALID
            if (TaskDates.isPast(dueDate, today)) return TaskDraftError.DUE_PAST
        } else if (!dueDate.isNullOrBlank()) {
            return TaskDraftError.DUE_NOT_ALLOWED
        }
        return null
    }
}

object TaskDates {
    fun todayIso(zone: ZoneId = ZoneId.systemDefault()): String =
        LocalDate.now(zone).toString()

    fun isValid(value: String?): Boolean {
        if (value.isNullOrBlank()) return false
        return runCatching { LocalDate.parse(value) }.isSuccess
    }

    fun isPast(value: String, today: String = todayIso()): Boolean {
        val due = runCatching { LocalDate.parse(value) }.getOrNull() ?: return false
        val base = runCatching { LocalDate.parse(today) }.getOrNull() ?: return false
        return due.isBefore(base)
    }

    fun isOverdue(
        dueDate: String?,
        status: String,
        today: String = todayIso(),
    ): Boolean = dueDate != null && TaskStatus.isActive(status) && isPast(dueDate, today)

    /** «Сегодня»/«Завтра»/«25.11.2026» — дата включительно. */
    fun formatDueDate(value: String, today: String = todayIso()): String {
        val due = runCatching { LocalDate.parse(value) }.getOrNull() ?: return value
        val base = runCatching { LocalDate.parse(today) }.getOrNull()
        if (base != null) {
            when (due) {
                base -> return "Сегодня"
                base.plusDays(1) -> return "Завтра"
            }
        }
        return DateTimeFormatter.ofPattern("dd.MM.yyyy").format(due)
    }
}

/**
 * Права Android-UI повторяют сервер (docs/04-tasks.md §2):
 *  - create/edit/cancel/reopen — manager (созданное им) или admin;
 *  - статус — исполнитель, admin или manager-создатель;
 *  - «Все» — только admin.
 */
object TaskPermissions {
    fun canCreate(role: String): Boolean = role == ROLE_MANAGER || role == ROLE_ADMIN

    fun canViewCreated(role: String): Boolean = canCreate(role)

    fun canViewAll(role: String): Boolean = role == ROLE_ADMIN

    fun canEdit(creatorId: String, userId: String, role: String): Boolean =
        role == ROLE_ADMIN || (role == ROLE_MANAGER && creatorId == userId)

    fun canCancel(
        creatorId: String,
        status: String,
        userId: String,
        role: String,
    ): Boolean = (role == ROLE_ADMIN ||
        (role == ROLE_MANAGER && creatorId == userId)) &&
        status != TaskStatus.DONE &&
        status != TaskStatus.CANCELLED

    fun canReopen(creatorId: String, status: String, userId: String, role: String): Boolean =
        status == TaskStatus.DONE && canEdit(creatorId, userId, role)

    fun canChangeStatus(assigneeId: String, creatorId: String, userId: String, role: String): Boolean =
        role == ROLE_ADMIN ||
            assigneeId == userId ||
            (role == ROLE_MANAGER && creatorId == userId)

    /** Допустимые кнопки статуса для текущего состояния (сервер проверит ещё раз). */
    fun statusActions(
        status: String,
        assigneeId: String,
        creatorId: String,
        userId: String,
        role: String,
    ): List<String> {
        if (!canChangeStatus(assigneeId, creatorId, userId, role)) return emptyList()
        return when (status) {
            TaskStatus.NEW -> listOf(TaskStatus.IN_PROGRESS, TaskStatus.DONE)
            TaskStatus.IN_PROGRESS -> listOf(TaskStatus.DONE)
            else -> emptyList()
        }
    }

    fun canCreateFromChat(type: String): Boolean = type != "saved"

    const val ROLE_ADMIN = "admin"
    const val ROLE_MANAGER = "manager"
    const val ROLE_EMPLOYEE = "employee"
}

enum class TaskRoleFilter(val wire: String) {
    ASSIGNEE("assignee"),
    CREATOR("creator"),
    ALL("all"),
}

/** Локальные фильтры списка; серверные фильтры дублируют их в API. */
data class TaskListFilters(
    val role: TaskRoleFilter = TaskRoleFilter.ASSIGNEE,
    val status: String? = null,
    val priority: String? = null,
    val overdueOnly: Boolean = false,
) {
    fun matches(task: TaskEntity, userId: String, today: String = TaskDates.todayIso()): Boolean {
        val roleMatches = when (role) {
            TaskRoleFilter.ASSIGNEE -> task.assigneeId == userId
            TaskRoleFilter.CREATOR -> task.creatorId == userId
            TaskRoleFilter.ALL -> true
        }
        if (!roleMatches) return false
        if (status != null && task.status != status) return false
        if (priority != null && task.priority != priority) return false
        if (overdueOnly && !TaskDates.isOverdue(task.dueDate, task.status, today)) return false
        return true
    }

    val hasAdvancedFilters: Boolean
        get() = status != null || priority != null || overdueOnly
}

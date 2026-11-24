package com.lanchat.android.data

import com.lanchat.android.data.db.TaskEntity
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TaskRulesTest {

    // ---------------------------------------------------------------------
    // Приоритет/срок
    // ---------------------------------------------------------------------

    @Test
    fun urgentAndNormalClearDueDateAndDeadlineKeepsIt() {
        assertEquals(
            null,
            TaskDraftRules.dueDateAfterPriorityChange(TaskPriority.URGENT, "2026-11-30"),
        )
        assertEquals(
            null,
            TaskDraftRules.dueDateAfterPriorityChange(TaskPriority.NORMAL, "2026-11-30"),
        )
        assertEquals(
            "2026-11-30",
            TaskDraftRules.dueDateAfterPriorityChange(TaskPriority.DEADLINE, "2026-11-30"),
        )
    }

    @Test
    fun validationEnforcesPriorityDateRules() {
        val today = "2026-11-24"
        assertNull(TaskDraftRules.validate("Задача", "", TaskPriority.NORMAL, null, today))
        assertEquals(
            TaskDraftError.DUE_NOT_ALLOWED,
            TaskDraftRules.validate("Задача", "", TaskPriority.NORMAL, "2026-11-30", today),
        )
        assertEquals(
            TaskDraftError.DUE_NOT_ALLOWED,
            TaskDraftRules.validate("Задача", "", TaskPriority.URGENT, "2026-11-30", today),
        )
        assertEquals(
            TaskDraftError.DUE_REQUIRED,
            TaskDraftRules.validate("Задача", "", TaskPriority.DEADLINE, null, today),
        )
        assertEquals(
            TaskDraftError.DUE_PAST,
            TaskDraftRules.validate("Задача", "", TaskPriority.DEADLINE, "2026-11-23", today),
        )
        assertNull(
            TaskDraftRules.validate("Задача", "", TaskPriority.DEADLINE, "2026-11-24", today),
        )
    }

    @Test
    fun validationChecksTitleAndDescriptionLimits() {
        val today = "2026-11-24"
        assertEquals(
            TaskDraftError.TITLE_REQUIRED,
            TaskDraftRules.validate("   ", "", TaskPriority.NORMAL, null, today),
        )
        assertEquals(
            TaskDraftError.TITLE_TOO_LONG,
            TaskDraftRules.validate("x".repeat(201), "", TaskPriority.NORMAL, null, today),
        )
        assertEquals(
            TaskDraftError.DESCRIPTION_TOO_LONG,
            TaskDraftRules.validate(
                "Задача",
                "x".repeat(10_001),
                TaskPriority.NORMAL,
                null,
                today,
            ),
        )
    }

    @Test
    fun overdueIsOnlyForActiveTasksAndPastDueDate() {
        val today = "2026-11-24"
        assertTrue(TaskDates.isOverdue("2026-11-23", TaskStatus.NEW, today))
        assertTrue(TaskDates.isOverdue("2026-11-23", TaskStatus.IN_PROGRESS, today))
        assertFalse(TaskDates.isOverdue("2026-11-23", TaskStatus.DONE, today))
        assertFalse(TaskDates.isOverdue("2026-11-23", TaskStatus.CANCELLED, today))
        assertFalse(TaskDates.isOverdue("2026-11-24", TaskStatus.NEW, today))
        assertFalse(TaskDates.isOverdue(null, TaskStatus.NEW, today))
    }

    @Test
    fun formatsDueDateWithTodayAndTomorrow() {
        assertEquals("Сегодня", TaskDates.formatDueDate("2026-11-24", "2026-11-24"))
        assertEquals("Завтра", TaskDates.formatDueDate("2026-11-25", "2026-11-24"))
        assertEquals("30.11.2026", TaskDates.formatDueDate("2026-11-30", "2026-11-24"))
    }

    // ---------------------------------------------------------------------
    // Права
    // ---------------------------------------------------------------------

    @Test
    fun onlyManagerAndAdminCanCreateAndSeeCreatedOrAll() {
        assertFalse(TaskPermissions.canCreate(TaskPermissions.ROLE_EMPLOYEE))
        assertFalse(TaskPermissions.canViewCreated(TaskPermissions.ROLE_EMPLOYEE))
        assertFalse(TaskPermissions.canViewAll(TaskPermissions.ROLE_EMPLOYEE))
        assertTrue(TaskPermissions.canCreate(TaskPermissions.ROLE_MANAGER))
        assertTrue(TaskPermissions.canViewCreated(TaskPermissions.ROLE_MANAGER))
        assertFalse(TaskPermissions.canViewAll(TaskPermissions.ROLE_MANAGER))
        assertTrue(TaskPermissions.canCreate(TaskPermissions.ROLE_ADMIN))
        assertTrue(TaskPermissions.canViewCreated(TaskPermissions.ROLE_ADMIN))
        assertTrue(TaskPermissions.canViewAll(TaskPermissions.ROLE_ADMIN))
        assertFalse(TaskPermissions.canCreateFromChat("saved"))
        assertTrue(TaskPermissions.canCreateFromChat("direct"))
    }

    @Test
    fun managerManagesOnlyOwnTasksAndAdminAny() {
        val manager = TaskPermissions.ROLE_MANAGER
        val admin = TaskPermissions.ROLE_ADMIN
        val employee = TaskPermissions.ROLE_EMPLOYEE

        assertTrue(TaskPermissions.canEdit("manager", "manager", manager))
        assertFalse(TaskPermissions.canEdit("other-manager", "manager", manager))
        assertTrue(TaskPermissions.canEdit("other-manager", "admin", admin))
        assertFalse(TaskPermissions.canEdit("manager", "employee", employee))

        assertTrue(TaskPermissions.canCancel("manager", TaskStatus.NEW, "manager", manager))
        assertTrue(TaskPermissions.canCancel("manager", TaskStatus.IN_PROGRESS, "admin", admin))
        assertFalse(TaskPermissions.canCancel("other", TaskStatus.NEW, "manager", manager))
        assertFalse(TaskPermissions.canCancel("manager", TaskStatus.DONE, "manager", manager))
        assertFalse(
            TaskPermissions.canCancel("manager", TaskStatus.CANCELLED, "manager", manager),
        )
        assertFalse(TaskPermissions.canCancel("manager", TaskStatus.NEW, "employee", employee))

        assertTrue(TaskPermissions.canReopen("manager", TaskStatus.DONE, "manager", manager))
        assertFalse(
            TaskPermissions.canReopen("manager", TaskStatus.CANCELLED, "manager", manager),
        )
        assertFalse(TaskPermissions.canReopen("manager", TaskStatus.DONE, "other", manager))
        assertTrue(TaskPermissions.canReopen("x", TaskStatus.DONE, "admin", admin))
    }

    @Test
    fun assigneeCreatorManagerAndAdminCanChangeStatus() {
        val employee = TaskPermissions.ROLE_EMPLOYEE
        val manager = TaskPermissions.ROLE_MANAGER
        val admin = TaskPermissions.ROLE_ADMIN

        assertTrue(TaskPermissions.canChangeStatus("dev", "m", "dev", employee))
        assertFalse(TaskPermissions.canChangeStatus("dev", "m", "other", employee))
        assertTrue(TaskPermissions.canChangeStatus("dev", "m", "m", manager))
        assertFalse(TaskPermissions.canChangeStatus("dev", "other", "m", manager))
        assertTrue(TaskPermissions.canChangeStatus("dev", "m", "admin", admin))

        assertEquals(
            listOf(TaskStatus.IN_PROGRESS, TaskStatus.DONE),
            TaskPermissions.statusActions(
                TaskStatus.NEW,
                assigneeId = "dev",
                creatorId = "m",
                userId = "dev",
                role = employee,
            ),
        )
        assertEquals(
            listOf(TaskStatus.DONE),
            TaskPermissions.statusActions(
                TaskStatus.IN_PROGRESS,
                assigneeId = "dev",
                creatorId = "m",
                userId = "dev",
                role = employee,
            ),
        )
        assertTrue(
            TaskPermissions.statusActions(
                TaskStatus.DONE,
                assigneeId = "dev",
                creatorId = "m",
                userId = "dev",
                role = employee,
            ).isEmpty(),
        )
        assertTrue(
            TaskPermissions.statusActions(
                TaskStatus.NEW,
                assigneeId = "dev",
                creatorId = "m",
                userId = "other",
                role = employee,
            ).isEmpty(),
        )
    }

    // ---------------------------------------------------------------------
    // Фильтры
    // ---------------------------------------------------------------------

    @Test
    fun filtersMatchRoleStatusPriorityAndOverdue() {
        val today = "2026-11-24"
        val task = task(
            id = "t1",
            assignee = "dev",
            creator = "manager",
            status = TaskStatus.NEW,
            priority = TaskPriority.DEADLINE,
            dueDate = "2026-11-23",
        )

        assertTrue(TaskListFilters().matches(task, "dev", today))
        assertFalse(TaskListFilters().matches(task, "manager", today))
        assertTrue(
            TaskListFilters(role = TaskRoleFilter.CREATOR).matches(task, "manager", today),
        )
        assertTrue(TaskListFilters(role = TaskRoleFilter.ALL).matches(task, "admin", today))
        assertTrue(
            TaskListFilters(status = TaskStatus.NEW).matches(task, "dev", today),
        )
        assertFalse(
            TaskListFilters(status = TaskStatus.DONE).matches(task, "dev", today),
        )
        assertTrue(
            TaskListFilters(priority = TaskPriority.DEADLINE).matches(task, "dev", today),
        )
        assertFalse(
            TaskListFilters(priority = TaskPriority.URGENT).matches(task, "dev", today),
        )
        assertTrue(TaskListFilters(overdueOnly = true).matches(task, "dev", today))
        assertFalse(
            TaskListFilters(overdueOnly = true).matches(
                task.copy(status = TaskStatus.DONE),
                "dev",
                today,
            ),
        )
        assertTrue(
            TaskListFilters(status = TaskStatus.NEW, priority = TaskPriority.DEADLINE)
                .hasAdvancedFilters,
        )
    }

    private fun task(
        id: String,
        assignee: String,
        creator: String,
        status: String,
        priority: String,
        dueDate: String?,
    ): TaskEntity = TaskEntity(
        id = id,
        chatId = "c1",
        sourceMessageId = null,
        creatorId = creator,
        assigneeId = assignee,
        title = "Задача $id",
        description = null,
        priority = priority,
        dueDate = dueDate,
        status = status,
        createdAt = 1,
        updatedAt = 1,
    )
}

package com.lanchat.android.data

import android.content.Context
import androidx.room.Room
import androidx.test.core.app.ApplicationProvider
import com.lanchat.android.data.db.ChatEntity
import com.lanchat.android.data.db.LanChatDatabase
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class TaskMergeTest {

    private lateinit var db: LanChatDatabase
    private lateinit var repository: ChatRepository
    private val me = "me"

    @Before
    fun setUp() = runBlocking {
        val context = ApplicationProvider.getApplicationContext<Context>()
        db = Room.inMemoryDatabaseBuilder(context, LanChatDatabase::class.java)
            .allowMainThreadQueries()
            .build()
        repository = ChatRepository(context, db)
        repository.ensureAccount(me)
        repository.upsertChats(listOf(chatDto()), me)
        repository.setHelloBaseline(me, "epoch-1", 100)
    }

    @After
    fun tearDown() {
        db.close()
    }

    @Test
    fun taskCreatedMergesTaskAndCardMessageWithoutUnreadForOwnAction() = runBlocking {
        repository.applyWsEvent(taskCreatedEvent(seq = 101, senderId = me), me)

        val task = repository.task("t1")!!
        assertEquals("Подготовить отчёт", task.title)
        assertEquals(TaskPriority.DEADLINE, task.priority)
        assertEquals("2026-11-30", task.dueDate)
        assertEquals(TaskStatus.NEW, task.status)
        assertEquals("manager", task.creatorId)
        assertEquals("dev", task.assigneeId)

        val card = db.dao().message("card-1")!!
        assertEquals("task", card.type)
        assertEquals("t1", card.taskId)
        assertEquals("t1", repository.chat("c1")!!.lastMessageTaskId)
        // Карточку создал сам пользователь: unread не растёт.
        assertEquals(0, repository.chat("c1")!!.unreadCount)
        assertEquals(1, repository.tasks().size)
    }

    @Test
    fun taskCreatedByOtherIncrementsUnreadAndSurvivesDuplicate() = runBlocking {
        val event = taskCreatedEvent(
            seq = 101,
            senderId = "manager",
            creatorId = "manager",
            assigneeId = me,
        )
        repository.applyWsEvent(event, me)
        val duplicate = repository.applyWsEvent(event, me)

        assertTrue(duplicate.duplicate)
        assertEquals(1, repository.tasks().size)
        assertEquals(1, db.dao().messages("c1").count { it.id == "card-1" })
        assertEquals(1, repository.chat("c1")!!.unreadCount)
        assertEquals(101, repository.syncState()!!.lastSeq)
    }

    @Test
    fun statusChangedUpdatesTaskAndIgnoresStaleEvent() = runBlocking {
        repository.applyWsEvent(taskCreatedEvent(seq = 101, senderId = "manager"), me)

        repository.applyWsEvent(
            statusEvent(
                seq = 102,
                type = EventTypes.TASK_STATUS_CHANGED,
                status = TaskStatus.IN_PROGRESS,
                previous = TaskStatus.NEW,
                at = "2026-11-23T10:00:00Z",
            ),
            me,
        )
        var task = repository.task("t1")!!
        assertEquals(TaskStatus.IN_PROGRESS, task.status)
        assertEquals(0, task.completedAt ?: 0)

        repository.applyWsEvent(
            statusEvent(
                seq = 103,
                type = EventTypes.TASK_STATUS_CHANGED,
                status = TaskStatus.DONE,
                previous = TaskStatus.IN_PROGRESS,
                at = "2026-11-23T11:00:00Z",
            ),
            me,
        )
        task = repository.task("t1")!!
        assertEquals(TaskStatus.DONE, task.status)
        assertNotNull(task.completedAt)
        assertFalse(task.overdue)
        assertEquals(103, task.lastEventSeq)

        // Более старое событие не должно откатить done обратно в in_progress.
        repository.applyWsEvent(
            statusEvent(
                seq = 104,
                type = EventTypes.TASK_STATUS_CHANGED,
                status = TaskStatus.IN_PROGRESS,
                previous = TaskStatus.NEW,
                at = "2026-11-23T09:30:00Z",
            ),
            me,
        )
        task = repository.task("t1")!!
        assertEquals(TaskStatus.DONE, task.status)
        assertFalse(repository.taskEvents("t1").any { it.id == "sync:104" })
    }

    @Test
    fun cancelledAndReopenedEventsAreMerged() = runBlocking {
        repository.applyWsEvent(
            taskCreatedEvent(seq = 101, senderId = "manager", status = TaskStatus.DONE),
            me,
        )
        repository.applyWsEvent(
            statusEvent(
                seq = 102,
                type = EventTypes.TASK_REOPENED,
                status = TaskStatus.IN_PROGRESS,
                previous = TaskStatus.DONE,
                at = "2026-11-23T10:00:00Z",
            ),
            me,
        )
        var task = repository.task("t1")!!
        assertEquals(TaskStatus.IN_PROGRESS, task.status)
        assertNull(task.completedAt)
        assertNull(task.cancelledAt)

        repository.applyWsEvent(
            statusEvent(
                seq = 103,
                type = EventTypes.TASK_CANCELLED,
                status = null,
                previous = TaskStatus.IN_PROGRESS,
                at = "2026-11-23T11:00:00Z",
            ),
            me,
        )
        task = repository.task("t1")!!
        assertEquals(TaskStatus.CANCELLED, task.status)
        assertNotNull(task.cancelledAt)
        assertFalse(task.overdue)
    }

    @Test
    fun taskUpdatedMergesFullTaskAndClearsDueDate() = runBlocking {
        repository.applyWsEvent(taskCreatedEvent(seq = 101, senderId = "manager"), me)

        repository.applyWsEvent(
            event(
                102,
                EventTypes.TASK_UPDATED,
                """
                {"task":{
                  "id":"t1","chat_id":"c1","creator_id":"manager",
                  "assignee_id":"dev","title":"Новое название",
                  "description":"Описание","priority":"urgent","due_date":null,
                  "status":"in_progress","overdue":false,
                  "attachments":[],"last_event_seq":102,
                  "created_at":"2026-11-23T09:00:00Z",
                  "updated_at":"2026-11-23T10:30:00Z"
                }}
                """,
            ),
            me,
        )

        val task = repository.task("t1")!!
        assertEquals("Новое название", task.title)
        assertEquals("Описание", task.description)
        assertEquals(TaskPriority.URGENT, task.priority)
        assertNull(task.dueDate)
        assertEquals(TaskStatus.IN_PROGRESS, task.status)
        assertEquals(102, task.lastEventSeq)
    }

    @Test
    fun taskDetailReplacesSyntheticHistoryWithServerEvents() = runBlocking {
        repository.applyWsEvent(
            statusEvent(
                seq = 101,
                type = EventTypes.TASK_STATUS_CHANGED,
                status = TaskStatus.IN_PROGRESS,
                previous = TaskStatus.NEW,
                at = "2026-11-23T10:00:00Z",
            ),
            me,
        )
        assertTrue(repository.taskEvents("t1").any { it.id == "sync:101" })

        repository.upsertTask(
            taskDto(
                status = TaskStatus.IN_PROGRESS,
                updatedAt = "2026-11-23T10:00:00Z",
                events = listOf(
                    TaskEventDto(
                        id = "server-e1",
                        taskId = "t1",
                        actorId = "dev",
                        type = "status_changed",
                        fromStatus = TaskStatus.NEW,
                        toStatus = TaskStatus.IN_PROGRESS,
                        payload = "{}",
                        createdAt = ProtocolJson.parseTime("2026-11-23T10:00:00Z")!!,
                    ),
                ),
            ),
            replaceEvents = true,
        )

        val events = repository.taskEvents("t1")
        assertEquals(1, events.size)
        assertEquals("server-e1", events.single().id)
    }

    @Test
    fun snapshotReplacesTasksAndKeepsOnlyCurrentOnes() = runBlocking {
        repository.upsertTask(taskDto(id = "old", title = "Старое"))

        repository.replaceWithSnapshot(
            SnapshotDto(
                snapshotSeq = 600,
                serverEpoch = "epoch-2",
                users = emptyList(),
                chats = listOf(chatDto()),
                messages = emptyList(),
                messageLimitPerChat = 20,
                tasks = listOf(taskDto(id = "new", title = "Новое")),
            ),
            me,
        )

        val tasks = repository.tasks()
        assertEquals(listOf("new"), tasks.map { it.id })
        assertEquals("Новое", tasks.single().title)
        assertNull(repository.task("old"))
    }

    @Test
    fun taskListFlowIsSortedUrgentThenOverdueThenDueDate() = runBlocking {
        repository.upsertTasks(
            listOf(
                taskDto(id = "normal", priority = TaskPriority.NORMAL, dueDate = null, overdue = false),
                taskDto(
                    id = "deadline",
                    priority = TaskPriority.DEADLINE,
                    dueDate = "2026-11-30",
                    overdue = false,
                ),
                taskDto(
                    id = "overdue",
                    priority = TaskPriority.DEADLINE,
                    dueDate = "2026-11-20",
                    overdue = true,
                ),
                taskDto(
                    id = "urgent",
                    priority = TaskPriority.URGENT,
                    dueDate = null,
                    overdue = false,
                ),
            ),
        )

        val ids = repository.observeTasks().first().map { it.id }
        assertEquals(listOf("urgent", "overdue", "deadline", "normal"), ids)
    }

    // ---------------------------------------------------------------------
    // Фикстуры
    // ---------------------------------------------------------------------

    private suspend fun taskCreatedEvent(
        seq: Long,
        senderId: String,
        creatorId: String = "manager",
        assigneeId: String = "dev",
        status: String = TaskStatus.NEW,
    ): SyncEvent = event(
        seq,
        EventTypes.TASK_CREATED,
        """
        {
          "task": {
            "id": "t1", "chat_id": "c1", "creator_id": "$creatorId",
            "assignee_id": "$assigneeId", "title": "Подготовить отчёт",
            "description": null, "priority": "deadline", "due_date": "2026-11-30",
            "status": "$status", "overdue": false, "task_card_message_id": "card-1",
            "attachments": [], "last_event_seq": $seq,
            "created_at": "2026-11-23T09:00:00Z",
            "updated_at": "2026-11-23T09:00:00Z"
          },
          "message": {
            "id": "card-1", "chat_id": "c1", "seq": $seq,
            "sender_id": "$senderId", "type": "task", "task_id": "t1",
            "attachments": [], "created_at": "2026-11-23T09:00:00Z"
          }
        }
        """,
    )

    private fun statusEvent(
        seq: Long,
        type: String,
        status: String?,
        previous: String,
        at: String,
    ): SyncEvent {
        val statusJson = status?.let { "\"status\":\"$it\"," } ?: ""
        return event(
            seq,
            type,
            """
            {"task_id":"t1","chat_id":"c1",$statusJson
             "previous_status":"$previous","actor_id":"dev","at":"$at"}
            """,
        )
    }

    private fun event(seq: Long, type: String, data: String): SyncEvent {
        val json = JSONObject()
            .put("type", "event")
            .put("seq", seq)
            .put("event_type", type)
            .put("data", JSONObject(data.trimIndent()))
        return ProtocolJson.parseWsEvent(json)!!
    }

    private fun taskDto(
        id: String = "t1",
        title: String = "Задача",
        priority: String = TaskPriority.DEADLINE,
        dueDate: String? = "2026-11-30",
        status: String = TaskStatus.NEW,
        overdue: Boolean = false,
        updatedAt: String = "2026-11-23T09:00:00Z",
        events: List<TaskEventDto> = emptyList(),
    ): TaskDto = TaskDto(
        id = id,
        chatId = "c1",
        sourceMessageId = null,
        creatorId = "manager",
        assigneeId = "dev",
        title = title,
        description = null,
        priority = priority,
        dueDate = dueDate,
        status = status,
        createdAt = ProtocolJson.parseTime("2026-11-23T09:00:00Z")!!,
        updatedAt = ProtocolJson.parseTime(updatedAt)!!,
        completedAt = null,
        cancelledAt = null,
        overdue = overdue,
        taskCardMessageId = null,
        lastEventSeq = 0,
        events = events,
    )

    private fun chatDto(): ChatDto = ChatDto(
        id = "c1",
        type = ChatEntity.TYPE_DIRECT,
        title = "Чат",
        ownerId = me,
        members = listOf(
            ChatMemberDto(me, "member", 0, me, "Я"),
            ChatMemberDto("manager", "member", 0, "manager", "Руководитель"),
            ChatMemberDto("dev", "member", 0, "dev", "Разработчик"),
        ),
        lastMessage = null,
        lastMessageAt = null,
        unreadCount = 0,
        lastReadSeq = 0,
        pinned = false,
        pinnedAt = null,
        createdAt = 1,
        updatedAt = 1,
    )
}

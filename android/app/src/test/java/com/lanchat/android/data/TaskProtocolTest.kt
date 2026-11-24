package com.lanchat.android.data

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TaskProtocolTest {

    @Test
    fun parsesFullTaskWithEventsAndNullableFields() {
        val json = JSONObject(
            """
            {
              "id": "t1",
              "chat_id": "c1",
              "source_message_id": null,
              "creator_id": "manager",
              "assignee_id": "dev",
              "title": "Подготовить отчёт",
              "description": null,
              "priority": "deadline",
              "due_date": "2026-11-30",
              "status": "in_progress",
              "created_at": "2026-11-23T09:00:00Z",
              "updated_at": "2026-11-23T10:00:00Z",
              "completed_at": null,
              "cancelled_at": null,
              "overdue": false,
              "task_card_message_id": "m1",
              "last_event_seq": 42,
              "attachments": [],
              "events": [
                {
                  "id": "e1",
                  "task_id": "t1",
                  "actor_id": "manager",
                  "type": "created",
                  "from_status": null,
                  "to_status": "new",
                  "payload": {"priority": "deadline"},
                  "created_at": "2026-11-23T09:00:00Z"
                }
              ]
            }
            """.trimIndent(),
        )

        val task = ProtocolJson.parseTask(json)

        assertEquals("t1", task.id)
        assertEquals("c1", task.chatId)
        assertNull(task.sourceMessageId)
        assertEquals("manager", task.creatorId)
        assertEquals("dev", task.assigneeId)
        assertEquals(TaskPriority.DEADLINE, task.priority)
        assertEquals("2026-11-30", task.dueDate)
        assertEquals(TaskStatus.IN_PROGRESS, task.status)
        assertNull(task.description)
        assertNull(task.completedAt)
        assertFalse(task.overdue)
        assertEquals("m1", task.taskCardMessageId)
        assertEquals(42, task.lastEventSeq)
        assertEquals(1, task.events.size)
        assertEquals("created", task.events.single().type)
        assertEquals("new", task.events.single().toStatus)
        assertTrue(task.events.single().payload.contains("deadline"))
    }

    @Test
    fun parsesTaskPageAndDefaults() {
        val page = ProtocolJson.parseTaskPage(
            JSONObject(
                """
                {
                  "items": [
                    {
                      "id": "t1", "chat_id": "c1", "creator_id": "m",
                      "assignee_id": "e", "title": "Задача",
                      "created_at": "2026-11-23T09:00:00Z",
                      "updated_at": "2026-11-23T09:00:00Z"
                    }
                  ],
                  "has_more": true,
                  "next_cursor": "next"
                }
                """.trimIndent(),
            ),
        )
        assertEquals(1, page.items.size)
        assertEquals(TaskPriority.NORMAL, page.items.single().priority)
        assertEquals(TaskStatus.NEW, page.items.single().status)
        assertTrue(page.hasMore)
        assertEquals("next", page.nextCursor)
    }

    @Test
    fun parsesTaskCreateResponseWithCardMessage() {
        val response = ProtocolJson.parseTaskCreateResponse(
            JSONObject(
                """
                {
                  "task": {
                    "id": "t1", "chat_id": "c1", "creator_id": "m",
                    "assignee_id": "e", "title": "Задача", "priority": "urgent",
                    "due_date": null, "status": "new", "overdue": false,
                    "attachments": [],
                    "created_at": "2026-11-23T09:00:00Z",
                    "updated_at": "2026-11-23T09:00:00Z"
                  },
                  "message": {
                    "id": "m1", "chat_id": "c1", "seq": 100, "sender_id": "m",
                    "type": "task", "task_id": "t1", "attachments": [],
                    "created_at": "2026-11-23T09:00:00Z"
                  },
                  "seq": 100
                }
                """.trimIndent(),
            ),
        )
        assertEquals("t1", response.task.id)
        assertEquals(100, response.seq)
        assertNotNull(response.message)
        assertEquals("task", response.message?.type)
        assertEquals("t1", response.message?.taskId)
    }

    @Test
    fun parsesTaskCreatedWsEventAndTaskIdInMessage() {
        val event = ProtocolJson.parseWsEvent(
            JSONObject(
                """
                {
                  "type": "event",
                  "seq": 101,
                  "event_type": "task.created",
                  "ts": "2026-11-23T09:00:00Z",
                  "data": {
                    "task": {
                      "id": "t1", "chat_id": "c1", "creator_id": "m",
                      "assignee_id": "e", "title": "Срочно", "priority": "urgent",
                      "due_date": null, "status": "new", "overdue": false,
                      "attachments": [],
                      "created_at": "2026-11-23T09:00:00Z",
                      "updated_at": "2026-11-23T09:00:00Z"
                    },
                    "message": {
                      "id": "m1", "chat_id": "c1", "seq": 101, "sender_id": "m",
                      "type": "task", "task_id": "t1", "attachments": [],
                      "created_at": "2026-11-23T09:00:00Z"
                    }
                  }
                }
                """.trimIndent(),
            ),
        )!!
        assertEquals(EventTypes.TASK_CREATED, event.type)
        val task = ProtocolJson.parseEventTask(event.data.getJSONObject("task"))
        assertEquals(TaskPriority.URGENT, task.priority)
        assertNull(task.dueDate)
        val message = ProtocolJson.parseEventMessage(event.data.getJSONObject("message"))
        assertEquals("t1", message.taskId)
    }

    @Test
    fun parsesSnapshotWithTasks() {
        val snapshot = ProtocolJson.parseSnapshot(
            JSONObject(
                """
                {
                  "snapshot_seq": 500,
                  "server_epoch": "epoch-1",
                  "users": [],
                  "chats": [],
                  "messages": [],
                  "message_limit_per_chat": 50,
                  "tasks": [
                    {
                      "id": "t1", "chat_id": "c1", "creator_id": "m",
                      "assignee_id": "e", "title": "Из снапшота",
                      "priority": "normal", "status": "new", "overdue": false,
                      "attachments": [], "last_event_seq": 500,
                      "created_at": "2026-11-23T09:00:00Z",
                      "updated_at": "2026-11-23T09:00:00Z"
                    }
                  ]
                }
                """.trimIndent(),
            ),
        )
        assertEquals(1, snapshot.tasks.size)
        assertEquals("Из снапшота", snapshot.tasks.single().title)
    }

    @Test
    fun buildsCreateAndUpdateBodiesWithExplicitNulls() {
        val create = ProtocolJson.taskCreateBody(
            TaskCreateRequest(
                chatId = "c1",
                sourceMessageId = null,
                assigneeId = "e",
                title = "Задача",
                description = null,
                priority = TaskPriority.NORMAL,
                dueDate = null,
            ),
        )
        assertEquals("c1", create.getString("chat_id"))
        assertFalse(create.has("source_message_id"))
        assertTrue(create.isNull("description"))
        assertTrue(create.isNull("due_date"))

        val update = ProtocolJson.taskUpdateBody(
            TaskUpdateRequest(
                title = "Новое",
                description = "Описание",
                priority = TaskPriority.DEADLINE,
                dueDate = "2026-11-30",
            ),
        )
        assertEquals("Новое", update.getString("title"))
        assertEquals("2026-11-30", update.getString("due_date"))
        assertEquals(TaskPriority.DEADLINE, update.getString("priority"))
    }

    @Test
    fun parsesTaskStatusEventWithActorAndPreviousStatus() {
        val event = ProtocolJson.parseWsEvent(
            JSONObject(
                """
                {
                  "type": "event", "seq": 102, "event_type": "task.status_changed",
                  "data": {
                    "task_id": "t1", "chat_id": "c1", "status": "done",
                    "previous_status": "in_progress", "actor_id": "e",
                    "at": "2026-11-23T10:00:00Z"
                  }
                }
                """.trimIndent(),
            ),
        )!!
        assertEquals(TaskStatus.DONE, event.data.getString("status"))
        assertEquals(TaskStatus.IN_PROGRESS, event.data.getString("previous_status"))
        assertEquals("e", event.data.getString("actor_id"))
    }
}

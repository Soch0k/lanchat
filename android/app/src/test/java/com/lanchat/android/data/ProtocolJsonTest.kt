package com.lanchat.android.data

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.Instant

class ProtocolJsonTest {

    @Test
    fun parsesServerUserListContract() {
        val page = ProtocolJson.parseUserPage(
            JSONObject(
                """
                {
                  "users": [
                    {"id": "u1", "username": "ivanov", "full_name": "Иван", "role": "employee"},
                    {"id": "u2", "username": "petrov", "full_name": "Пётр", "role": "manager"}
                  ]
                }
                """.trimIndent(),
            ),
        )
        assertEquals(2, page.items.size)
        assertEquals("ivanov", page.items[0].username)
        assertEquals("Пётр", page.items[1].fullName)
    }

    @Test
    fun parsesChatFixture() {
        val chat = ProtocolJson.parseChat(
            JSONObject(
                """
                {
                  "id": "018f4e2a-7c31-7000-8000-000000000101",
                  "type": "group",
                  "title": "Разработка",
                  "owner_id": "018f4e2a-7c31-7000-8000-000000000002",
                  "members": [
                    {
                      "user_id": "018f4e2a-7c31-7000-8000-000000000002",
                      "role": "owner",
                      "last_read_seq": 10,
                      "user": {
                        "id": "018f4e2a-7c31-7000-8000-000000000002",
                        "username": "ivanov",
                        "full_name": "Иванов Иван",
                        "role": "manager",
                        "status": "active"
                      }
                    }
                  ],
                  "last_message": {
                    "id": "m1",
                    "chat_id": "018f4e2a-7c31-7000-8000-000000000101",
                    "seq": 12,
                    "sender_id": "018f4e2a-7c31-7000-8000-000000000003",
                    "type": "text",
                    "text": "Привет",
                    "attachments": [],
                    "created_at": "2026-11-23T09:12:30Z",
                    "client_msg_id": null
                  },
                  "last_message_at": "2026-11-23T09:12:30Z",
                  "unread_count": 2,
                  "last_read_seq": 10,
                  "pinned": true,
                  "pinned_at": "2026-11-20T10:00:00Z",
                  "created_at": "2026-11-10T08:00:00Z",
                  "updated_at": "2026-11-23T09:12:30Z"
                }
                """.trimIndent(),
            ),
        )

        assertEquals("group", chat.type)
        assertEquals("Разработка", chat.title)
        assertEquals(2, chat.unreadCount)
        assertEquals(10, chat.lastReadSeq)
        assertTrue(chat.pinned)
        assertEquals("Привет", chat.lastMessage?.text)
        assertEquals("Иванов Иван", chat.members.single().displayName)
        assertEquals(
            Instant.parse("2026-11-23T09:12:30Z").toEpochMilli(),
            chat.lastMessageAt,
        )
        assertEquals(
            Instant.parse("2026-11-20T10:00:00Z").toEpochMilli(),
            chat.pinnedAt,
        )
    }

    @Test
    fun parsesRestEventAndWsEvent() {
        val data = """
            {
              "message": {
                "id": "m1", "chat_id": "c1", "seq": 184003,
                "sender_id": "u1", "type": "text", "text": "Привет",
                "attachments": [], "created_at": "2026-11-23T09:12:30Z"
              }
            }
        """.trimIndent()
        val rest = ProtocolJson.parseSyncEvent(
            JSONObject("""{"seq":184003,"type":"message.created","ts":"2026-11-23T09:12:30Z","data":$data}"""),
        )
        assertNotNull(rest)
        assertEquals("message.created", rest!!.type)
        assertEquals(184003, rest.seq)
        val message = ProtocolJson.parseEventMessage(rest.data.getJSONObject("message"))
        assertEquals("m1", message.id)
        assertNull(message.deletedAt)

        val ws = ProtocolJson.parseSyncEvent(
            JSONObject(
                """{"type":"event","seq":184003,"event_type":"message.created","ts":"2026-11-23T09:12:30Z","data":$data}""",
            ),
        )
        assertEquals("message.created", ws?.type)

        val hello = JSONObject("""{"type":"hello","seq":1,"server_epoch":"e1"}""")
        assertNull(ProtocolJson.parseWsEvent(hello))
    }

    @Test
    fun parsesSyncAndSnapshotPages() {
        val sync = ProtocolJson.parseSyncResponse(
            JSONObject(
                """
                {
                  "events": [
                    {"seq": 15, "type": "chat.pinned", "ts": "2026-11-23T09:12:30Z",
                     "data": {"chat_id":"c1","user_id":"u1","pinned_at":"2026-11-23T09:12:30Z","position":1}}
                  ],
                  "next_seq": 15,
                  "has_more": false,
                  "server_epoch": "epoch-1",
                  "snapshot_seq": 12,
                  "server_time": "2026-11-23T09:13:00Z"
                }
                """.trimIndent(),
            ),
        )
        assertEquals(1, sync.events.size)
        assertEquals("chat.pinned", sync.events.single().type)
        assertEquals(15, sync.nextSeq)
        assertEquals("epoch-1", sync.serverEpoch)
        assertFalse(sync.hasMore)

        val snapshot = ProtocolJson.parseSnapshot(
            JSONObject(
                """
                {
                  "snapshot_seq": 12,
                  "server_epoch": "epoch-1",
                  "server_time": "2026-11-23T09:13:00Z",
                  "users": [],
                  "chats": [],
                  "messages": [],
                  "tasks": [],
                  "message_limit_per_chat": 20
                }
                """.trimIndent(),
            ),
        )
        assertEquals(12, snapshot.snapshotSeq)
        assertEquals("epoch-1", snapshot.serverEpoch)
        assertEquals(20, snapshot.messageLimitPerChat)
    }

    @Test
    fun parsesNullableMessageFieldsAndTimeFormats() {
        val message = ProtocolJson.parseMessage(
            JSONObject(
                """
                {"id":"m2","chat_id":"c1","seq":2,"sender_id":null,"type":"text",
                 "text":null,"client_msg_id":null,"created_at":"2026-11-23T09:12:30Z",
                 "edited_at":null,"deleted_at":"2026-11-23T09:13:30.500Z",
                 "reply_to_id":null,"forwarded_from_message_id":null}
                """.trimIndent(),
            ),
        )
        assertNull(message.senderId)
        assertNull(message.text)
        assertNull(message.clientMsgId)
        assertNotNull(message.deletedAt)
        assertEquals(
            Instant.parse("2026-11-23T09:13:30.500Z").toEpochMilli(),
            message.deletedAt,
        )
        assertEquals(1_700_000_000_000L, ProtocolJson.parseTime(1_700_000_000L))
        assertNull(ProtocolJson.parseTime(null))
        assertNull(ProtocolJson.parseTime("not-a-date"))
    }

    @Test
    fun membersJsonRoundTrip() {
        val members = listOf(
            ChatMemberDto(
                userId = "u1",
                role = "owner",
                lastReadSeq = 7,
                username = "ivanov",
                fullName = "Иванов Иван",
            ),
            ChatMemberDto(
                userId = "u2",
                role = "member",
                lastReadSeq = 3,
                username = "petrov",
                fullName = "Петров Пётр",
            ),
        )
        val decoded = ProtocolJson.membersFromJson(ProtocolJson.membersToJson(members))
        assertEquals(members, decoded)
        assertTrue(ProtocolJson.membersFromJson("broken").isEmpty())
    }
}

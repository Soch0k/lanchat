package api_test

import (
	"context"
	"encoding/json"
	"net/http"
	"strings"
	"testing"
	"time"

	"github.com/coder/websocket"

	"lanchat/server/internal/id"
)

// ---------------------------------------------------------------------------
// Chat test helpers

func (e *testEnv) createActiveUser(adminToken, username, password string) (string, string) {
	e.t.Helper()
	status, data, _ := e.request("POST", "/api/v1/admin/users", map[string]any{
		"username":           username,
		"full_name":          username,
		"role":               "employee",
		"temporary_password": password,
	}, adminToken, "")
	if status != http.StatusCreated {
		e.t.Fatalf("create user %s status = %d, body = %s", username, status, data)
	}
	created := decode[struct {
		User struct {
			ID string `json:"id"`
		} `json:"user"`
	}](e.t, data)

	status, login, data := e.login(username, password)
	if status != http.StatusOK || !login.MustChangePassword {
		e.t.Fatalf("temporary login %s = %d, must_change=%v, body = %s",
			username, status, login.MustChangePassword, data)
	}
	status, data, _ = e.request("POST", "/api/v1/me/password", map[string]any{
		"current_password": password,
		"new_password":     password,
	}, login.AccessToken, "")
	if status != http.StatusNoContent {
		e.t.Fatalf("clear temporary password %s status = %d, body = %s", username, status, data)
	}
	status, login, data = e.login(username, password)
	if status != http.StatusOK || login.MustChangePassword {
		e.t.Fatalf("active login %s = %d, must_change=%v, body = %s",
			username, status, login.MustChangePassword, data)
	}
	return created.User.ID, login.AccessToken
}

func createChat(t *testing.T, env *testEnv, token, chatType, title string, memberIDs ...string) (int, []byte) {
	t.Helper()
	body := map[string]any{"type": chatType, "member_ids": memberIDs}
	if title != "" {
		body["title"] = title
	}
	status, data, _ := env.request("POST", "/api/v1/chats", body, token, "")
	return status, data
}

func decodeChat(t *testing.T, data []byte) chatView {
	t.Helper()
	return decode[chatView](t, data)
}

type chatView struct {
	ID          string  `json:"id"`
	Type        string  `json:"type"`
	Title       *string `json:"title"`
	UnreadCount int64   `json:"unread_count"`
	LastReadSeq int64   `json:"last_read_seq"`
	Pinned      bool    `json:"pinned"`
	PinnedAt    *string `json:"pinned_at"`
	Members     []struct {
		UserID string `json:"user_id"`
		Role   string `json:"role"`
	} `json:"members"`
	LastMessage *messageView `json:"last_message"`
}

type messageView struct {
	ID          string  `json:"id"`
	ChatID      string  `json:"chat_id"`
	Seq         int64   `json:"seq"`
	SenderID    *string `json:"sender_id"`
	Text        *string `json:"text"`
	ReplyToID   *string `json:"reply_to_id"`
	ClientMsgID *string `json:"client_msg_id"`
	CreatedAt   string  `json:"created_at"`
	EditedAt    *string `json:"edited_at"`
	DeletedAt   *string `json:"deleted_at"`
	DeletedBy   *string `json:"deleted_by"`
}

type chatPage struct {
	Items      []chatView `json:"items"`
	HasMore    bool       `json:"has_more"`
	NextCursor *string    `json:"next_cursor"`
}

type messagePage struct {
	Items      []messageView `json:"items"`
	HasMore    bool          `json:"has_more"`
	NextCursor *string       `json:"next_cursor"`
}

func findChatByType(t *testing.T, page chatPage, chatType string) chatView {
	t.Helper()
	for _, item := range page.Items {
		if item.Type == chatType {
			return item
		}
	}
	t.Fatalf("chat of type %q not found in %+v", chatType, page.Items)
	return chatView{}
}

func findChatByID(t *testing.T, page chatPage, chatID string) (chatView, bool) {
	t.Helper()
	for _, item := range page.Items {
		if item.ID == chatID {
			return item, true
		}
	}
	return chatView{}, false
}

// ---------------------------------------------------------------------------
// Tests

func TestChatDirectIdempotentAndVisibility(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, admin, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d", status)
	}
	aliceID, aliceToken := env.createActiveUser(admin.AccessToken, "alice", "alice-password-123")
	bobID, bobToken := env.createActiveUser(admin.AccessToken, "bob", "bob-password-123")
	_, charlieToken := env.createActiveUser(admin.AccessToken, "charlie", "charlie-password-123")

	status, data := createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create direct status = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)
	if direct.Type != "direct" || len(direct.Members) != 2 || direct.Title != nil {
		t.Fatalf("unexpected direct chat: %s", data)
	}

	// Repeating the same request returns the same chat with 200 and no duplicate.
	status, data = createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusOK {
		t.Fatalf("repeat direct status = %d, body = %s", status, data)
	}
	repeat := decodeChat(t, data)
	if repeat.ID != direct.ID {
		t.Fatalf("direct chat is not idempotent: %s vs %s", repeat.ID, direct.ID)
	}

	// Reversed member order also resolves to the same canonical chat.
	status, data = createChat(t, env, bobToken, "direct", "", aliceID)
	if status != http.StatusOK {
		t.Fatalf("reverse direct status = %d, body = %s", status, data)
	}
	if reversed := decodeChat(t, data); reversed.ID != direct.ID {
		t.Fatalf("reverse direct created a duplicate: %s vs %s", reversed.ID, direct.ID)
	}

	// Both participants see the chat; an outsider does not.
	for _, tc := range []struct {
		name  string
		token string
		want  bool
	}{
		{"alice", aliceToken, true},
		{"bob", bobToken, true},
		{"charlie", charlieToken, false},
	} {
		status, data, _ := env.request("GET", "/api/v1/chats", nil, tc.token, "")
		if status != http.StatusOK {
			t.Fatalf("%s list chats status = %d, body = %s", tc.name, status, data)
		}
		page := decode[chatPage](t, data)
		if _, ok := findChatByID(t, page, direct.ID); ok != tc.want {
			t.Fatalf("%s chat visibility = %v, want %v (%s)", tc.name, ok, tc.want, data)
		}
		if saved := findChatByType(t, page, "saved"); saved.ID == "" {
			t.Fatalf("%s has no auto-created saved chat", tc.name)
		}
	}

	// IDOR: reading and writing an existing foreign chat is forbidden.
	for _, tc := range []struct {
		method string
		path   string
		body   any
	}{
		{"GET", "/api/v1/chats/" + direct.ID, nil},
		{"GET", "/api/v1/chats/" + direct.ID + "/messages", nil},
		{"POST", "/api/v1/chats/" + direct.ID + "/messages", map[string]any{
			"client_msg_id": id.New(), "text": "intrusion",
		}},
		{"POST", "/api/v1/chats/" + direct.ID + "/pin", nil},
	} {
		status, data, _ := env.request(tc.method, tc.path, tc.body, charlieToken, "")
		if status != http.StatusForbidden {
			t.Fatalf("charlie %s %s status = %d, body = %s", tc.method, tc.path, status, data)
		}
		if errBody := decode[errorBody](t, data); errBody.Code != "FORBIDDEN" {
			t.Fatalf("unexpected IDOR error: %s", data)
		}
	}
	// Unknown chat is 404 (not 403) for an authenticated user.
	status, data, _ = env.request("GET", "/api/v1/chats/"+id.New(), nil, aliceToken, "")
	if status != http.StatusNotFound {
		t.Fatalf("unknown chat status = %d, body = %s", status, data)
	}
}

func TestChatMessagesSendListSyncUnreadRead(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, admin, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d", status)
	}
	aliceID, aliceToken := env.createActiveUser(admin.AccessToken, "alice", "alice-password-123")
	bobID, bobToken := env.createActiveUser(admin.AccessToken, "bob", "bob-password-123")

	status, data := createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create direct status = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)

	clientMsgID := id.New()
	status, data, _ = env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
		"client_msg_id": clientMsgID,
		"text":          "привет",
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send message status = %d, body = %s", status, data)
	}
	first := decode[messageView](t, data)
	if first.ID == "" || first.Seq <= 0 || first.Text == nil || *first.Text != "привет" {
		t.Fatalf("unexpected message: %s", data)
	}

	// Idempotent retry returns 200 and the same message id.
	status, retryData, _ := env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
		"client_msg_id": clientMsgID,
		"text":          "привет",
	}, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("idempotent send status = %d, body = %s", status, retryData)
	}
	if retry := decode[messageView](t, retryData); retry.ID != first.ID {
		t.Fatalf("idempotent send created a duplicate: %s vs %s", retry.ID, first.ID)
	}
	// Same key, different text -> 409 IDEMPOTENCY_MISMATCH.
	status, data, _ = env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
		"client_msg_id": clientMsgID,
		"text":          "другой текст",
	}, aliceToken, "")
	if status != http.StatusConflict {
		t.Fatalf("idempotency mismatch status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "IDEMPOTENCY_MISMATCH" {
		t.Fatalf("unexpected idempotency error: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/chats/"+direct.ID+"/messages", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("bob list messages status = %d, body = %s", status, data)
	}
	if page := decode[messagePage](t, data); len(page.Items) != 1 || page.Items[0].ID != first.ID {
		t.Fatalf("bob did not see exactly one message: %s", data)
	}

	// Unread is 1 for Bob, then read.updated makes it 0.
	status, data, _ = env.request("GET", "/api/v1/chats", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("bob list chats status = %d, body = %s", status, data)
	}
	bobChat, ok := findChatByID(t, decode[chatPage](t, data), direct.ID)
	if !ok || bobChat.UnreadCount != 1 {
		t.Fatalf("bob unread = %+v, want 1", bobChat)
	}
	status, data, _ = env.request("POST", "/api/v1/messages/"+first.ID+"/read", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("mark message read status = %d, body = %s", status, data)
	}
	receipt := decode[struct {
		ChatID      string `json:"chat_id"`
		LastReadSeq int64  `json:"last_read_seq"`
	}](t, data)
	if receipt.ChatID != direct.ID || receipt.LastReadSeq != first.Seq {
		t.Fatalf("unexpected receipt: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/chats", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("bob list after read status = %d", status)
	}
	bobChat, _ = findChatByID(t, decode[chatPage](t, data), direct.ID)
	if bobChat.UnreadCount != 0 {
		t.Fatalf("bob unread after read = %d", bobChat.UnreadCount)
	}

	// Second message with reply_to_id; then edit and tombstone.
	status, data, _ = env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
		"client_msg_id": id.New(),
		"text":          "ответ",
		"reply_to_id":   first.ID,
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send reply status = %d, body = %s", status, data)
	}
	second := decode[messageView](t, data)
	if second.ReplyToID == nil || *second.ReplyToID != first.ID {
		t.Fatalf("reply_to_id not preserved: %s", data)
	}

	status, data, _ = env.request("PATCH", "/api/v1/messages/"+first.ID, map[string]any{
		"text": "привет (ред.)",
	}, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("edit message status = %d, body = %s", status, data)
	}
	edited := decode[messageView](t, data)
	if edited.EditedAt == nil || edited.Text == nil || *edited.Text != "привет (ред.)" {
		t.Fatalf("unexpected edited message: %s", data)
	}
	// Only the author may edit/delete.
	status, data, _ = env.request("PATCH", "/api/v1/messages/"+first.ID, map[string]any{
		"text": "чужое",
	}, bobToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("bob edit alice message status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("DELETE", "/api/v1/messages/"+second.ID, nil, bobToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("bob delete alice message status = %d, body = %s", status, data)
	}

	status, data, _ = env.request("DELETE", "/api/v1/messages/"+second.ID, nil, aliceToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("delete message status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/chats/"+direct.ID+"/messages", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("list after delete status = %d", status)
	}
	page := decode[messagePage](t, data)
	var tombstone *messageView
	for i := range page.Items {
		if page.Items[i].ID == second.ID {
			tombstone = &page.Items[i]
		}
	}
	if tombstone == nil || tombstone.DeletedAt == nil || tombstone.Text != nil ||
		tombstone.DeletedBy == nil || *tombstone.DeletedBy != aliceID {
		t.Fatalf("message was not tombstoned: %s", data)
	}

	// /sync includes the events the user is allowed to see.
	status, data, _ = env.request("GET", "/api/v1/sync?since_seq=0&limit=500", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("sync status = %d, body = %s", status, data)
	}
	syncBody := decode[struct {
		Events []struct {
			Seq  int64           `json:"seq"`
			Type string          `json:"type"`
			TS   string          `json:"ts"`
			Data json.RawMessage `json:"data"`
		} `json:"events"`
		NextSeq     int64  `json:"next_seq"`
		HasMore     bool   `json:"has_more"`
		ServerEpoch string `json:"server_epoch"`
		ServerTime  string `json:"server_time"`
	}](t, data)
	if syncBody.ServerEpoch == "" || syncBody.ServerTime == "" || syncBody.NextSeq < first.Seq {
		t.Fatalf("unexpected sync envelope: %s", data)
	}
	seen := map[string]bool{}
	for _, event := range syncBody.Events {
		seen[event.Type] = true
	}
	for _, want := range []string{"chat.created", "message.created", "message.updated", "message.deleted", "read.updated"} {
		if !seen[want] {
			t.Errorf("sync missing %s: %s", want, data)
		}
	}

	// A foreign/expired epoch forces a snapshot.
	status, data, _ = env.request("GET", "/api/v1/sync?since_seq=0&server_epoch=wrong-epoch", nil, bobToken, "")
	if status != http.StatusConflict {
		t.Fatalf("sync wrong epoch status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "SNAPSHOT_REQUIRED" {
		t.Fatalf("unexpected wrong-epoch error: %s", data)
	}

	// Snapshot is consistent and includes the recent messages.
	status, data, _ = env.request("GET", "/api/v1/snapshot?message_limit_per_chat=10", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("snapshot status = %d, body = %s", status, data)
	}
	snapshot := decode[struct {
		SnapshotSeq int64         `json:"snapshot_seq"`
		ServerEpoch string        `json:"server_epoch"`
		ServerTime  string        `json:"server_time"`
		Chats       []chatView    `json:"chats"`
		Messages    []messageView `json:"messages"`
		Tasks       []any         `json:"tasks"`
	}](t, data)
	if snapshot.SnapshotSeq <= 0 || snapshot.ServerEpoch == "" || snapshot.ServerTime == "" {
		t.Fatalf("unexpected snapshot: %s", data)
	}
	if len(snapshot.Chats) < 2 || len(snapshot.Messages) != 2 || snapshot.Tasks == nil {
		t.Fatalf("snapshot is incomplete: %s", data)
	}
}

func TestChatPaginationAndPinLimit(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, admin, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d", status)
	}
	_, aliceToken := env.createActiveUser(admin.AccessToken, "alice", "alice-password-123")
	bobID, bobToken := env.createActiveUser(admin.AccessToken, "bob", "bob-password-123")
	_, charlieToken := env.createActiveUser(admin.AccessToken, "charlie", "charlie-password-123")

	status, data := createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create direct status = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)

	// Message pagination: limit + before cursor.
	var sentIDs []string
	for i := 0; i < 3; i++ {
		status, data, _ = env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
			"client_msg_id": id.New(),
			"text":          "msg-" + string(rune('a'+i)),
		}, aliceToken, "")
		if status != http.StatusCreated {
			t.Fatalf("send message %d status = %d, body = %s", i, status, data)
		}
		sentIDs = append(sentIDs, decode[messageView](t, data).ID)
	}
	status, data, _ = env.request("GET", "/api/v1/chats/"+direct.ID+"/messages?limit=2", nil, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("paginated list status = %d, body = %s", status, data)
	}
	page := decode[messagePage](t, data)
	if len(page.Items) != 2 || !page.HasMore || page.NextCursor == nil {
		t.Fatalf("unexpected first message page: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/chats/"+direct.ID+"/messages?limit=2&before="+*page.NextCursor, nil, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("second page status = %d, body = %s", status, data)
	}
	secondPage := decode[messagePage](t, data)
	if len(secondPage.Items) != 1 || secondPage.Items[0].ID != sentIDs[0] {
		t.Fatalf("unexpected second message page: %s", data)
	}

	// Pin limit is 20 and personal.
	var chats []string
	for i := 0; i < 21; i++ {
		status, data = createChat(t, env, aliceToken, "group", "group-"+string(rune('a'+i)), bobID)
		if status != http.StatusCreated {
			t.Fatalf("create group %d status = %d, body = %s", i, status, data)
		}
		chats = append(chats, decodeChat(t, data).ID)
	}
	for i, chatID := range chats {
		status, data, _ = env.request("POST", "/api/v1/chats/"+chatID+"/pin", nil, aliceToken, "")
		if i < 20 {
			if status != http.StatusOK {
				t.Fatalf("pin %d status = %d, body = %s", i, status, data)
			}
			continue
		}
		if status != http.StatusConflict {
			t.Fatalf("pin over limit status = %d, body = %s", status, data)
		}
		if errBody := decode[errorBody](t, data); errBody.Code != "PIN_LIMIT_REACHED" {
			t.Fatalf("unexpected pin limit error: %s", data)
		}
	}

	// Pin events are personal: Alice has 20 chat.pinned events, Bob has none
	// before his own pin.
	countPinnedEvents := func(token string) int {
		t.Helper()
		status, data, _ := env.request("GET", "/api/v1/sync?since_seq=0&limit=500", nil, token, "")
		if status != http.StatusOK {
			t.Fatalf("sync for pin events status = %d, body = %s", status, data)
		}
		body := decode[struct {
			Events []struct {
				Type string `json:"type"`
			} `json:"events"`
		}](t, data)
		count := 0
		for _, event := range body.Events {
			if event.Type == "chat.pinned" {
				count++
			}
		}
		return count
	}
	if got := countPinnedEvents(aliceToken); got != 20 {
		t.Fatalf("alice chat.pinned events = %d, want 20", got)
	}
	if got := countPinnedEvents(bobToken); got != 0 {
		t.Fatalf("bob chat.pinned events before own pin = %d, want 0", got)
	}

	// Pinning is personal: Bob can pin the same chat, and Charlie is denied.
	status, data, _ = env.request("POST", "/api/v1/chats/"+chats[0]+"/pin", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("bob pin status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/chats/"+chats[0]+"/pin", nil, charlieToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("charlie pin foreign chat status = %d, body = %s", status, data)
	}

	// Unpin is idempotent.
	for i := 0; i < 2; i++ {
		status, data, _ = env.request("DELETE", "/api/v1/chats/"+chats[0]+"/pin", nil, aliceToken, "")
		if status != http.StatusNoContent {
			t.Fatalf("unpin %d status = %d, body = %s", i, status, data)
		}
	}
	status, data, _ = env.request("GET", "/api/v1/chats?limit=100", nil, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("alice list chats status = %d, body = %s", status, data)
	}
	alicePage := decode[chatPage](t, data)
	pinnedCount := 0
	for _, item := range alicePage.Items {
		if item.Pinned {
			pinnedCount++
		}
	}
	if pinnedCount != 19 {
		t.Fatalf("alice pinned count = %d, want 19", pinnedCount)
	}
	if len(alicePage.Items) < 2 || !alicePage.Items[0].Pinned {
		t.Fatalf("pinned chats are not sorted first: %s", data)
	}
}

func TestWebSocketHelloAndBroadcast(t *testing.T) {
	env := newTestEnv(t, testBootstrapToken)
	env.bootstrapAdmin("admin", "admin-password-123")
	status, admin, _ := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d", status)
	}
	_, aliceToken := env.createActiveUser(admin.AccessToken, "alice", "alice-password-123")
	bobID, bobToken := env.createActiveUser(admin.AccessToken, "bob", "bob-password-123")

	status, data := createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create direct status = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	wsURL := strings.Replace(env.server.URL, "http://", "ws://", 1) + "/api/v1/ws"

	// Missing Bearer fails before the upgrade.
	if _, resp, err := websocket.Dial(ctx, wsURL, nil); err == nil {
		t.Fatal("websocket without Authorization unexpectedly connected")
	} else if resp == nil || resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("unauthenticated websocket response = %+v, err = %v", resp, err)
	}

	conn, _, err := websocket.Dial(ctx, wsURL, &websocket.DialOptions{
		HTTPHeader: http.Header{"Authorization": []string{"Bearer " + bobToken}},
	})
	if err != nil {
		t.Fatalf("websocket dial: %v", err)
	}
	defer conn.Close(websocket.StatusNormalClosure, "")
	conn.SetReadLimit(1 << 20)

	readFrame := func() (string, []byte) {
		t.Helper()
		readCtx, readCancel := context.WithTimeout(ctx, 15*time.Second)
		defer readCancel()
		_, payload, err := conn.Read(readCtx)
		if err != nil {
			t.Fatalf("ws read: %v", err)
		}
		var frame struct {
			Type string `json:"type"`
		}
		if err := json.Unmarshal(payload, &frame); err != nil {
			t.Fatalf("decode ws frame: %v (%s)", err, payload)
		}
		return frame.Type, payload
	}

	frameType, helloRaw := readFrame()
	if frameType != "hello" {
		t.Fatalf("first frame type = %q, want hello (%s)", frameType, helloRaw)
	}
	hello := decode[struct {
		Type        string `json:"type"`
		Seq         int64  `json:"seq"`
		ServerEpoch string `json:"server_epoch"`
		ServerTime  string `json:"server_time"`
		Protocol    int    `json:"protocol"`
		Heartbeat   int    `json:"heartbeat_seconds"`
		UserID      string `json:"user_id"`
		SessionID   string `json:"session_id"`
	}](t, helloRaw)
	if hello.Protocol != 2 || hello.ServerEpoch == "" || hello.ServerTime == "" ||
		hello.Heartbeat <= 0 || hello.UserID == "" || hello.SessionID == "" {
		t.Fatalf("unexpected hello: %s", helloRaw)
	}

	clientMsgID := id.New()
	status, data, _ = env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
		"client_msg_id": clientMsgID,
		"text":          "realtime",
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send message status = %d, body = %s", status, data)
	}
	created := decode[messageView](t, data)

	frameType, eventRaw := readFrame()
	if frameType != "event" {
		t.Fatalf("frame type = %q, want event (%s)", frameType, eventRaw)
	}
	event := decode[struct {
		Type      string `json:"type"`
		Seq       int64  `json:"seq"`
		EventType string `json:"event_type"`
		TS        string `json:"ts"`
		Data      struct {
			Message messageView `json:"message"`
		} `json:"data"`
	}](t, eventRaw)
	if event.EventType != "message.created" || event.Seq != created.Seq ||
		event.Data.Message.ID != created.ID || event.TS == "" {
		t.Fatalf("unexpected event frame: %s", eventRaw)
	}
}

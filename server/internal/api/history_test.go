package api_test

import (
	"context"
	"database/sql"
	"encoding/json"
	"net/http"
	"testing"
	"time"

	"lanchat/server/internal/api"
	"lanchat/server/internal/config"
	"lanchat/server/internal/id"
	"lanchat/server/internal/store"
)

func newHistoryTestEnv(t *testing.T, clock *fakeClock) *testEnv {
	t.Helper()
	return newTestEnvWith(t, testBootstrapToken,
		func(cfg *config.Config) { cfg.MessageRateLimit = 0 },
		func(opts *api.Options) { opts.Now = clock.Now },
	)
}

func historyAdminToken(t *testing.T, env *testEnv) string {
	t.Helper()
	env.bootstrapAdmin("admin", "admin-password-123")
	status, login, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("history admin login = %d, body = %s", status, data)
	}
	return login.AccessToken
}

func savedChat(t *testing.T, env *testEnv, token string) chatView {
	t.Helper()
	status, data, _ := env.request("GET", "/api/v1/chats", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("list chats = %d, body = %s", status, data)
	}
	return findChatByType(t, decode[chatPage](t, data), "saved")
}

func sendHistoryMessage(
	t *testing.T,
	env *testEnv,
	token, chatID, text string,
	attachmentIDs []string,
	createdAt time.Time,
) messageView {
	t.Helper()
	body := map[string]any{"client_msg_id": id.New()}
	if text != "" {
		body["text"] = text
	}
	if len(attachmentIDs) > 0 {
		body["attachment_ids"] = attachmentIDs
	}
	status, data, _ := env.request("POST", "/api/v1/chats/"+chatID+"/messages", body, token, "")
	if status != http.StatusCreated {
		t.Fatalf("send history message = %d, body = %s", status, data)
	}
	message := decode[messageView](t, data)
	if _, err := env.database.Exec(`
		UPDATE messages SET created_at = ? WHERE id = ?`,
		store.FormatTime(createdAt), message.ID); err != nil {
		t.Fatalf("set message timestamp: %v", err)
	}
	message.CreatedAt = store.FormatTime(createdAt)
	return message
}

func chatMessageCount(t *testing.T, env *testEnv, chatID string) int {
	t.Helper()
	var count int
	if err := env.database.QueryRow(
		`SELECT COUNT(*) FROM messages WHERE chat_id = ?`, chatID).Scan(&count); err != nil {
		t.Fatalf("count chat messages: %v", err)
	}
	return count
}

func historyEventCount(t *testing.T, env *testEnv, chatID string) int {
	t.Helper()
	var count int
	if err := env.database.QueryRow(`
		SELECT COUNT(*) FROM events WHERE type = 'history.pruned' AND chat_id = ?`,
		chatID).Scan(&count); err != nil {
		t.Fatalf("count history events: %v", err)
	}
	return count
}

func TestHistoryPruneKeepsTenAndRevokesAttachments(t *testing.T) {
	clock := newFakeClock(time.Date(2026, 6, 1, 12, 0, 0, 0, time.UTC))
	env := newHistoryTestEnv(t, clock)
	token := historyAdminToken(t, env)
	saved := savedChat(t, env, token)

	base := time.Date(2026, 5, 1, 10, 0, 0, 0, time.UTC)
	attachment := env.uploadFile(token, "old.txt", []byte("old attachment"), "text/plain")
	first := sendHistoryMessage(t, env, token, saved.ID, "", []string{attachment.ID}, base)
	for i := 1; i < 12; i++ {
		sendHistoryMessage(t, env, token, saved.ID, "message", nil, base.Add(time.Duration(i)*time.Minute))
	}

	result, err := env.app.RunHistoryPrune(t.Context())
	if err != nil {
		t.Fatalf("RunHistoryPrune: %v", err)
	}
	if result.Skipped || result.Year != 2026 || result.Chats != 1 || result.DeletedMessages != 2 {
		t.Fatalf("unexpected prune result: %+v", result)
	}
	if got := chatMessageCount(t, env, saved.ID); got != 10 {
		t.Fatalf("messages after prune = %d, want 10", got)
	}
	var firstExists int
	if err := env.database.QueryRow(
		`SELECT COUNT(*) FROM messages WHERE id = ?`, first.ID).Scan(&firstExists); err != nil {
		t.Fatalf("check first message: %v", err)
	}
	if firstExists != 0 {
		t.Fatal("old message with attachment was not deleted")
	}
	var revokedAt sql.NullString
	if err := env.database.QueryRow(`
		SELECT revoked_at FROM attachment_refs
		WHERE attachment_id = ? AND ref_type = 'message'`,
		attachment.ID).Scan(&revokedAt); err != nil {
		t.Fatalf("load attachment ref: %v", err)
	}
	if !revokedAt.Valid {
		t.Fatal("message attachment ref was not revoked")
	}
	var deletedAt sql.NullString
	if err := env.database.QueryRow(
		`SELECT deleted_at FROM attachments WHERE id = ?`, attachment.ID).Scan(&deletedAt); err != nil {
		t.Fatalf("load attachment: %v", err)
	}
	if !deletedAt.Valid {
		t.Fatal("orphaned attachment was not tombstoned")
	}
	var refCount, protectedCount int
	if err := env.database.QueryRow(`
		SELECT b.ref_count, b.protected_ref_count
		FROM attachments a JOIN blobs b ON b.id = a.blob_id
		WHERE a.id = ?`, attachment.ID).Scan(&refCount, &protectedCount); err != nil {
		t.Fatalf("load blob counters: %v", err)
	}
	if refCount != 0 || protectedCount != 0 {
		t.Fatalf("blob counters after prune = %d/%d, want 0/0", refCount, protectedCount)
	}

	var dataJSON string
	if err := env.database.QueryRow(`
		SELECT data_json FROM events
		WHERE type = 'history.pruned' AND chat_id = ?
		ORDER BY seq DESC LIMIT 1`, saved.ID).Scan(&dataJSON); err != nil {
		t.Fatalf("load history event: %v", err)
	}
	var payload struct {
		ChatID string `json:"chat_id"`
		Count  int    `json:"count"`
		Year   int    `json:"year"`
	}
	if err := json.Unmarshal([]byte(dataJSON), &payload); err != nil {
		t.Fatalf("decode history event: %v", err)
	}
	if payload.ChatID != saved.ID || payload.Count != 2 || payload.Year != 2026 {
		t.Fatalf("unexpected history event payload: %s", dataJSON)
	}
	if events := historyEventCount(t, env, saved.ID); events != 1 {
		t.Fatalf("history.pruned events = %d, want 1", events)
	}

	// The year marker makes a second run a no-op.
	result, err = env.app.RunHistoryPrune(t.Context())
	if err != nil {
		t.Fatalf("second RunHistoryPrune: %v", err)
	}
	if !result.Skipped {
		t.Fatalf("second prune was not skipped: %+v", result)
	}
	if got := chatMessageCount(t, env, saved.ID); got != 10 {
		t.Fatalf("messages after second prune = %d, want 10", got)
	}
	if events := historyEventCount(t, env, saved.ID); events != 1 {
		t.Fatalf("history.pruned events after second run = %d, want 1", events)
	}
}

func TestHistoryPruneCoversAllChatTypes(t *testing.T) {
	clock := newFakeClock(time.Date(2026, 6, 1, 12, 0, 0, 0, time.UTC))
	env := newHistoryTestEnv(t, clock)
	token := historyAdminToken(t, env)
	bobID, _ := env.createActiveUser(token, "bob", "bob-password-123")

	saved := savedChat(t, env, token)
	status, data := createChat(t, env, token, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create direct = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)
	status, data = createChat(t, env, token, "group", "group", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create group = %d, body = %s", status, data)
	}
	group := decodeChat(t, data)

	base := time.Date(2026, 5, 1, 10, 0, 0, 0, time.UTC)
	for _, chat := range []chatView{saved, direct, group} {
		for i := 0; i < 11; i++ {
			sendHistoryMessage(t, env, token, chat.ID, "message", nil,
				base.Add(time.Duration(i)*time.Minute))
		}
	}
	result, err := env.app.RunHistoryPrune(t.Context())
	if err != nil {
		t.Fatalf("RunHistoryPrune: %v", err)
	}
	if result.Chats != 3 || result.DeletedMessages != 3 {
		t.Fatalf("unexpected all-chats result: %+v", result)
	}
	for _, chat := range []chatView{saved, direct, group} {
		if got := chatMessageCount(t, env, chat.ID); got != 10 {
			t.Fatalf("chat %s messages = %d, want 10", chat.ID, got)
		}
		if got := historyEventCount(t, env, chat.ID); got != 1 {
			t.Fatalf("chat %s history events = %d, want 1", chat.ID, got)
		}
	}
}

func TestHistoryPruneBoundaryEmptyAndExactlyTen(t *testing.T) {
	clock := newFakeClock(time.Date(2026, 6, 1, 12, 0, 0, 0, time.UTC))
	env := newHistoryTestEnv(t, clock)
	token := historyAdminToken(t, env)
	bobID, _ := env.createActiveUser(token, "bob", "bob-password-123")

	saved := savedChat(t, env, token) // no messages
	status, data := createChat(t, env, token, "group", "exactly-ten", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create group = %d, body = %s", status, data)
	}
	group := decodeChat(t, data)
	base := time.Date(2026, 5, 1, 10, 0, 0, 0, time.UTC)
	for i := 0; i < 10; i++ {
		sendHistoryMessage(t, env, token, group.ID, "message", nil,
			base.Add(time.Duration(i)*time.Minute))
	}

	result, err := env.app.RunHistoryPrune(t.Context())
	if err != nil {
		t.Fatalf("RunHistoryPrune: %v", err)
	}
	if result.Chats != 0 || result.DeletedMessages != 0 || result.Skipped {
		t.Fatalf("unexpected boundary result: %+v", result)
	}
	if got := chatMessageCount(t, env, saved.ID); got != 0 {
		t.Fatalf("empty chat messages = %d, want 0", got)
	}
	if got := chatMessageCount(t, env, group.ID); got != 10 {
		t.Fatalf("exactly-ten chat messages = %d, want 10", got)
	}
	for _, chat := range []chatView{saved, group} {
		if got := historyEventCount(t, env, chat.ID); got != 0 {
			t.Fatalf("unexpected history event for chat %s: %d", chat.ID, got)
		}
	}
	var year int
	if err := env.database.QueryRow(
		`SELECT history_pruned_year FROM settings WHERE id = 1`).Scan(&year); err != nil {
		t.Fatalf("read prune year: %v", err)
	}
	if year != 2026 {
		t.Fatalf("history_pruned_year = %d, want 2026", year)
	}
}

func TestHistoryPruneNewYearAndCatchUp(t *testing.T) {
	t.Run("new year after 31 December", func(t *testing.T) {
		clock := newFakeClock(time.Date(2026, 12, 31, 23, 59, 0, 0, time.UTC))
		env := newHistoryTestEnv(t, clock)
		token := historyAdminToken(t, env)
		saved := savedChat(t, env, token)
		base := time.Date(2026, 12, 1, 10, 0, 0, 0, time.UTC)
		for i := 0; i < 11; i++ {
			sendHistoryMessage(t, env, token, saved.ID, "message", nil,
				base.Add(time.Duration(i)*time.Minute))
		}
		// Simulate a successful run earlier in 2026.
		if _, err := env.database.Exec(
			`UPDATE settings SET history_pruned_year = 2026 WHERE id = 1`); err != nil {
			t.Fatalf("set prune year: %v", err)
		}
		result, err := env.app.RunHistoryPrune(t.Context())
		if err != nil {
			t.Fatalf("31.12 prune: %v", err)
		}
		if !result.Skipped || chatMessageCount(t, env, saved.ID) != 11 {
			t.Fatalf("31.12 prune must be a no-op: %+v", result)
		}

		clock.Set(time.Date(2027, 1, 1, 0, 0, 0, 0, time.UTC))
		result, err = env.app.RunHistoryPrune(t.Context())
		if err != nil {
			t.Fatalf("01.01 prune: %v", err)
		}
		if result.Skipped || result.Year != 2027 || result.DeletedMessages != 1 {
			t.Fatalf("unexpected 01.01 result: %+v", result)
		}
		if got := chatMessageCount(t, env, saved.ID); got != 10 {
			t.Fatalf("messages after 01.01 = %d, want 10", got)
		}
	})

	t.Run("startup catch-up", func(t *testing.T) {
		clock := newFakeClock(time.Date(2027, 3, 15, 9, 0, 0, 0, time.UTC))
		env := newHistoryTestEnv(t, clock)
		token := historyAdminToken(t, env)
		saved := savedChat(t, env, token)
		base := time.Date(2027, 1, 10, 10, 0, 0, 0, time.UTC)
		for i := 0; i < 11; i++ {
			sendHistoryMessage(t, env, token, saved.ID, "message", nil,
				base.Add(time.Duration(i)*time.Minute))
		}

		bgCtx, cancel := context.WithCancel(context.Background())
		env.app.StartBackground(bgCtx)
		defer func() {
			cancel()
			waitCtx, waitCancel := context.WithTimeout(context.Background(), 5*time.Second)
			defer waitCancel()
			if err := env.app.WaitBackground(waitCtx); err != nil {
				t.Errorf("WaitBackground: %v", err)
			}
		}()

		deadline := time.Now().Add(5 * time.Second)
		for {
			if chatMessageCount(t, env, saved.ID) == 10 {
				break
			}
			if time.Now().After(deadline) {
				t.Fatal("startup catch-up did not prune history")
			}
			time.Sleep(10 * time.Millisecond)
		}
		var year int
		if err := env.database.QueryRow(
			`SELECT history_pruned_year FROM settings WHERE id = 1`).Scan(&year); err != nil {
			t.Fatalf("read prune year: %v", err)
		}
		if year != 2027 {
			t.Fatalf("history_pruned_year after catch-up = %d, want 2027", year)
		}
	})
}

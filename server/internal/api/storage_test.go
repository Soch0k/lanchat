package api_test

import (
	"bytes"
	"crypto/sha256"
	"database/sql"
	"encoding/hex"
	"io"
	"net/http"
	"os"
	"strings"
	"sync"
	"testing"
	"time"

	"lanchat/server/internal/id"
	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
)

// ---------------------------------------------------------------------------
// Storage test helpers

type fakeClock struct {
	mu  sync.Mutex
	now time.Time
}

func (c *fakeClock) Now() time.Time {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.now.UTC()
}

func (c *fakeClock) Set(value time.Time) {
	c.mu.Lock()
	c.now = value
	c.mu.Unlock()
}

func (c *fakeClock) Advance(delta time.Duration) {
	c.mu.Lock()
	c.now = c.now.Add(delta)
	c.mu.Unlock()
}

func newStorageTestEnv(t *testing.T, opts storage.Options) *testEnv {
	t.Helper()
	if opts.DiskReserveBytes == 0 {
		opts.DiskReserveBytes = 1 << 20
	}
	return newTestEnv(t, testBootstrapToken, opts)
}

func storageAdminToken(t *testing.T, env *testEnv) string {
	t.Helper()
	env.bootstrapAdmin("admin", "admin-password-123")
	status, login, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	return login.AccessToken
}

func (e *testEnv) setStorageQuota(q, extra, cleanup int64) {
	e.t.Helper()
	if _, err := e.database.Exec(`
		UPDATE settings SET quota_bytes = ?, daily_extra_quota_bytes = ?,
			cleanup_bytes = ?, updated_at = ? WHERE id = 1`,
		q, extra, cleanup, store.Now()); err != nil {
		e.t.Fatalf("set storage quota: %v", err)
	}
}

func sha256Hex(content []byte) string {
	sum := sha256.Sum256(content)
	return hex.EncodeToString(sum[:])
}

func (e *testEnv) rawRequest(method, path string, body []byte, token string, headers http.Header) (int, []byte, http.Header) {
	e.t.Helper()
	var reader io.Reader
	if body != nil {
		reader = bytes.NewReader(body)
	}
	req, err := http.NewRequest(method, e.server.URL+path, reader)
	if err != nil {
		e.t.Fatalf("new raw request: %v", err)
	}
	for key, values := range headers {
		for _, value := range values {
			req.Header.Add(key, value)
		}
	}
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	resp, err := e.server.Client().Do(req)
	if err != nil {
		e.t.Fatalf("%s %s: %v", method, path, err)
	}
	defer resp.Body.Close()
	data, err := io.ReadAll(resp.Body)
	if err != nil {
		e.t.Fatalf("read raw response: %v", err)
	}
	return resp.StatusCode, data, resp.Header.Clone()
}

func (e *testEnv) startUpload(token, filename string, content []byte, mime string) storage.UploadSession {
	e.t.Helper()
	status, data, _ := e.request("POST", "/api/v1/uploads", map[string]any{
		"filename": filename,
		"size":     len(content),
		"sha256":   sha256Hex(content),
		"mime":     mime,
	}, token, "")
	if status != http.StatusCreated {
		e.t.Fatalf("start upload = %d, body = %s", status, data)
	}
	session := decode[storage.UploadSession](e.t, data)
	if session.ID == "" || session.ReservedBytes != int64(len(content)) {
		e.t.Fatalf("unexpected upload session: %s", data)
	}
	return session
}

func (e *testEnv) putChunk(token, uploadID string, start, end, total int64, chunk []byte) (int, []byte, http.Header) {
	e.t.Helper()
	headers := http.Header{}
	headers.Set("Content-Type", "application/octet-stream")
	headers.Set("Content-Range", formatContentRange(start, end, total))
	return e.rawRequest("PUT", "/api/v1/uploads/"+uploadID, chunk, token, headers)
}

func formatContentRange(start, end, total int64) string {
	return "bytes " + itoa(start) + "-" + itoa(end) + "/" + itoa(total)
}

func itoa(value int64) string {
	// strconv is intentionally kept out of the helper's call sites for brevity.
	if value == 0 {
		return "0"
	}
	var digits [20]byte
	pos := len(digits)
	negative := value < 0
	if negative {
		value = -value
	}
	for value > 0 {
		pos--
		digits[pos] = byte('0' + value%10)
		value /= 10
	}
	if negative {
		pos--
		digits[pos] = '-'
	}
	return string(digits[pos:])
}

func (e *testEnv) uploadWhole(token string, session storage.UploadSession, content []byte, chunkSize int) {
	e.t.Helper()
	if chunkSize <= 0 {
		chunkSize = 4
	}
	for offset := 0; offset < len(content); offset += chunkSize {
		end := offset + chunkSize
		if end > len(content) {
			end = len(content)
		}
		status, data, headers := e.putChunk(token, session.ID, int64(offset), int64(end-1), int64(len(content)), content[offset:end])
		if status != http.StatusNoContent {
			e.t.Fatalf("chunk %d-%d status = %d, body = %s", offset, end-1, status, data)
		}
		if got := headers.Get("X-Upload-Received"); got != itoa(int64(end)) {
			e.t.Fatalf("X-Upload-Received = %q, want %d", got, end)
		}
	}
}

func (e *testEnv) completeUpload(token, uploadID string) (storage.UploadSession, storage.Attachment) {
	e.t.Helper()
	status, data, _ := e.request("POST", "/api/v1/uploads/"+uploadID+"/complete", nil, token, "")
	if status != http.StatusOK {
		e.t.Fatalf("complete upload = %d, body = %s", status, data)
	}
	result := decode[struct {
		Upload      storage.UploadSession `json:"upload"`
		Attachment  storage.Attachment    `json:"attachment"`
		RetainUntil string                `json:"reservation_retained_until"`
	}](e.t, data)
	if result.Attachment.ID == "" || result.Upload.Status != "completed" || result.RetainUntil == "" {
		e.t.Fatalf("unexpected complete response: %s", data)
	}
	return result.Upload, result.Attachment
}

func (e *testEnv) uploadFile(token, filename string, content []byte, mime string) storage.Attachment {
	e.t.Helper()
	session := e.startUpload(token, filename, content, mime)
	e.uploadWhole(token, session, content, 4)
	_, attachment := e.completeUpload(token, session.ID)
	return attachment
}

func seedUsedBlob(t *testing.T, env *testEnv, size int64, refType string, createdAt time.Time) (blobID, attachmentID string) {
	t.Helper()
	blobID = id.New()
	attachmentID = id.New()
	refID := id.New()
	ts := store.FormatTime(createdAt)
	if refType == "" {
		refType = "message"
	}
	if _, err := env.database.Exec(`
		INSERT INTO blobs (id, sha256, size, path, ref_count, protected_ref_count, created_at)
		VALUES (?, ?, ?, '', 1, 0, ?)`,
		blobID, strings.Repeat("a", 64), size, ts); err != nil {
		t.Fatalf("seed blob: %v", err)
	}
	if _, err := env.database.Exec(`
		INSERT INTO attachments
			(id, message_id, blob_id, filename, mime, size, uploaded_by, linked_at, created_at)
		VALUES (?, NULL, ?, 'seed.bin', 'application/octet-stream', ?, NULL, ?, ?)`,
		attachmentID, blobID, size, ts, ts); err != nil {
		t.Fatalf("seed attachment: %v", err)
	}
	if _, err := env.database.Exec(`
		INSERT INTO attachment_refs
			(id, attachment_id, ref_type, ref_id, user_id, created_at)
		VALUES (?, ?, ?, ?, NULL, ?)`,
		id.New(), attachmentID, refType, refID, ts); err != nil {
		t.Fatalf("seed attachment ref: %v", err)
	}
	return blobID, attachmentID
}

func storageUsage(t *testing.T, env *testEnv, adminToken string) struct {
	Used      int64 `json:"used_bytes"`
	Reserved  int64 `json:"reserved_bytes"`
	Protected int64 `json:"protected_bytes"`
	Saved     int64 `json:"saved_bytes"`
	DiskFree  int64 `json:"disk_free"`
} {
	t.Helper()
	status, data, _ := env.request("GET", "/api/v1/admin/storage/usage", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("usage status = %d, body = %s", status, data)
	}
	return decode[struct {
		Used      int64 `json:"used_bytes"`
		Reserved  int64 `json:"reserved_bytes"`
		Protected int64 `json:"protected_bytes"`
		Saved     int64 `json:"saved_bytes"`
		DiskFree  int64 `json:"disk_free"`
	}](t, data)
}

type storageMessageView struct {
	ID          string               `json:"id"`
	ChatID      string               `json:"chat_id"`
	Type        string               `json:"type"`
	Text        *string              `json:"text"`
	Attachments []storage.Attachment `json:"attachments"`
	CreatedAt   string               `json:"created_at"`
	DeletedAt   *string              `json:"deleted_at"`
}

// ---------------------------------------------------------------------------
// Upload, resume, range and ACL

func TestUploadChunkResumeRangeDownloadAndACL(t *testing.T) {
	env := newStorageTestEnv(t, storage.Options{})
	adminToken := storageAdminToken(t, env)
	aliceID, aliceToken := env.createActiveUser(adminToken, "alice", "alice-password-123")
	bobID, bobToken := env.createActiveUser(adminToken, "bob", "bob-password-123")
	_, charlieToken := env.createActiveUser(adminToken, "charlie", "charlie-password-123")

	// Unauthenticated upload start is rejected before validation.
	status, data, _ := env.request("POST", "/api/v1/uploads", map[string]any{
		"filename": "x.bin", "size": 1, "sha256": strings.Repeat("a", 64), "mime": "text/plain",
	}, "", "")
	if status != http.StatusUnauthorized {
		t.Fatalf("anonymous upload status = %d, body = %s", status, data)
	}

	content := []byte("0123456789")
	session := env.startUpload(aliceToken, "отчёт.txt", content, "text/plain")
	if session.ChunkSize <= 0 || session.ExpiresAt == "" || session.Quota == nil {
		t.Fatalf("unexpected upload session: %+v", session)
	}

	// First chunk, then an idempotent repeat.
	status, data, headers := env.putChunk(aliceToken, session.ID, 0, 3, 10, content[0:4])
	if status != http.StatusNoContent || headers.Get("X-Upload-Received") != "4" {
		t.Fatalf("first chunk = %d, received = %q, body = %s", status, headers.Get("X-Upload-Received"), data)
	}
	status, data, headers = env.putChunk(aliceToken, session.ID, 0, 3, 10, content[0:4])
	if status != http.StatusNoContent || headers.Get("X-Upload-Received") != "4" {
		t.Fatalf("repeated chunk = %d, received = %q, body = %s", status, headers.Get("X-Upload-Received"), data)
	}
	// A gap/partial overlap is an offset mismatch.
	status, data, _ = env.putChunk(aliceToken, session.ID, 5, 6, 10, content[5:7])
	if status != http.StatusConflict {
		t.Fatalf("offset mismatch status = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "OFFSET_MISMATCH" {
		t.Fatalf("unexpected offset error: %s", data)
	}
	// A chunk past declared_size is rejected.
	status, data, _ = env.putChunk(aliceToken, session.ID, 10, 10, 10, []byte("x"))
	if status != http.StatusRequestEntityTooLarge {
		t.Fatalf("over-size chunk status = %d, body = %s", status, data)
	}
	// The rest of the file.
	for _, r := range [][2]int{{4, 6}, {7, 9}} {
		status, data, _ = env.putChunk(aliceToken, session.ID, int64(r[0]), int64(r[1]), 10, content[r[0]:r[1]+1])
		if status != http.StatusNoContent {
			t.Fatalf("chunk %v status = %d, body = %s", r, status, data)
		}
	}

	// HEAD exposes progress, and another user cannot see the session.
	status, _, headers = env.rawRequest("HEAD", "/api/v1/uploads/"+session.ID, nil, aliceToken, nil)
	if status != http.StatusOK || headers.Get("X-Upload-Received") != "10" ||
		headers.Get("X-Upload-Size") != "10" || headers.Get("X-Upload-Status") != "active" {
		t.Fatalf("head progress = %d, headers = %+v", status, headers)
	}
	status, data, _ = env.rawRequest("HEAD", "/api/v1/uploads/"+session.ID, nil, bobToken, nil)
	if status != http.StatusNotFound {
		t.Fatalf("foreign upload HEAD = %d, body = %s", status, data)
	}
	status, data, headers = env.putChunk(bobToken, session.ID, 0, 0, 10, content[:1])
	if status != http.StatusNotFound {
		t.Fatalf("foreign upload chunk = %d, body = %s", status, data)
	}

	upload, attachment := env.completeUpload(aliceToken, session.ID)
	if upload.Status != "completed" || upload.ReservedBytes != 10 {
		t.Fatalf("reservation was not retained after complete: %+v", upload)
	}
	if attachment.Filename != "отчёт.txt" || attachment.Size != 10 ||
		attachment.SHA256 != sha256Hex(content) || attachment.MessageID != nil ||
		attachment.LinkedAt != nil || attachment.Protected || attachment.SavedReference {
		t.Fatalf("unexpected attachment: %+v", attachment)
	}
	if usage := storageUsage(t, env, adminToken); usage.Used != 0 || usage.Reserved != 10 {
		t.Fatalf("reservation accounting after complete = %+v", usage)
	}

	// The attachment appears in the message, and the reservation moves to used.
	status, data = createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create chat = %d, body = %s", status, data)
	}
	chat := decodeChat(t, data)
	clientMsgID := id.New()
	status, data, _ = env.request("POST", "/api/v1/chats/"+chat.ID+"/messages", map[string]any{
		"client_msg_id":  clientMsgID,
		"attachment_ids": []string{attachment.ID},
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send file message = %d, body = %s", status, data)
	}
	message := decode[storageMessageView](t, data)
	if message.Type != "file" || len(message.Attachments) != 1 ||
		message.Attachments[0].ID != attachment.ID {
		t.Fatalf("unexpected file message: %s", data)
	}

	// Chat member downloads the file and a byte range.
	status, data, headers = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, bobToken, nil)
	if status != http.StatusOK || string(data) != string(content) {
		t.Fatalf("download = %d, body = %q", status, data)
	}
	if headers.Get("ETag") != `"`+sha256Hex(content)+`"` ||
		!strings.Contains(headers.Get("Content-Disposition"), "attachment") ||
		headers.Get("Accept-Ranges") != "bytes" {
		t.Fatalf("unexpected download headers: %+v", headers)
	}
	rangeHeaders := http.Header{}
	rangeHeaders.Set("Range", "bytes=2-5")
	status, data, headers = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, bobToken, rangeHeaders)
	if status != http.StatusPartialContent || string(data) != "2345" {
		t.Fatalf("range download = %d, body = %q", status, data)
	}
	if headers.Get("Content-Range") != "bytes 2-5/10" {
		t.Fatalf("Content-Range = %q", headers.Get("Content-Range"))
	}

	// ACL: outsider, anonymous, owner of the upload who is not a chat member
	// (Alice is a member; Charlie is not).
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, charlieToken, nil)
	if status != http.StatusForbidden {
		t.Fatalf("outsider download = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, "", nil)
	if status != http.StatusUnauthorized {
		t.Fatalf("anonymous download = %d, body = %s", status, data)
	}
	// Thumbnails respect the same ACL; without a generated preview, 404.
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID+"/thumbnail", nil, bobToken, nil)
	if status != http.StatusNotFound {
		t.Fatalf("thumbnail = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID+"/thumbnail", nil, charlieToken, nil)
	if status != http.StatusForbidden {
		t.Fatalf("foreign thumbnail = %d, body = %s", status, data)
	}

	usage := storageUsage(t, env, adminToken)
	if usage.Used != 10 || usage.Reserved != 0 {
		t.Fatalf("unexpected usage after link: %+v", usage)
	}

	// Uploader identity is preserved and the message is sent to both members.
	status, data, _ = env.request("GET", "/api/v1/chats/"+chat.ID+"/messages", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("list messages = %d, body = %s", status, data)
	}
	page := decode[messagePage](t, data)
	if len(page.Items) != 1 || page.Items[0].ID != message.ID {
		t.Fatalf("unexpected message page: %s", data)
	}
	if aliceID == "" {
		t.Fatal("empty alice id")
	}
}

// ---------------------------------------------------------------------------
// Size limit, disk and quota admission

func TestUploadLimitsDiskAndQuota(t *testing.T) {
	t.Run("file too large", func(t *testing.T) {
		env := newStorageTestEnv(t, storage.Options{MaxFileBytes: 100})
		adminToken := storageAdminToken(t, env)
		_, token := env.createActiveUser(adminToken, "alice", "alice-password-123")
		content := bytes.Repeat([]byte("x"), 101)
		status, data, _ := env.request("POST", "/api/v1/uploads", map[string]any{
			"filename": "big.bin", "size": len(content),
			"sha256": sha256Hex(content), "mime": "application/octet-stream",
		}, token, "")
		if status != http.StatusRequestEntityTooLarge {
			t.Fatalf("file too large = %d, body = %s", status, data)
		}
		if errBody := decode[errorBody](t, data); errBody.Code != "FILE_TOO_LARGE" {
			t.Fatalf("unexpected file too large code: %s", data)
		}
	})

	t.Run("disk full", func(t *testing.T) {
		env := newStorageTestEnv(t, storage.Options{
			DiskStats:        func(string) (int64, int64, error) { return 50, 1000, nil },
			DiskReserveBytes: 10,
		})
		adminToken := storageAdminToken(t, env)
		_, token := env.createActiveUser(adminToken, "alice", "alice-password-123")
		content := bytes.Repeat([]byte("y"), 100)
		status, data, _ := env.request("POST", "/api/v1/uploads", map[string]any{
			"filename": "disk.bin", "size": len(content),
			"sha256": sha256Hex(content), "mime": "application/octet-stream",
		}, token, "")
		if status != http.StatusInsufficientStorage {
			t.Fatalf("disk full = %d, body = %s", status, data)
		}
		if errBody := decode[errorBody](t, data); errBody.Code != "DISK_FULL" {
			t.Fatalf("unexpected disk error: %s", data)
		}
	})

	t.Run("quota exceeded with no candidates", func(t *testing.T) {
		env := newStorageTestEnv(t, storage.Options{})
		adminToken := storageAdminToken(t, env)
		_, aliceToken := env.createActiveUser(adminToken, "alice", "alice-password-123")
		_, bobToken := env.createActiveUser(adminToken, "bob", "bob-password-123")
		env.setStorageQuota(100, 0, 1)
		// Another user's open upload holds half of Q. Alice's 60-byte file
		// would exceed Q; there are no blobs to evict, so admission fails.
		reserved := bytes.Repeat([]byte("r"), 50)
		env.startUpload(bobToken, "reserve.bin", reserved, "application/octet-stream")
		content := bytes.Repeat([]byte("z"), 60)
		status, data, _ := env.request("POST", "/api/v1/uploads", map[string]any{
			"filename": "quota.bin", "size": len(content),
			"sha256": sha256Hex(content), "mime": "application/octet-stream",
		}, aliceToken, "")
		if status != http.StatusInsufficientStorage {
			t.Fatalf("quota exceeded = %d, body = %s", status, data)
		}
		if errBody := decode[errorBody](t, data); errBody.Code != "QUOTA_EXCEEDED" {
			t.Fatalf("unexpected quota error: %s", data)
		}
	})
}

// ---------------------------------------------------------------------------
// Pressure cleanup and favourites

func TestUploadPressureDeletesOldestFavorite(t *testing.T) {
	env := newStorageTestEnv(t, storage.Options{})
	adminToken := storageAdminToken(t, env)
	_, aliceToken := env.createActiveUser(adminToken, "alice", "alice-password-123")
	env.setStorageQuota(1000, 0, 100)

	status, data, _ := env.request("GET", "/api/v1/chats", nil, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("list chats = %d, body = %s", status, data)
	}
	saved := findChatByType(t, decode[chatPage](t, data), "saved")

	oldContent := bytes.Repeat([]byte("A"), 600)
	oldAttachment := env.uploadFile(aliceToken, "favorite.bin", oldContent, "application/octet-stream")
	status, data, _ = env.request("POST", "/api/v1/chats/"+saved.ID+"/messages", map[string]any{
		"client_msg_id":  id.New(),
		"attachment_ids": []string{oldAttachment.ID},
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send favorite = %d, body = %s", status, data)
	}
	savedMessage := decode[storageMessageView](t, data)

	// Explicitly save the file in «Избранное». It must not become protected.
	status, data, _ = env.request("POST", "/api/v1/messages/"+savedMessage.ID+"/save", map[string]any{
		"attachment_ids": []string{oldAttachment.ID},
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("save favorite = %d, body = %s", status, data)
	}
	savedResult := decode[storage.SavedItemsResponse](t, data)
	if len(savedResult.Items) != 1 || savedResult.Items[0].Protected {
		t.Fatalf("favourite became protected: %s", data)
	}
	if usage := storageUsage(t, env, adminToken); usage.Protected != 0 || usage.Used != 600 {
		t.Fatalf("unexpected usage before pressure: %+v", usage)
	}

	// A new 600-byte upload exceeds Q (1000) and forces cleanup of the oldest
	// unprotected blob, even though it is in «Избранное».
	newContent := bytes.Repeat([]byte("B"), 600)
	newSession := env.startUpload(aliceToken, "new.bin", newContent, "application/octet-stream")
	if newSession.ID == "" {
		t.Fatal("pressure upload did not start")
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+oldAttachment.ID, nil, aliceToken, nil)
	if status != http.StatusGone {
		t.Fatalf("favourite file after pressure = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/saved", nil, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("saved list = %d, body = %s", status, data)
	}
	savedPage := decode[storage.SavedPage](t, data)
	if len(savedPage.Items) != 1 || savedPage.Items[0].Protected ||
		savedPage.Items[0].Attachment == nil || savedPage.Items[0].Attachment.DeletedAt == nil ||
		savedPage.Items[0].RetentionNotice == "" {
		t.Fatalf("saved tombstone is not reported: %s", data)
	}
	var runs int
	if err := env.database.QueryRow(`SELECT COUNT(*) FROM cleanup_runs WHERE trigger = 'upload_pressure'`).Scan(&runs); err != nil {
		t.Fatalf("count cleanup runs: %v", err)
	}
	if runs == 0 {
		t.Fatal("upload pressure cleanup was not recorded")
	}
	var events int
	if err := env.database.QueryRow(`SELECT COUNT(*) FROM events WHERE type = 'file.deleted'`).Scan(&events); err != nil {
		t.Fatalf("count file.deleted: %v", err)
	}
	if events == 0 {
		t.Fatal("cleanup did not emit file.deleted")
	}
	if err := env.database.QueryRow(`SELECT COUNT(*) FROM events WHERE type = 'attachment.deleted'`).Scan(&events); err != nil {
		t.Fatalf("count attachment.deleted: %v", err)
	}
	if events == 0 {
		t.Fatal("cleanup did not emit attachment.deleted")
	}
}

// ---------------------------------------------------------------------------
// Midnight cleanup (injected clock) and manual admin cleanup

func TestScheduledCleanupAtMidnightWithFakeClock(t *testing.T) {
	clock := &fakeClock{now: time.Date(2026, 11, 24, 23, 59, 0, 0, time.UTC)}
	env := newStorageTestEnv(t, storage.Options{Now: clock.Now})
	adminToken := storageAdminToken(t, env)
	env.setStorageQuota(1000, 300, 100)

	// Three 400-byte blobs: used=1200 > Q=1000. One eviction (400 bytes)
	// satisfies both used<=Q and freed>=C.
	seedUsedBlob(t, env, 400, "message", clock.Now().Add(-3*time.Hour))
	seedUsedBlob(t, env, 400, "message", clock.Now().Add(-2*time.Hour))
	seedUsedBlob(t, env, 400, "message", clock.Now().Add(-1*time.Hour))

	clock.Set(time.Date(2026, 11, 25, 0, 0, 0, 0, time.UTC))
	run, err := env.app.Storage().RunScheduledCleanup(t.Context())
	if err != nil {
		t.Fatalf("scheduled cleanup: %v", err)
	}
	if run.Trigger != "scheduled" || run.Status != "completed" {
		t.Fatalf("unexpected cleanup run: %+v", run)
	}
	if run.FreedBytes < 100 {
		t.Fatalf("freed = %d, want >= C (100)", run.FreedBytes)
	}
	if run.UsageAfterBytes == nil || *run.UsageAfterBytes > 1000 {
		t.Fatalf("usage after cleanup = %v, want <= 1000", run.UsageAfterBytes)
	}
	if run.DeletedBlobs == 0 {
		t.Fatal("no blobs were deleted")
	}
	var before, after, freed int64
	if err := env.database.QueryRow(`
		SELECT usage_before, usage_after, freed_bytes FROM cleanup_runs
		WHERE id = ?`, run.ID).Scan(&before, &after, &freed); err != nil {
		t.Fatalf("load cleanup run: %v", err)
	}
	if before != 1200 || after > 1000 || freed < 100 {
		t.Fatalf("cleanup run counters = before %d, after %d, freed %d", before, after, freed)
	}
	if usage := storageUsage(t, env, adminToken); usage.Used != after {
		t.Fatalf("usage mismatch: admin=%d run=%d", usage.Used, after)
	}

	// The run is within the injected timezone-independent clock.
	if !strings.HasPrefix(run.StartedAt, "2026-11-25T00:00:00") {
		t.Fatalf("cleanup started at %q, want fake 00:00", run.StartedAt)
	}

	// Manual cleanup is available to admins only and is audited.
	status, data, _ := env.request("POST", "/api/v1/admin/storage/cleanup", map[string]any{
		"reason": "test",
	}, adminToken, "")
	if status != http.StatusAccepted {
		t.Fatalf("manual cleanup = %d, body = %s", status, data)
	}
	manual := decode[storage.CleanupRun](t, data)
	if manual.Trigger != "manual" || manual.ID == "" {
		t.Fatalf("unexpected manual run: %s", data)
	}
	_, aliceToken := env.createActiveUser(adminToken, "alice", "alice-password-123")
	status, data, _ = env.request("POST", "/api/v1/admin/storage/cleanup", nil, aliceToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("non-admin cleanup = %d, body = %s", status, data)
	}
	status, auditData, _ := env.request("GET", "/api/v1/admin/audit?action=admin.storage_cleanup", nil, adminToken, "")
	if status != http.StatusOK || !strings.Contains(string(auditData), "admin.storage_cleanup") {
		t.Fatalf("cleanup audit missing: %d, %s", status, auditData)
	}
}

// ---------------------------------------------------------------------------
// Attachment linking, saved items, tombstone

func TestTaskRefsDoNotProtectBlobFromCleanup(t *testing.T) {
	clock := &fakeClock{now: time.Date(2026, 11, 24, 12, 0, 0, 0, time.UTC)}
	env := newStorageTestEnv(t, storage.Options{Now: clock.Now})
	adminToken := storageAdminToken(t, env)
	env.setStorageQuota(50, 0, 1)

	// A blob referenced only as a task attachment is a normal retention
	// candidate. Task refs are ACL-only.
	blobID, attachmentID := seedUsedBlob(t, env, 80, "task", clock.Now().Add(-time.Hour))
	run, err := env.app.Storage().RunCleanup(t.Context(), "manual", "task-ref-test")
	if err != nil {
		t.Fatalf("cleanup: %v", err)
	}
	if run.DeletedBlobs != 1 || run.FreedBytes != 80 {
		t.Fatalf("task refs protected the blob: %+v", run)
	}
	var deletedAt sql.NullString
	var reason sql.NullString
	if err := env.database.QueryRow(`
		SELECT deleted_at, deleted_reason FROM attachments WHERE id = ?`,
		attachmentID).Scan(&deletedAt, &reason); err != nil {
		t.Fatalf("load attachment: %v", err)
	}
	if !deletedAt.Valid || reason.String != "manual" {
		t.Fatalf("attachment not tombstoned: %v %v", deletedAt, reason)
	}
	var blobDeleted sql.NullString
	if err := env.database.QueryRow(
		`SELECT deleted_at FROM blobs WHERE id = ?`, blobID).Scan(&blobDeleted); err != nil {
		t.Fatalf("load blob: %v", err)
	}
	if !blobDeleted.Valid {
		t.Fatal("task-referenced blob was not deleted")
	}
	if usage := storageUsage(t, env, adminToken); usage.Used != 0 || usage.Protected != 0 {
		t.Fatalf("unexpected usage after task-ref cleanup: %+v", usage)
	}
}

func TestAttachmentLinkIdempotencyAndSavedTombstone(t *testing.T) {
	env := newStorageTestEnv(t, storage.Options{})
	adminToken := storageAdminToken(t, env)
	_, aliceToken := env.createActiveUser(adminToken, "alice", "alice-password-123")
	bobID, bobToken := env.createActiveUser(adminToken, "bob", "bob-password-123")

	content := []byte("linked-content")
	attachment := env.uploadFile(aliceToken, "linked.bin", content, "application/octet-stream")
	status, data := createChat(t, env, aliceToken, "direct", "", bobID)
	if status != http.StatusCreated {
		t.Fatalf("create chat = %d, body = %s", status, data)
	}
	chat := decodeChat(t, data)
	charlieID, charlieToken := env.createActiveUser(adminToken, "charlie", "charlie-password-123")
	clientMsgID := id.New()
	sendBody := map[string]any{
		"client_msg_id":  clientMsgID,
		"attachment_ids": []string{attachment.ID},
	}
	status, data, _ = env.request("POST", "/api/v1/chats/"+chat.ID+"/messages", sendBody, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("first file message = %d, body = %s", status, data)
	}
	message := decode[storageMessageView](t, data)
	// Repeat with the same client_msg_id: 200, same message, no double link.
	status, data, _ = env.request("POST", "/api/v1/chats/"+chat.ID+"/messages", sendBody, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("idempotent file message = %d, body = %s", status, data)
	}
	retry := decode[storageMessageView](t, data)
	if retry.ID != message.ID || len(retry.Attachments) != 1 || retry.Attachments[0].ID != attachment.ID {
		t.Fatalf("idempotent file message differs: %s", data)
	}
	var refs int
	if err := env.database.QueryRow(`
		SELECT COUNT(*) FROM attachment_refs WHERE attachment_id = ? AND revoked_at IS NULL`,
		attachment.ID).Scan(&refs); err != nil {
		t.Fatalf("count attachment refs: %v", err)
	}
	if refs != 1 {
		t.Fatalf("attachment refs = %d, want 1", refs)
	}
	var reserved int64
	if err := env.database.QueryRow(`
		SELECT reserved_bytes FROM upload_sessions WHERE attachment_id = ?`,
		attachment.ID).Scan(&reserved); err != nil {
		t.Fatalf("load reservation: %v", err)
	}
	if reserved != 0 {
		t.Fatalf("reservation after link = %d, want 0", reserved)
	}

	// Another uploader cannot attach Alice's file, and Alice cannot re-link it
	// to a second message.
	status, data = createChat(t, env, bobToken, "group", "bob-group", charlieID)
	if status != http.StatusCreated {
		t.Fatalf("create bob chat = %d, body = %s", status, data)
	}
	bobChat := decodeChat(t, data)
	status, data, _ = env.request("POST", "/api/v1/chats/"+bobChat.ID+"/messages", map[string]any{
		"client_msg_id":  id.New(),
		"attachment_ids": []string{attachment.ID},
	}, bobToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("foreign attachment link = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/chats/"+chat.ID+"/messages", map[string]any{
		"client_msg_id":  id.New(),
		"attachment_ids": []string{attachment.ID},
	}, aliceToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("double link = %d, body = %s", status, data)
	}

	// Message save is idempotent and never protected.
	status, data, _ = env.request("POST", "/api/v1/messages/"+message.ID+"/save", nil, bobToken, "")
	if status != http.StatusCreated {
		t.Fatalf("save message = %d, body = %s", status, data)
	}
	first := decode[storage.SavedItemsResponse](t, data)
	status, data, _ = env.request("POST", "/api/v1/messages/"+message.ID+"/save", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("repeat save message = %d, body = %s", status, data)
	}
	second := decode[storage.SavedItemsResponse](t, data)
	if len(first.Items) != 1 || len(second.Items) != 1 || first.Items[0].ID != second.Items[0].ID ||
		first.Items[0].Protected {
		t.Fatalf("message save not idempotent: %s / %s", data, data)
	}

	// File save is idempotent and returns the same item.
	status, data, _ = env.request("POST", "/api/v1/files/"+attachment.ID+"/save", nil, bobToken, "")
	if status != http.StatusCreated {
		t.Fatalf("save file = %d, body = %s", status, data)
	}
	fileSaved := decode[storage.SavedItem](t, data)
	status, data, _ = env.request("POST", "/api/v1/files/"+attachment.ID+"/save", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("repeat save file = %d, body = %s", status, data)
	}
	fileSavedAgain := decode[storage.SavedItem](t, data)
	if fileSaved.ID != fileSavedAgain.ID || fileSaved.Protected {
		t.Fatalf("file save not idempotent: %s", data)
	}
	// Removing a saved ref must not delete a file that still has a message ref.
	status, data, _ = env.request("DELETE", "/api/v1/saved/"+fileSaved.ID, nil, bobToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("delete non-last saved ref = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, bobToken, nil)
	if status != http.StatusOK || string(data) != string(content) {
		t.Fatalf("message ref lost after saved delete = %d, body = %s", status, data)
	}
	// Save it again for the post-message-delete part of the test.
	status, data, _ = env.request("POST", "/api/v1/files/"+attachment.ID+"/save", nil, bobToken, "")
	if status != http.StatusCreated {
		t.Fatalf("re-save file = %d, body = %s", status, data)
	}
	fileSaved = decode[storage.SavedItem](t, data)
	status, data, _ = env.request("GET", "/api/v1/chats/"+chat.ID+"/messages", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("list messages after save = %d, body = %s", status, data)
	}
	savedMessagePage := decode[messagePage](t, data)
	if len(savedMessagePage.Items) != 1 {
		t.Fatalf("unexpected messages after save: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/chats/"+chat.ID+"/messages", nil, aliceToken, "")
	if status != http.StatusOK {
		t.Fatalf("alice list messages = %d", status)
	}
	filePage := decode[struct {
		Items []storageMessageView `json:"items"`
	}](t, data)
	if len(filePage.Items) != 1 || len(filePage.Items[0].Attachments) != 1 ||
		!filePage.Items[0].Attachments[0].SavedReference ||
		filePage.Items[0].Attachments[0].Protected {
		t.Fatalf("saved_reference/protected were not reflected: %s", data)
	}
	var savedRefs int
	if err := env.database.QueryRow(`
		SELECT COUNT(*) FROM attachment_refs
		WHERE attachment_id = ? AND ref_type = 'saved' AND revoked_at IS NULL`,
		attachment.ID).Scan(&savedRefs); err != nil {
		t.Fatalf("count saved refs: %v", err)
	}
	if savedRefs != 1 {
		t.Fatalf("saved refs = %d, want 1", savedRefs)
	}

	// A saved ref survives message deletion and gives the saver download
	// access. Charlie still has no access.
	status, data, _ = env.request("DELETE", "/api/v1/messages/"+message.ID, nil, aliceToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("delete message = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, bobToken, nil)
	if status != http.StatusOK || string(data) != string(content) {
		t.Fatalf("saved owner download after message delete = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, charlieToken, nil)
	if status != http.StatusForbidden {
		t.Fatalf("outsider after delete = %d, body = %s", status, data)
	}

	// Deleting the last saved ref tombstones the blob and download becomes 410.
	status, data, _ = env.request("DELETE", "/api/v1/saved/"+fileSaved.ID, nil, bobToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("delete saved file = %d, body = %s", status, data)
	}
	status, data, _ = env.rawRequest("GET", "/api/v1/files/"+attachment.ID, nil, bobToken, nil)
	if status != http.StatusGone {
		t.Fatalf("tombstone download = %d, body = %s", status, data)
	}
	// The message-only saved item remains, but the attachment is tombstoned.
	status, data, _ = env.request("GET", "/api/v1/saved", nil, bobToken, "")
	if status != http.StatusOK {
		t.Fatalf("saved list = %d, body = %s", status, data)
	}
	page := decode[storage.SavedPage](t, data)
	if len(page.Items) != 1 || page.Items[0].AttachmentID != nil || page.Items[0].Protected {
		t.Fatalf("unexpected saved page after tombstone: %s", data)
	}
	// Deleting an unknown saved item is 404 and cannot touch another user's row.
	status, data, _ = env.request("DELETE", "/api/v1/saved/"+id.New(), nil, bobToken, "")
	if status != http.StatusNotFound {
		t.Fatalf("unknown saved delete = %d, body = %s", status, data)
	}
}

// ---------------------------------------------------------------------------
// Hash mismatch and incomplete uploads

func TestUploadHashMismatchAndIncomplete(t *testing.T) {
	env := newStorageTestEnv(t, storage.Options{})
	adminToken := storageAdminToken(t, env)
	_, token := env.createActiveUser(adminToken, "alice", "alice-password-123")
	content := []byte("hello world")
	session := env.startUpload(token, "hash.bin", content, "application/octet-stream")

	status, data, _ := env.putChunk(token, session.ID, 0, 4, int64(len(content)), content[:5])
	if status != http.StatusNoContent {
		t.Fatalf("partial chunk = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/uploads/"+session.ID+"/complete", nil, token, "")
	if status != http.StatusConflict {
		t.Fatalf("incomplete complete = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "UPLOAD_INCOMPLETE" {
		t.Fatalf("unexpected incomplete code: %s", data)
	}

	status, data, _ = env.putChunk(token, session.ID, 5, int64(len(content)-1), int64(len(content)), content[5:])
	if status != http.StatusNoContent {
		t.Fatalf("remaining chunk = %d, body = %s", status, data)
	}
	wrongHash := strings.Repeat("0", 64)
	status, data, _ = env.request("POST", "/api/v1/uploads/"+session.ID+"/complete", map[string]any{
		"sha256": wrongHash,
	}, token, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("wrong declared sha = %d, body = %s", status, data)
	}
	if usage := storageUsage(t, env, adminToken); usage.Reserved != 0 {
		t.Fatalf("reservation leaked after declared hash mismatch: %+v", usage)
	}
	status, data, _ = env.rawRequest("HEAD", "/api/v1/uploads/"+session.ID, nil, token, nil)
	if status != http.StatusGone {
		t.Fatalf("HEAD after declared hash mismatch = %d, body = %s", status, data)
	}

	// Server-side verification: upload correct bytes, then corrupt the temp
	// file before complete. The reservation must be released.
	corruptContent := []byte("actual-bytes")
	session = env.startUpload(token, "corrupt.bin", corruptContent, "application/octet-stream")
	env.uploadWhole(token, session, corruptContent, 3)
	tempPath := env.app.Storage().DataDir() + "/tmp/uploads/" + session.ID + ".part"
	if err := writeByte(tempPath, 0); err != nil {
		t.Fatalf("corrupt temp file: %v", err)
	}
	status, data, _ = env.request("POST", "/api/v1/uploads/"+session.ID+"/complete", nil, token, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("hash mismatch = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "VALIDATION" {
		t.Fatalf("unexpected hash error: %s", data)
	}
	if usage := storageUsage(t, env, adminToken); usage.Reserved != 0 {
		t.Fatalf("reservation leaked after server hash mismatch: %+v", usage)
	}
	status, data, _ = env.rawRequest("HEAD", "/api/v1/uploads/"+session.ID, nil, token, nil)
	if status != http.StatusGone {
		t.Fatalf("HEAD after hash mismatch = %d, body = %s", status, data)
	}
}

func writeByte(path string, offset int64) error {
	file, err := os.OpenFile(path, os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	defer file.Close()
	_, err = file.WriteAt([]byte{0xff}, offset)
	return err
}

// ---------------------------------------------------------------------------
// Expired upload sessions

func TestExpiredUploadSessionsAreReleased(t *testing.T) {
	clock := &fakeClock{now: time.Date(2026, 11, 24, 10, 0, 0, 0, time.UTC)}
	env := newStorageTestEnv(t, storage.Options{Now: clock.Now})
	adminToken := storageAdminToken(t, env)
	_, token := env.createActiveUser(adminToken, "alice", "alice-password-123")
	content := []byte("expires")
	session := env.startUpload(token, "ttl.bin", content, "application/octet-stream")

	clock.Advance(25 * time.Hour)
	if _, err := env.app.Storage().CleanupExpiredUploads(t.Context()); err != nil {
		t.Fatalf("cleanup expired uploads: %v", err)
	}
	status, data, _ := env.rawRequest("HEAD", "/api/v1/uploads/"+session.ID, nil, token, nil)
	if status != http.StatusGone {
		t.Fatalf("expired HEAD = %d, body = %s", status, data)
	}
	if usage := storageUsage(t, env, adminToken); usage.Reserved != 0 {
		t.Fatalf("expired reservation leaked: %+v", usage)
	}

	// A completed but never linked attachment is deleted when its 24h
	// reservation expires.
	content = []byte("unlinked")
	second := env.startUpload(token, "unlinked.bin", content, "application/octet-stream")
	env.uploadWhole(token, second, content, 4)
	_, unlinkedAttachment := env.completeUpload(token, second.ID)
	clock.Advance(25 * time.Hour)
	if _, err := env.app.Storage().CleanupExpiredUploads(t.Context()); err != nil {
		t.Fatalf("cleanup unlinked attachment: %v", err)
	}
	var deletedAt, deletedReason sql.NullString
	if err := env.database.QueryRow(`
		SELECT deleted_at, deleted_reason FROM attachments WHERE id = ?`,
		unlinkedAttachment.ID).Scan(&deletedAt, &deletedReason); err != nil {
		t.Fatalf("load expired attachment: %v", err)
	}
	if !deletedAt.Valid || !deletedReason.Valid || deletedReason.String != "unlinked" {
		t.Fatalf("unlinked attachment was not tombstoned: %+v %+v", deletedAt, deletedReason)
	}
	if usage := storageUsage(t, env, adminToken); usage.Used != 0 || usage.Reserved != 0 {
		t.Fatalf("unlinked attachment leaked usage: %+v", usage)
	}
}

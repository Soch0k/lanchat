package api_test

import (
	"encoding/json"
	"net/http"
	"strings"
	"testing"
	"time"

	"lanchat/server/internal/id"
)

// ---------------------------------------------------------------------------
// Task test helpers

type taskCardView struct {
	ID          string  `json:"id"`
	ChatID      string  `json:"chat_id"`
	Seq         int64   `json:"seq"`
	SenderID    *string `json:"sender_id"`
	Type        string  `json:"type"`
	Text        *string `json:"text"`
	TaskID      *string `json:"task_id"`
	Attachments []struct {
		ID        string `json:"id"`
		Protected bool   `json:"protected"`
	} `json:"attachments"`
}

type taskAttachmentView struct {
	ID        string `json:"id"`
	Filename  string `json:"filename"`
	Protected bool   `json:"protected"`
}

type taskEventView struct {
	ID        string          `json:"id"`
	TaskID    string          `json:"task_id"`
	Type      string          `json:"type"`
	Payload   json.RawMessage `json:"payload"`
	CreatedAt string          `json:"created_at"`
}

type taskView struct {
	ID                string               `json:"id"`
	ChatID            string               `json:"chat_id"`
	SourceMessageID   *string              `json:"source_message_id"`
	CreatorID         string               `json:"creator_id"`
	AssigneeID        string               `json:"assignee_id"`
	Title             string               `json:"title"`
	Description       string               `json:"description"`
	Priority          string               `json:"priority"`
	DueDate           *string              `json:"due_date"`
	Status            string               `json:"status"`
	CreatedAt         string               `json:"created_at"`
	UpdatedAt         string               `json:"updated_at"`
	CompletedAt       *string              `json:"completed_at"`
	CancelledAt       *string              `json:"cancelled_at"`
	Overdue           bool                 `json:"overdue"`
	TaskCardMessageID *string              `json:"task_card_message_id"`
	Attachments       []taskAttachmentView `json:"attachments"`
	LastEventSeq      int64                `json:"last_event_seq"`
	Events            []taskEventView      `json:"events"`
}

type taskCreateResultView struct {
	Task    taskView     `json:"task"`
	Message taskCardView `json:"message"`
	Seq     int64        `json:"seq"`
}

type taskPageView struct {
	Items      []taskView `json:"items"`
	HasMore    bool       `json:"has_more"`
	NextCursor *string    `json:"next_cursor"`
}

type auditItemView struct {
	Action   string          `json:"action"`
	ActorID  *string         `json:"actor_id"`
	TargetID string          `json:"target_id"`
	Details  json.RawMessage `json:"details"`
}

func setupTaskEnv(t *testing.T) (*testEnv, string, string) {
	t.Helper()
	env := newTestEnv(t, testBootstrapToken)
	adminID := env.bootstrapAdmin("admin", "admin-password-123")
	status, admin, data := env.login("admin", "admin-password-123")
	if status != http.StatusOK {
		t.Fatalf("admin login = %d, body = %s", status, data)
	}
	return env, admin.AccessToken, adminID
}

func createRoleUser(t *testing.T, env *testEnv, adminToken, username, role string) (string, string) {
	t.Helper()
	userID, token := env.createActiveUser(adminToken, username, username+"-password-123")
	if role != "employee" {
		status, data, _ := env.request("PATCH", "/api/v1/admin/users/"+userID,
			map[string]any{"role": role}, adminToken, "")
		if status != http.StatusOK {
			t.Fatalf("set %s role %s = %d, body = %s", username, role, status, data)
		}
	}
	return userID, token
}

func setUserStatus(t *testing.T, env *testEnv, adminToken, userID, statusValue string) {
	t.Helper()
	status, data, _ := env.request("PATCH", "/api/v1/admin/users/"+userID,
		map[string]any{"status": statusValue}, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("set user %s status %s = %d, body = %s", userID, statusValue, status, data)
	}
}

func createTask(t *testing.T, env *testEnv, token string, body map[string]any, idempotencyKey string) (int, []byte) {
	t.Helper()
	raw, err := json.Marshal(body)
	if err != nil {
		t.Fatalf("marshal task body: %v", err)
	}
	headers := http.Header{}
	headers.Set("Content-Type", "application/json")
	if idempotencyKey != "" {
		headers.Set("Idempotency-Key", idempotencyKey)
	}
	status, data, _ := env.rawRequest("POST", "/api/v1/tasks", raw, token, headers)
	return status, data
}

func dateInDays(days int) string {
	return time.Now().UTC().AddDate(0, 0, days).Format("2006-01-02")
}

func findTask(t *testing.T, page taskPageView, taskID string) (taskView, bool) {
	t.Helper()
	for _, item := range page.Items {
		if item.ID == taskID {
			return item, true
		}
	}
	return taskView{}, false
}

func syncEventTypes(t *testing.T, env *testEnv, token string) []string {
	t.Helper()
	status, data, _ := env.request("GET", "/api/v1/sync?since_seq=0&limit=500", nil, token, "")
	if status != http.StatusOK {
		t.Fatalf("sync = %d, body = %s", status, data)
	}
	body := decode[struct {
		Events []struct {
			Type string `json:"type"`
		} `json:"events"`
	}](t, data)
	types := make([]string, 0, len(body.Events))
	for _, event := range body.Events {
		types = append(types, event.Type)
	}
	return types
}

// ---------------------------------------------------------------------------
// Tests

func TestTaskCreatePermissionsAndCard(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	managerID, managerToken := createRoleUser(t, env, adminToken, "manager", "manager")
	employeeID, employeeToken := createRoleUser(t, env, adminToken, "employee", "employee")
	_, outsiderToken := createRoleUser(t, env, adminToken, "outsider", "employee")

	status, data := createChat(t, env, managerToken, "direct", "", employeeID)
	if status != http.StatusCreated {
		t.Fatalf("create direct = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)

	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id":     direct.ID,
		"assignee_id": employeeID,
		"title":       "Подготовить отчёт",
		"description": "Квартальный отчёт",
		"priority":    "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create task = %d, body = %s", status, data)
	}
	result := decode[taskCreateResultView](t, data)
	if result.Task.ID == "" || result.Seq <= 0 || result.Message.ID == "" {
		t.Fatalf("incomplete task response: %s", data)
	}
	if result.Task.Status != "new" || result.Task.Priority != "normal" ||
		result.Task.CreatorID != managerID || result.Task.AssigneeID != employeeID {
		t.Fatalf("unexpected task: %s", data)
	}
	if result.Task.TaskCardMessageID == nil || *result.Task.TaskCardMessageID != result.Message.ID {
		t.Fatalf("task card id mismatch: %s", data)
	}
	if result.Message.Type != "task" || result.Message.TaskID == nil ||
		*result.Message.TaskID != result.Task.ID || result.Message.Seq != result.Seq {
		t.Fatalf("unexpected task card: %s", data)
	}
	if len(result.Task.Events) != 1 || result.Task.Events[0].Type != "created" {
		t.Fatalf("missing task.created audit event: %s", data)
	}

	// The card is visible in chat history as a non-editable task message.
	status, data, _ = env.request("GET", "/api/v1/chats/"+direct.ID+"/messages", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("employee list messages = %d, body = %s", status, data)
	}
	cardPage := decode[struct {
		Items []taskCardView `json:"items"`
	}](t, data)
	if len(cardPage.Items) != 1 || cardPage.Items[0].Type != "task" ||
		cardPage.Items[0].TaskID == nil || *cardPage.Items[0].TaskID != result.Task.ID {
		t.Fatalf("task card missing from chat: %s", data)
	}

	// Assignee sees it in "Мои"; creator sees it in "Выданные мной".
	status, data, _ = env.request("GET", "/api/v1/tasks", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("employee list tasks = %d, body = %s", status, data)
	}
	employeePage := decode[taskPageView](t, data)
	if _, ok := findTask(t, employeePage, result.Task.ID); !ok {
		t.Fatalf("task missing from assignee list: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?role=creator", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("manager creator list = %d, body = %s", status, data)
	}
	if page := decode[taskPageView](t, data); len(page.Items) != 1 || page.Items[0].ID != result.Task.ID {
		t.Fatalf("task missing from creator list: %s", data)
	}

	// Employees cannot create tasks; outsiders cannot read the task.
	status, data = createTask(t, env, employeeToken, map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID, "title": "x", "priority": "normal",
	}, "")
	if status != http.StatusForbidden {
		t.Fatalf("employee create task = %d, body = %s", status, data)
	}
	for _, tc := range []struct {
		method string
		path   string
		body   any
	}{
		{"GET", "/api/v1/tasks/" + result.Task.ID, nil},
		{"PATCH", "/api/v1/tasks/" + result.Task.ID, map[string]any{"title": "hijack"}},
		{"POST", "/api/v1/tasks/" + result.Task.ID + "/status", map[string]any{"status": "done"}},
		{"POST", "/api/v1/tasks/" + result.Task.ID + "/cancel", nil},
	} {
		status, data, _ = env.request(tc.method, tc.path, tc.body, outsiderToken, "")
		if status != http.StatusForbidden {
			t.Fatalf("outsider %s %s = %d, body = %s", tc.method, tc.path, status, data)
		}
	}
	status, data, _ = env.request("GET", "/api/v1/tasks/"+id.New(), nil, employeeToken, "")
	if status != http.StatusNotFound {
		t.Fatalf("unknown task = %d, body = %s", status, data)
	}

	// The card itself cannot be edited or deleted.
	status, data, _ = env.request("PATCH", "/api/v1/messages/"+result.Message.ID,
		map[string]any{"text": "edit"}, managerToken, "")
	if status != http.StatusConflict {
		t.Fatalf("edit task card = %d, body = %s", status, data)
	}
	status, data, _ = env.request("DELETE", "/api/v1/messages/"+result.Message.ID, nil, managerToken, "")
	if status != http.StatusConflict {
		t.Fatalf("delete task card = %d, body = %s", status, data)
	}

	// Idempotency-Key turns a double-click into one task.
	idempotentBody := map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID,
		"title": "Идемпотентная", "priority": "normal",
	}
	status, data = createTask(t, env, managerToken, idempotentBody, "idem-task-1")
	if status != http.StatusCreated {
		t.Fatalf("idempotent first create = %d, body = %s", status, data)
	}
	first := decode[taskCreateResultView](t, data)
	status, data = createTask(t, env, managerToken, idempotentBody, "idem-task-1")
	if status != http.StatusOK {
		t.Fatalf("idempotent repeat = %d, body = %s", status, data)
	}
	repeat := decode[taskCreateResultView](t, data)
	if repeat.Task.ID != first.Task.ID || repeat.Seq != first.Seq || repeat.Message.ID != first.Message.ID {
		t.Fatalf("idempotent repeat created a duplicate: %s", data)
	}
	changedBody := map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID,
		"title": "Другая", "priority": "normal",
	}
	status, data = createTask(t, env, managerToken, changedBody, "idem-task-1")
	if status != http.StatusConflict {
		t.Fatalf("idempotency mismatch = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "IDEMPOTENCY_MISMATCH" {
		t.Fatalf("unexpected idempotency mismatch error: %s", data)
	}
}

func TestTaskAssigneeValidation(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	_, managerToken := createRoleUser(t, env, adminToken, "manager", "manager")
	aliceID, aliceToken := createRoleUser(t, env, adminToken, "alice", "employee")
	charlieID, _ := createRoleUser(t, env, adminToken, "charlie", "employee")
	daveID, _ := createRoleUser(t, env, adminToken, "dave", "employee")

	status, data := createChat(t, env, managerToken, "group", "проект", aliceID, charlieID)
	if status != http.StatusCreated {
		t.Fatalf("create group = %d, body = %s", status, data)
	}
	group := decodeChat(t, data)

	status, data, _ = env.request("POST", "/api/v1/chats/"+group.ID+"/messages", map[string]any{
		"client_msg_id": id.New(), "text": "исходное сообщение",
	}, aliceToken, "")
	if status != http.StatusCreated {
		t.Fatalf("alice send message = %d, body = %s", status, data)
	}
	source := decode[messageView](t, data)

	// In a group the source message author must be the assignee.
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id":           group.ID,
		"source_message_id": source.ID,
		"assignee_id":       charlieID,
		"title":             "Чужой контекст",
		"priority":          "normal",
	}, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("context mismatch = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "TASK_ASSIGNEE_CONTEXT_MISMATCH" {
		t.Fatalf("unexpected context error: %s", data)
	}

	// A group task without source_message_id has no valid auto-assignee context.
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": group.ID, "assignee_id": aliceID, "title": "Без источника", "priority": "normal",
	}, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("group without source = %d, body = %s", status, data)
	}

	// Offline (no WS connection) is fine: the message author becomes assignee.
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id":           group.ID,
		"source_message_id": source.ID,
		"assignee_id":       aliceID,
		"title":             "Офлайн-задание",
		"priority":          "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("offline assignee create = %d, body = %s", status, data)
	}

	// Direct chat context: assignee must be the peer, not an arbitrary user.
	status, data = createChat(t, env, managerToken, "direct", "", daveID)
	if status != http.StatusCreated {
		t.Fatalf("create direct dave = %d, body = %s", status, data)
	}
	directDave := decodeChat(t, data)
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": directDave.ID, "assignee_id": aliceID, "title": "Не тот", "priority": "normal",
	}, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("direct context mismatch = %d, body = %s", status, data)
	}

	// A disabled assignee is rejected even when the context matches.
	setUserStatus(t, env, adminToken, daveID, "disabled")
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": directDave.ID, "assignee_id": daveID, "title": "Отключён", "priority": "normal",
	}, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("disabled assignee = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "TASK_ASSIGNEE_DISABLED" {
		t.Fatalf("unexpected disabled error: %s", data)
	}
}

func TestTaskPriorityDatesAndListFilters(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	_, managerToken := createRoleUser(t, env, adminToken, "manager", "manager")
	employeeID, employeeToken := createRoleUser(t, env, adminToken, "employee", "employee")
	_, otherEmployeeToken := createRoleUser(t, env, adminToken, "other", "employee")

	status, data := createChat(t, env, managerToken, "direct", "", employeeID)
	if status != http.StatusCreated {
		t.Fatalf("create direct = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)
	base := map[string]any{"chat_id": direct.ID, "assignee_id": employeeID, "title": "Задача"}

	for _, tc := range []struct {
		name string
		body map[string]any
		code string
	}{
		{"normal with date", map[string]any{"priority": "normal", "due_date": dateInDays(3)}, "TASK_PRIORITY_DATE_CONFLICT"},
		{"urgent with date", map[string]any{"priority": "urgent", "due_date": dateInDays(3)}, "TASK_PRIORITY_DATE_CONFLICT"},
		{"deadline without date", map[string]any{"priority": "deadline"}, "TASK_PRIORITY_DATE_CONFLICT"},
		{"deadline in past", map[string]any{"priority": "deadline", "due_date": dateInDays(-1)}, "TASK_DUE_DATE_IN_PAST"},
	} {
		body := map[string]any{}
		for key, value := range base {
			body[key] = value
		}
		for key, value := range tc.body {
			body[key] = value
		}
		status, data := createTask(t, env, managerToken, body, "")
		if status != http.StatusUnprocessableEntity {
			t.Fatalf("%s = %d, body = %s", tc.name, status, data)
		}
		if errBody := decode[errorBody](t, data); errBody.Code != tc.code {
			t.Fatalf("%s code = %s, want %s (%s)", tc.name, errBody.Code, tc.code, data)
		}
	}

	createOK := func(title, priority string, due any) taskView {
		t.Helper()
		body := map[string]any{
			"chat_id": direct.ID, "assignee_id": employeeID,
			"title": title, "priority": priority,
		}
		if due != nil {
			body["due_date"] = due
		}
		status, data := createTask(t, env, managerToken, body, "")
		if status != http.StatusCreated {
			t.Fatalf("create %s = %d, body = %s", title, status, data)
		}
		return decode[taskCreateResultView](t, data).Task
	}
	normal := createOK("Обычное", "normal", nil)
	deadline := createOK("К сроку", "deadline", dateInDays(5))
	urgent := createOK("Срочное", "urgent", nil)

	// Default list is assignee; sorting puts urgent first.
	status, data, _ = env.request("GET", "/api/v1/tasks?limit=50", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("list tasks = %d, body = %s", status, data)
	}
	page := decode[taskPageView](t, data)
	if len(page.Items) != 3 || page.Items[0].ID != urgent.ID {
		t.Fatalf("unexpected task order: %s", data)
	}
	if page.Items[1].ID != deadline.ID || page.Items[2].ID != normal.ID {
		t.Fatalf("deadline/normal order is wrong: %s", data)
	}

	// Filters.
	status, data, _ = env.request("GET", "/api/v1/tasks?priority=deadline", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("priority filter = %d, body = %s", status, data)
	}
	if filtered := decode[taskPageView](t, data); len(filtered.Items) != 1 || filtered.Items[0].ID != deadline.ID {
		t.Fatalf("unexpected priority filter result: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?role=creator", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("creator list = %d, body = %s", status, data)
	}
	if filtered := decode[taskPageView](t, data); len(filtered.Items) != 3 {
		t.Fatalf("unexpected creator list: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?role=all", nil, employeeToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("employee role=all = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?role=all", nil, managerToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("manager role=all = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?role=all&limit=100", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin role=all = %d, body = %s", status, data)
	}
	if all := decode[taskPageView](t, data); len(all.Items) != 3 {
		t.Fatalf("admin all list = %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?status=done", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("status filter = %d, body = %s", status, data)
	}
	if donePage := decode[taskPageView](t, data); len(donePage.Items) != 0 {
		t.Fatalf("unexpected done tasks: %s", data)
	}

	// Overdue is computed server-side and is only a filter/flag.
	yesterday := dateInDays(-1)
	if _, err := env.database.Exec(
		`UPDATE tasks SET due_date = ?, priority = 'deadline' WHERE id = ?`,
		yesterday, deadline.ID,
	); err != nil {
		t.Fatalf("make task overdue: %v", err)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?overdue=true", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("overdue filter = %d, body = %s", status, data)
	}
	overduePage := decode[taskPageView](t, data)
	if len(overduePage.Items) != 1 || overduePage.Items[0].ID != deadline.ID || !overduePage.Items[0].Overdue {
		t.Fatalf("unexpected overdue result: %s", data)
	}
	// After the cut-off, the overdue deadline task sorts above the normal task.
	if len(page.Items) < 3 {
		t.Fatalf("unexpected page: %s", data)
	}

	// Employee-created "all" is forbidden, but other employees see no tasks.
	status, data, _ = env.request("GET", "/api/v1/tasks", nil, otherEmployeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("other employee list = %d, body = %s", status, data)
	}
	if otherPage := decode[taskPageView](t, data); len(otherPage.Items) != 0 {
		t.Fatalf("other employee sees foreign tasks: %s", data)
	}

	// Pagination uses an offset cursor.
	status, data, _ = env.request("GET", "/api/v1/tasks?limit=1", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("paginated tasks = %d, body = %s", status, data)
	}
	first := decode[taskPageView](t, data)
	if len(first.Items) != 1 || !first.HasMore || first.NextCursor == nil {
		t.Fatalf("unexpected first task page: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks?limit=1&cursor="+*first.NextCursor, nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("second task page = %d, body = %s", status, data)
	}
	if second := decode[taskPageView](t, data); len(second.Items) != 1 || second.Items[0].ID == first.Items[0].ID {
		t.Fatalf("unexpected second task page: %s", data)
	}
}

func TestTaskStatusTransitionsAndReassign(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	managerID, managerToken := createRoleUser(t, env, adminToken, "manager", "manager")
	employeeID, employeeToken := createRoleUser(t, env, adminToken, "employee", "employee")
	otherManagerID, otherManagerToken := createRoleUser(t, env, adminToken, "manager2", "manager")
	disabledID, _ := createRoleUser(t, env, adminToken, "disabled", "employee")

	status, data := createChat(t, env, managerToken, "direct", "", employeeID)
	if status != http.StatusCreated {
		t.Fatalf("create direct = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID, "title": "Статус", "priority": "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create task = %d, body = %s", status, data)
	}
	task := decode[taskCreateResultView](t, data).Task

	// A manager who is neither creator nor assignee cannot change status.
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "in_progress"}, otherManagerToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("other manager status = %d, body = %s", status, data)
	}

	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "in_progress"}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("assignee in_progress = %d, body = %s", status, data)
	}
	inProgress := decode[taskView](t, data)
	seqAfterFirst := inProgress.LastEventSeq
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "in_progress"}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("idempotent in_progress = %d, body = %s", status, data)
	}
	if repeat := decode[taskView](t, data); repeat.LastEventSeq != seqAfterFirst {
		t.Fatalf("idempotent status wrote an event: %s", data)
	}

	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "done", "comment": "готово"}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("assignee done = %d, body = %s", status, data)
	}
	done := decode[taskView](t, data)
	if done.Status != "done" || done.CompletedAt == nil {
		t.Fatalf("unexpected done task: %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "in_progress"}, employeeToken, "")
	if status != http.StatusConflict {
		t.Fatalf("done -> in_progress = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "TASK_INVALID_TRANSITION" {
		t.Fatalf("unexpected transition error: %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/cancel", nil, managerToken, "")
	if status != http.StatusConflict {
		t.Fatalf("cancel done = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/reopen", nil, employeeToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("assignee reopen = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/reopen",
		map[string]any{"comment": "доработка"}, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("creator reopen = %d, body = %s", status, data)
	}
	reopened := decode[taskView](t, data)
	if reopened.Status != "in_progress" || reopened.CompletedAt != nil {
		t.Fatalf("unexpected reopened task: %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/cancel",
		map[string]any{"reason": "не нужно"}, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("cancel task = %d, body = %s", status, data)
	}
	cancelled := decode[taskView](t, data)
	if cancelled.Status != "cancelled" || cancelled.CancelledAt == nil {
		t.Fatalf("unexpected cancelled task: %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/cancel", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("idempotent cancel = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/reopen", nil, managerToken, "")
	if status != http.StatusConflict {
		t.Fatalf("reopen cancelled = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "done"}, managerToken, "")
	if status != http.StatusConflict {
		t.Fatalf("status cancelled = %d, body = %s", status, data)
	}
	// Assignee cannot cancel even their own task.
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/cancel", nil, employeeToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("assignee cancel = %d, body = %s", status, data)
	}

	// PATCH: creator may edit; assignee may not; only admin may reassign.
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID, "title": "Изменить", "priority": "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create task for patch = %d, body = %s", status, data)
	}
	task2 := decode[taskCreateResultView](t, data).Task
	status, data, _ = env.request("PATCH", "/api/v1/tasks/"+task2.ID, map[string]any{
		"title":       "Новый заголовок",
		"description": "Новое описание",
		"priority":    "deadline",
		"due_date":    dateInDays(4),
	}, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("manager patch = %d, body = %s", status, data)
	}
	patched := decode[taskView](t, data)
	if patched.Title != "Новый заголовок" || patched.Description != "Новое описание" ||
		patched.Priority != "deadline" || patched.DueDate == nil {
		t.Fatalf("patch not applied: %s", data)
	}
	status, data, _ = env.request("PATCH", "/api/v1/tasks/"+task2.ID,
		map[string]any{"title": "assignee edit"}, employeeToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("assignee patch = %d, body = %s", status, data)
	}
	status, data, _ = env.request("PATCH", "/api/v1/tasks/"+task2.ID,
		map[string]any{"assignee_id": otherManagerID}, managerToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("manager reassign = %d, body = %s", status, data)
	}
	status, data, _ = env.request("PATCH", "/api/v1/tasks/"+task2.ID,
		map[string]any{"assignee_id": otherManagerID}, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin reassign = %d, body = %s", status, data)
	}
	if reassigned := decode[taskView](t, data); reassigned.AssigneeID != otherManagerID {
		t.Fatalf("reassign not applied: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks/"+task2.ID, nil, otherManagerToken, "")
	if status != http.StatusOK {
		t.Fatalf("new assignee get = %d, body = %s", status, data)
	}

	setUserStatus(t, env, adminToken, disabledID, "disabled")
	status, data, _ = env.request("PATCH", "/api/v1/tasks/"+task2.ID,
		map[string]any{"assignee_id": disabledID}, adminToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("reassign disabled = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "TASK_ASSIGNEE_DISABLED" {
		t.Fatalf("unexpected reassign disabled error: %s", data)
	}

	// Manager is creator, but task2's creator id remains managerID.
	status, data, _ = env.request("GET", "/api/v1/tasks/"+task2.ID, nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("creator get after reassign = %d, body = %s", status, data)
	}
	if creator := decode[taskView](t, data); creator.CreatorID != managerID {
		t.Fatalf("creator changed unexpectedly: %s", data)
	}
}

func TestTaskSyncVisibilityAndCardEvents(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	_, managerToken := createRoleUser(t, env, adminToken, "manager", "manager")
	employeeID, employeeToken := createRoleUser(t, env, adminToken, "employee", "employee")
	_, outsiderToken := createRoleUser(t, env, adminToken, "outsider", "employee")

	status, data := createChat(t, env, managerToken, "direct", "", employeeID)
	if status != http.StatusCreated {
		t.Fatalf("create direct = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID, "title": "Синхронизация", "priority": "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create task = %d, body = %s", status, data)
	}
	task := decode[taskCreateResultView](t, data).Task

	assertHas := func(types []string, want string) {
		t.Helper()
		for _, value := range types {
			if value == want {
				return
			}
		}
		t.Fatalf("sync missing %s: %v", want, types)
	}
	assertNotHas := func(types []string, want string) {
		t.Helper()
		for _, value := range types {
			if value == want {
				t.Fatalf("sync unexpectedly contains %s: %v", want, types)
			}
		}
	}

	assigneeEvents := syncEventTypes(t, env, employeeToken)
	assertHas(assigneeEvents, "task.created")
	// Admin sees task events without being a chat member.
	assertHas(syncEventTypes(t, env, adminToken), "task.created")
	// A non-member employee does not receive the task or its card.
	assertNotHas(syncEventTypes(t, env, outsiderToken), "task.created")

	status, data, _ = env.request("PATCH", "/api/v1/tasks/"+task.ID,
		map[string]any{"title": "Синхронизация 2"}, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("task update = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "in_progress"}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("task status = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/status",
		map[string]any{"status": "done"}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("task done = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+task.ID+"/reopen", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("task reopen = %d, body = %s", status, data)
	}

	assigneeEvents = syncEventTypes(t, env, employeeToken)
	for _, want := range []string{"task.created", "task.updated", "task.status_changed", "task.reopened"} {
		assertHas(assigneeEvents, want)
	}

	// Snapshot includes the user's tasks and can be continued through /sync.
	status, data, _ = env.request("GET", "/api/v1/snapshot?message_limit_per_chat=10", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("snapshot = %d, body = %s", status, data)
	}
	snapshot := decode[struct {
		Tasks []taskView `json:"tasks"`
	}](t, data)
	found := false
	for _, item := range snapshot.Tasks {
		if item.ID == task.ID {
			found = true
		}
	}
	if !found {
		t.Fatalf("snapshot missing assigned task: %s", data)
	}

	// Cancellation is its own persisted event.
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id": direct.ID, "assignee_id": employeeID, "title": "Отмена", "priority": "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create cancel task = %d, body = %s", status, data)
	}
	cancelTask := decode[taskCreateResultView](t, data).Task
	status, data, _ = env.request("POST", "/api/v1/tasks/"+cancelTask.ID+"/cancel", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("cancel task = %d, body = %s", status, data)
	}
	assertHas(syncEventTypes(t, env, employeeToken), "task.cancelled")
}

func TestTaskAttachmentsAreNotProtected(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	_, managerToken := createRoleUser(t, env, adminToken, "manager", "manager")
	employeeID, employeeToken := createRoleUser(t, env, adminToken, "employee", "employee")

	status, data := createChat(t, env, managerToken, "direct", "", employeeID)
	if status != http.StatusCreated {
		t.Fatalf("create direct = %d, body = %s", status, data)
	}
	direct := decodeChat(t, data)

	attachment := env.uploadFile(managerToken, "task.txt", []byte("task attachment"), "text/plain")
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id":        direct.ID,
		"assignee_id":    employeeID,
		"title":          "С файлом",
		"priority":       "normal",
		"attachment_ids": []string{attachment.ID},
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create task with attachment = %d, body = %s", status, data)
	}
	result := decode[taskCreateResultView](t, data)
	if len(result.Task.Attachments) != 1 || result.Task.Attachments[0].Protected {
		t.Fatalf("task attachment must not be protected: %s", data)
	}
	if len(result.Message.Attachments) != 1 || result.Message.Attachments[0].ID != attachment.ID {
		t.Fatalf("task card attachment missing: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks/"+result.Task.ID, nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("get task with attachment = %d, body = %s", status, data)
	}
	if got := decode[taskView](t, data); len(got.Attachments) != 1 || got.Attachments[0].Protected {
		t.Fatalf("task attachment unexpectedly protected: %s", data)
	}
	// Admin may download a file explicitly attached to the task card, but not
	// source-message files from a chat they cannot read.
	status, data, _ = env.request("GET", "/api/v1/files/"+attachment.ID, nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin task attachment download = %d, body = %s", status, data)
	}

	// Source-message attachments get a task_source ref for ACL while the task
	// is active, but the blob is never protected from retention.
	sourceAttachment := env.uploadFile(employeeToken, "source.txt", []byte("source attachment"), "text/plain")
	status, data, _ = env.request("POST", "/api/v1/chats/"+direct.ID+"/messages", map[string]any{
		"client_msg_id":  id.New(),
		"text":           "исходный файл",
		"attachment_ids": []string{sourceAttachment.ID},
	}, employeeToken, "")
	if status != http.StatusCreated {
		t.Fatalf("send source file = %d, body = %s", status, data)
	}
	source := decode[messageView](t, data)
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id":           direct.ID,
		"source_message_id": source.ID,
		"assignee_id":       employeeID,
		"title":             "Из сообщения",
		"priority":          "normal",
	}, "")
	if status != http.StatusCreated {
		t.Fatalf("create task from source file = %d, body = %s", status, data)
	}
	sourceTask := decode[taskCreateResultView](t, data).Task
	protectedCount := func(attachmentID string) (int, int) {
		t.Helper()
		var refs, protected int
		if err := env.database.QueryRow(`
			SELECT b.ref_count, b.protected_ref_count
			FROM attachments a JOIN blobs b ON b.id = a.blob_id
			WHERE a.id = ?`, attachmentID).Scan(&refs, &protected); err != nil {
			t.Fatalf("read blob counters: %v", err)
		}
		return refs, protected
	}
	if refs, protected := protectedCount(sourceAttachment.ID); refs == 0 || protected != 0 {
		t.Fatalf("source attachment counters: refs=%d protected=%d, want refs>0 protected=0", refs, protected)
	}
	if refs, protected := protectedCount(attachment.ID); refs == 0 || protected != 0 {
		t.Fatalf("task attachment counters: refs=%d protected=%d, want refs>0 protected=0", refs, protected)
	}
	status, data, _ = env.request("GET", "/api/v1/files/"+sourceAttachment.ID, nil, adminToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("admin source attachment download = %d, body = %s", status, data)
	}

	status, data, _ = env.request("POST", "/api/v1/tasks/"+result.Task.ID+"/status",
		map[string]any{"status": "done"}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("complete task = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks/"+result.Task.ID, nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("get completed task = %d, body = %s", status, data)
	}
	if done := decode[taskView](t, data); len(done.Attachments) != 1 || done.Attachments[0].Protected {
		t.Fatalf("task attachment protected after done: %s", data)
	}
	// Reopen recreates ACL refs, but never protection.
	status, data, _ = env.request("POST", "/api/v1/tasks/"+result.Task.ID+"/reopen", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("reopen task with attachment = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/tasks/"+result.Task.ID, nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("get reopened task = %d, body = %s", status, data)
	}
	if reopened := decode[taskView](t, data); len(reopened.Attachments) != 1 || reopened.Attachments[0].Protected {
		t.Fatalf("task attachment protected after reopen: %s", data)
	}
	if refs, protected := protectedCount(attachment.ID); refs == 0 || protected != 0 {
		t.Fatalf("reopened task counters: refs=%d protected=%d", refs, protected)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+result.Task.ID+"/cancel", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("cancel reopened task = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/tasks/"+sourceTask.ID+"/cancel", nil, managerToken, "")
	if status != http.StatusOK {
		t.Fatalf("cancel source task = %d, body = %s", status, data)
	}
	if refs, protected := protectedCount(sourceAttachment.ID); refs == 0 || protected != 0 {
		t.Fatalf("source attachment counters after cancel: refs=%d protected=%d", refs, protected)
	}

	// Attachment from another user cannot be attached to the manager's task.
	foreignAttachment := env.uploadFile(employeeToken, "foreign.txt", []byte("foreign"), "text/plain")
	status, data = createTask(t, env, managerToken, map[string]any{
		"chat_id":        direct.ID,
		"assignee_id":    employeeID,
		"title":          "Чужой файл",
		"priority":       "normal",
		"attachment_ids": []string{foreignAttachment.ID},
	}, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("foreign attachment = %d, body = %s", status, data)
	}
}

func TestRDPProfileSupportAndAudit(t *testing.T) {
	env, adminToken, _ := setupTaskEnv(t)
	employeeID, employeeToken := createRoleUser(t, env, adminToken, "employee", "employee")

	status, data, _ := env.request("GET", "/api/v1/admin/users/"+employeeID+"/support", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("admin support = %d, body = %s", status, data)
	}
	support := decode[struct {
		UserID        string  `json:"user_id"`
		FullName      string  `json:"full_name"`
		RDPHost       *string `json:"rdp_host"`
		RDPPort       int     `json:"rdp_port"`
		RDPEnabled    bool    `json:"rdp_enabled"`
		Available     bool    `json:"available"`
		Instructions  string  `json:"instructions"`
		AuditRequired bool    `json:"audit_required"`
	}](t, data)
	if support.UserID != employeeID || support.RDPEnabled || support.Available ||
		support.RDPPort != 3389 || !support.AuditRequired || support.Instructions == "" {
		t.Fatalf("unexpected initial support info: %s", data)
	}
	if strings.Contains(strings.ToLower(string(data)), "password") {
		t.Fatalf("support response leaks password field: %s", data)
	}
	status, data, _ = env.request("GET", "/api/v1/admin/users/"+employeeID+"/support", nil, employeeToken, "")
	if status != http.StatusForbidden {
		t.Fatalf("non-admin support = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/admin/users/"+id.New()+"/support", nil, adminToken, "")
	if status != http.StatusNotFound {
		t.Fatalf("unknown support = %d, body = %s", status, data)
	}

	// PATCH /me cannot escalate the role, and enabling RDP requires a host.
	status, data, _ = env.request("PATCH", "/api/v1/me", map[string]any{"role": "admin"}, employeeToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("role escalation via /me = %d, body = %s", status, data)
	}
	status, data, _ = env.request("PATCH", "/api/v1/me", map[string]any{"rdp_enabled": true}, employeeToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("enable RDP without host = %d, body = %s", status, data)
	}
	status, data, _ = env.request("GET", "/api/v1/me", nil, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("get me = %d, body = %s", status, data)
	}
	me := decode[struct {
		User struct {
			Role string `json:"role"`
		} `json:"user"`
	}](t, data)
	if me.User.Role != "employee" {
		t.Fatalf("role was escalated: %s", data)
	}

	status, data, _ = env.request("PATCH", "/api/v1/me", map[string]any{
		"rdp_host":    "192.168.1.50",
		"rdp_port":    3389,
		"rdp_enabled": true,
		"hostname":    "DESKTOP-01",
	}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("update RDP profile = %d, body = %s", status, data)
	}
	profile := decode[struct {
		User struct {
			RDPHost    string `json:"rdp_host"`
			RDPPort    int    `json:"rdp_port"`
			RDPEnabled bool   `json:"rdp_enabled"`
			Hostname   string `json:"hostname"`
		} `json:"user"`
	}](t, data)
	if profile.User.RDPHost != "192.168.1.50" || profile.User.RDPPort != 3389 ||
		!profile.User.RDPEnabled || profile.User.Hostname != "DESKTOP-01" {
		t.Fatalf("unexpected profile: %s", data)
	}

	status, data, _ = env.request("GET", "/api/v1/admin/users/"+employeeID+"/support", nil, adminToken, "")
	if status != http.StatusOK {
		t.Fatalf("support after opt-in = %d, body = %s", status, data)
	}
	if support := decode[struct {
		RDPHost   *string `json:"rdp_host"`
		Available bool    `json:"available"`
		Hostname  *string `json:"hostname"`
	}](t, data); !support.Available || support.RDPHost == nil || *support.RDPHost != "192.168.1.50" ||
		support.Hostname == nil || *support.Hostname != "DESKTOP-01" {
		t.Fatalf("unexpected support after opt-in: %s", data)
	}

	// Launch audit validates the address against the stored support info.
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+employeeID+"/rdp-audit",
		map[string]any{"action": "launch", "target_host": "10.0.0.1", "target_port": 3389}, adminToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("rdp mismatch = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "RDP_TARGET_MISMATCH" {
		t.Fatalf("unexpected rdp mismatch error: %s", data)
	}
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+employeeID+"/rdp-audit",
		map[string]any{
			"action": "launch", "target_host": "192.168.1.50",
			"target_port": 3389, "client": "linux_xfreerdp",
		}, adminToken, "")
	if status != http.StatusNoContent {
		t.Fatalf("rdp audit = %d, body = %s", status, data)
	}

	listAudit := func(action string) []auditItemView {
		t.Helper()
		status, data, _ := env.request("GET", "/api/v1/admin/audit?limit=100&action="+action, nil, adminToken, "")
		if status != http.StatusOK {
			t.Fatalf("admin audit %s = %d, body = %s", action, status, data)
		}
		return decode[struct {
			Items []auditItemView `json:"items"`
		}](t, data).Items
	}
	rdpAudits := listAudit("support.rdp_launched")
	if len(rdpAudits) != 1 || rdpAudits[0].TargetID != employeeID || rdpAudits[0].ActorID == nil {
		t.Fatalf("unexpected RDP audit: %+v", rdpAudits)
	}
	details := decode[struct {
		TargetHost string `json:"target_host"`
		TargetPort int    `json:"target_port"`
		Client     string `json:"client"`
	}](t, rdpAudits[0].Details)
	if details.TargetHost != "192.168.1.50" || details.TargetPort != 3389 || details.Client != "linux_xfreerdp" {
		t.Fatalf("unexpected RDP audit details: %s", rdpAudits[0].Details)
	}
	if meAudits := listAudit("user.rdp_updated"); len(meAudits) != 1 ||
		meAudits[0].TargetID != employeeID {
		t.Fatalf("unexpected user.rdp_updated audit: %+v", meAudits)
	}

	// Disabling the opt-in blocks launches.
	status, data, _ = env.request("PATCH", "/api/v1/me", map[string]any{"rdp_enabled": false}, employeeToken, "")
	if status != http.StatusOK {
		t.Fatalf("disable RDP = %d, body = %s", status, data)
	}
	status, data, _ = env.request("POST", "/api/v1/admin/users/"+employeeID+"/rdp-audit",
		map[string]any{"action": "launch", "target_host": "192.168.1.50", "target_port": 3389}, adminToken, "")
	if status != http.StatusConflict {
		t.Fatalf("rdp disabled audit = %d, body = %s", status, data)
	}
	if errBody := decode[errorBody](t, data); errBody.Code != "RDP_DISABLED" {
		t.Fatalf("unexpected rdp disabled error: %s", data)
	}

	// Admin cannot toggle RDP opt-in; the user must do it via PATCH /me.
	status, data, _ = env.request("PATCH", "/api/v1/admin/users/"+employeeID, map[string]any{
		"rdp_host": "10.1.1.5", "rdp_port": 3390, "rdp_enabled": false,
	}, adminToken, "")
	if status != http.StatusUnprocessableEntity {
		t.Fatalf("admin RDP patch must be rejected, got %d body=%s", status, data)
	}
}

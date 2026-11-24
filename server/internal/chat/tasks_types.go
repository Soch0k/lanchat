package chat

import (
	"encoding/json"
	"fmt"
	"net/http"
)

// Task constants mirror docs/04-tasks.md and protocol/openapi.yaml.
const (
	MaxTaskTitleRunes       = 200
	MaxTaskDescriptionRunes = 10000
	MaxTaskCommentRunes     = 2000
	MaxTaskAttachments      = 10
	DefaultTaskPageSize     = 50
	MaxTaskPageSize         = 100
)

// Task is the REST/event representation of a task. Description is an empty
// string when absent (the DB stores NOT NULL DEFAULT ”). Attachments are the
// files explicitly attached to the task card, never files from the source
// message.
type Task struct {
	ID                string       `json:"id"`
	ChatID            string       `json:"chat_id"`
	SourceMessageID   *string      `json:"source_message_id"`
	CreatorID         string       `json:"creator_id"`
	AssigneeID        string       `json:"assignee_id"`
	Title             string       `json:"title"`
	Description       string       `json:"description"`
	Priority          string       `json:"priority"`
	DueDate           *string      `json:"due_date"`
	Status            string       `json:"status"`
	CreatedAt         string       `json:"created_at"`
	UpdatedAt         string       `json:"updated_at"`
	CompletedAt       *string      `json:"completed_at"`
	CancelledAt       *string      `json:"cancelled_at"`
	Overdue           bool         `json:"overdue"`
	TaskCardMessageID *string      `json:"task_card_message_id"`
	Attachments       []Attachment `json:"attachments"`
	LastEventSeq      int64        `json:"last_event_seq"`
	Events            []TaskEvent  `json:"events"`

	// CreateEventSeq and IdempotencyKey are server bookkeeping and are not
	// part of the protocol Task shape.
	CreateEventSeq int64   `json:"-"`
	IdempotencyKey *string `json:"-"`
}

// TaskEvent is one audit row from task_events. Payload is the original
// details_json object (never null).
type TaskEvent struct {
	ID         string          `json:"id"`
	TaskID     string          `json:"task_id"`
	ActorID    *string         `json:"actor_id"`
	Type       string          `json:"type"`
	FromStatus *string         `json:"from_status,omitempty"`
	ToStatus   *string         `json:"to_status,omitempty"`
	Payload    json.RawMessage `json:"payload"`
	CreatedAt  string          `json:"created_at"`
}

// TaskPage is a cursor page of tasks.
type TaskPage struct {
	Items      []Task  `json:"items"`
	HasMore    bool    `json:"has_more"`
	NextCursor *string `json:"next_cursor"`
}

// TaskCreateResult is the POST /tasks response body.
type TaskCreateResult struct {
	Task    Task    `json:"task"`
	Message Message `json:"message"`
	Seq     int64   `json:"seq"`
	Created bool    `json:"-"`
}

// TaskCreateInput is the validated service input for task creation.
type TaskCreateInput struct {
	ChatID          string
	SourceMessageID string
	AssigneeID      string
	Title           string
	Description     string
	Priority        string
	DueDate         *string
	AttachmentIDs   []string
	IdempotencyKey  string
}

// TaskUpdateInput carries a partial PATCH. DueDateSet distinguishes an absent
// due_date from an explicit null (clear).
type TaskUpdateInput struct {
	Title       *string
	Description *string
	Priority    *string
	DueDateSet  bool
	DueDate     *string
	AssigneeID  *string
}

// TaskListFilter is the validated GET /tasks query.
type TaskListFilter struct {
	Role      string
	Status    string
	Priority  string
	Overdue   *bool
	DueBefore string
	Query     string
	Limit     int
	Offset    int
}

// TaskError is a domain error that maps directly to the protocol error
// envelope (code/details) while keeping task-specific semantics out of the
// HTTP layer.
type TaskError struct {
	Status  int
	Code    string
	Message string
	Details map[string]any
}

func (e *TaskError) Error() string {
	return fmt.Sprintf("chat: task: %s", e.Code)
}

func newTaskError(status int, code, message string, details map[string]any) *TaskError {
	return &TaskError{Status: status, Code: code, Message: message, Details: details}
}

func taskForbidden() error {
	return newTaskError(http.StatusForbidden, "FORBIDDEN", "Нет доступа к заданию", nil)
}

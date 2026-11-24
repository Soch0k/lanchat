package api

import (
	"encoding/json"
	"errors"
	"net/http"
	"strconv"
	"strings"

	"lanchat/server/internal/chat"
	"lanchat/server/internal/storage"
)

// failTask maps task service errors to the protocol error envelope.
func (a *App) failTask(w http.ResponseWriter, r *http.Request, err error) {
	var taskErr *chat.TaskError
	if errors.As(err, &taskErr) {
		a.writeError(w, r, taskErr.Status, taskErr.Code, taskErr.Message, taskErr.Details)
		return
	}
	var validationErr *chat.ValidationError
	if errors.As(err, &validationErr) {
		a.fail(w, r, validationError(validationErr.Fields))
		return
	}
	var storageValidation *storage.ValidationError
	if errors.As(err, &storageValidation) {
		a.fail(w, r, validationError(storageValidation.Fields))
		return
	}
	switch {
	case errors.Is(err, chat.ErrNotFound), errors.Is(err, storage.ErrNotFound):
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Задание не найдено", nil)
	case errors.Is(err, chat.ErrForbidden), errors.Is(err, storage.ErrForbidden):
		a.writeError(w, r, http.StatusForbidden, "FORBIDDEN", "Нет доступа к заданию", nil)
	case errors.Is(err, storage.ErrGone):
		a.writeError(w, r, http.StatusGone, "GONE", "Файл удалён", nil)
	case errors.Is(err, chat.ErrConflict), errors.Is(err, storage.ErrConflict):
		a.writeError(w, r, http.StatusConflict, "CONFLICT",
			"Операция конфликтует с текущим состоянием", nil)
	default:
		a.internalError(w, r, err)
	}
}

type createTaskRequest struct {
	ChatID          string   `json:"chat_id"`
	SourceMessageID *string  `json:"source_message_id"`
	AssigneeID      string   `json:"assignee_id"`
	Title           string   `json:"title"`
	Description     *string  `json:"description"`
	Priority        string   `json:"priority"`
	DueDate         *string  `json:"due_date"`
	AttachmentIDs   []string `json:"attachment_ids"`
}

func (a *App) handleCreateTask(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req createTaskRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	description := ""
	if req.Description != nil {
		description = *req.Description
	}
	sourceMessageID := ""
	if req.SourceMessageID != nil {
		sourceMessageID = *req.SourceMessageID
	}
	result, events, err := a.chats.CreateTask(r.Context(), user.ID, user.Role, chat.TaskCreateInput{
		ChatID:          req.ChatID,
		SourceMessageID: sourceMessageID,
		AssigneeID:      req.AssigneeID,
		Title:           req.Title,
		Description:     description,
		Priority:        req.Priority,
		DueDate:         req.DueDate,
		AttachmentIDs:   req.AttachmentIDs,
		IdempotencyKey:  strings.TrimSpace(r.Header.Get("Idempotency-Key")),
	})
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.broadcastEvents(events)
	status := http.StatusCreated
	if !result.Created {
		status = http.StatusOK
	}
	a.writeJSON(w, r, status, result)
}

func (a *App) handleListTasks(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	query := r.URL.Query()
	filter := chat.TaskListFilter{
		Role:      strings.TrimSpace(query.Get("role")),
		Status:    strings.TrimSpace(query.Get("status")),
		Priority:  strings.TrimSpace(query.Get("priority")),
		DueBefore: strings.TrimSpace(query.Get("due_before")),
		Query:     strings.TrimSpace(query.Get("q")),
		Limit:     parseBoundedInt(query.Get("limit"), chat.DefaultTaskPageSize, 1, chat.MaxTaskPageSize),
	}
	if raw := strings.TrimSpace(query.Get("cursor")); raw != "" {
		parsed, err := strconv.Atoi(raw)
		if err != nil || parsed < 0 {
			a.fail(w, r, validationError(map[string]string{"cursor": "некорректный курсор"}))
			return
		}
		filter.Offset = parsed
	}
	if raw := strings.TrimSpace(query.Get("overdue")); raw != "" {
		value, err := strconv.ParseBool(raw)
		if err != nil {
			a.fail(w, r, validationError(map[string]string{"overdue": "допустимо true или false"}))
			return
		}
		filter.Overdue = &value
	}

	page, err := a.chats.ListTasks(r.Context(), user.ID, user.Role, filter)
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, page)
}

func (a *App) handleGetTask(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	task, err := a.chats.GetTask(r.Context(), user.ID, user.Role, r.PathValue("id"))
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, task)
}

type updateTaskRequest struct {
	Title       *string         `json:"title"`
	Description json.RawMessage `json:"description"`
	Priority    *string         `json:"priority"`
	DueDate     json.RawMessage `json:"due_date"`
	AssigneeID  *string         `json:"assignee_id"`
}

func (a *App) handleUpdateTask(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req updateTaskRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	input := chat.TaskUpdateInput{
		Title:      req.Title,
		Priority:   req.Priority,
		AssigneeID: req.AssigneeID,
	}
	if req.Description != nil {
		var value string
		if string(req.Description) != "null" {
			if err := json.Unmarshal(req.Description, &value); err != nil {
				a.fail(w, r, validationError(map[string]string{
					"description": "описание должно быть строкой или null",
				}))
				return
			}
		}
		input.Description = &value
	}
	if req.DueDate != nil {
		input.DueDateSet = true
		if string(req.DueDate) != "null" {
			var value string
			if err := json.Unmarshal(req.DueDate, &value); err != nil {
				a.fail(w, r, validationError(map[string]string{
					"due_date": "дата должна быть строкой YYYY-MM-DD или null",
				}))
				return
			}
			input.DueDate = &value
		}
	}
	if req.Title == nil && req.Description == nil && req.Priority == nil &&
		req.AssigneeID == nil && req.DueDate == nil {
		a.fail(w, r, validationError(map[string]string{"body": "не указано ни одного поля для изменения"}))
		return
	}
	task, events, err := a.chats.UpdateTask(
		r.Context(), user.ID, user.Role, r.PathValue("id"), input,
	)
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, task)
}

type taskStatusRequest struct {
	Status  string  `json:"status"`
	Comment *string `json:"comment"`
}

func (a *App) handleTaskStatus(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req taskStatusRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	comment := ""
	if req.Comment != nil {
		comment = *req.Comment
	}
	task, events, err := a.chats.ChangeTaskStatus(
		r.Context(), user.ID, user.Role, r.PathValue("id"), req.Status, comment,
	)
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, task)
}

type cancelTaskRequest struct {
	Reason *string `json:"reason"`
}

func (a *App) handleCancelTask(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req cancelTaskRequest
	if err := decodeOptionalJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	reason := ""
	if req.Reason != nil {
		reason = *req.Reason
	}
	task, events, err := a.chats.CancelTask(
		r.Context(), user.ID, user.Role, r.PathValue("id"), reason,
	)
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, task)
}

type reopenTaskRequest struct {
	Comment *string `json:"comment"`
}

func (a *App) handleReopenTask(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req reopenTaskRequest
	if err := decodeOptionalJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	comment := ""
	if req.Comment != nil {
		comment = *req.Comment
	}
	task, events, err := a.chats.ReopenTask(
		r.Context(), user.ID, user.Role, r.PathValue("id"), comment,
	)
	if err != nil {
		a.failTask(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, task)
}

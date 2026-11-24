package chat

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"sort"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"

	"lanchat/server/internal/storage"
	"lanchat/server/internal/store"
)

// ---------------------------------------------------------------------------
// Task helpers

const taskColumns = `t.id, t.chat_id, t.source_message_id, t.creator_id,
	t.assignee_id, t.title, t.description, t.priority, t.due_date, t.status,
	t.completed_at, t.cancelled_at, t.created_at, t.updated_at,
	t.last_event_seq, t.create_event_seq, t.idempotency_key,
	(SELECT m.id FROM messages m
	 WHERE m.task_id = t.id AND m.kind = 'task'
	 ORDER BY m.created_at, m.id LIMIT 1)`

func companyToday(ctx context.Context, q dbtx) string {
	var zone string
	if err := q.QueryRowContext(ctx,
		`SELECT timezone FROM settings WHERE id = 1`).Scan(&zone); err != nil {
		return time.Now().Format("2006-01-02")
	}
	location, err := time.LoadLocation(strings.TrimSpace(zone))
	if err != nil {
		location = time.Local
	}
	return time.Now().In(location).Format("2006-01-02")
}

func stepStringPtr(value sql.NullString) *string {
	if !value.Valid {
		return nil
	}
	copied := value.String
	return &copied
}

func scanTask(row scanner, today string) (Task, error) {
	var (
		task        Task
		sourceID    sql.NullString
		dueDate     sql.NullString
		completedAt sql.NullString
		cancelledAt sql.NullString
		cardID      sql.NullString
		idempotency sql.NullString
	)
	if err := row.Scan(
		&task.ID, &task.ChatID, &sourceID, &task.CreatorID, &task.AssigneeID,
		&task.Title, &task.Description, &task.Priority, &dueDate, &task.Status,
		&completedAt, &cancelledAt, &task.CreatedAt, &task.UpdatedAt,
		&task.LastEventSeq, &task.CreateEventSeq, &idempotency, &cardID,
	); err != nil {
		return Task{}, err
	}
	task.SourceMessageID = stepStringPtr(sourceID)
	task.DueDate = stepStringPtr(dueDate)
	task.CompletedAt = stepStringPtr(completedAt)
	task.CancelledAt = stepStringPtr(cancelledAt)
	task.TaskCardMessageID = stepStringPtr(cardID)
	task.IdempotencyKey = stepStringPtr(idempotency)
	task.Overdue = dueDate.Valid && task.Status != "done" && task.Status != "cancelled" &&
		dueDate.String < today
	task.Attachments = make([]Attachment, 0)
	task.Events = make([]TaskEvent, 0)
	return task, nil
}

func loadTaskAttachments(ctx context.Context, q dbtx, tasks []*Task) error {
	cardIDs := make([]string, 0, len(tasks))
	for _, task := range tasks {
		if task != nil && task.TaskCardMessageID != nil {
			cardIDs = append(cardIDs, *task.TaskCardMessageID)
		}
	}
	byMessage, err := storage.LoadAttachments(ctx, q, cardIDs)
	if err != nil {
		return fmt.Errorf("load task attachments: %w", err)
	}
	for _, task := range tasks {
		if task == nil || task.TaskCardMessageID == nil {
			continue
		}
		items := byMessage[*task.TaskCardMessageID]
		if items == nil {
			items = []Attachment{}
		}
		task.Attachments = items
	}
	return nil
}

func loadTaskEvents(ctx context.Context, q dbtx, taskID string) ([]TaskEvent, error) {
	rows, err := q.QueryContext(ctx, `
		SELECT id, task_id, actor_id, type, from_status, to_status,
		       details_json, created_at
		FROM task_events WHERE task_id = ?
		ORDER BY created_at, id`, taskID)
	if err != nil {
		return nil, fmt.Errorf("list task events: %w", err)
	}
	defer rows.Close()

	events := make([]TaskEvent, 0, 4)
	for rows.Next() {
		var (
			event      TaskEvent
			actorID    sql.NullString
			fromStatus sql.NullString
			toStatus   sql.NullString
			details    string
		)
		if err := rows.Scan(&event.ID, &event.TaskID, &actorID, &event.Type,
			&fromStatus, &toStatus, &details, &event.CreatedAt); err != nil {
			return nil, fmt.Errorf("scan task event: %w", err)
		}
		event.ActorID = stepStringPtr(actorID)
		event.FromStatus = stepStringPtr(fromStatus)
		event.ToStatus = stepStringPtr(toStatus)
		if strings.TrimSpace(details) == "" || !json.Valid([]byte(details)) {
			details = "{}"
		}
		event.Payload = []byte(details)
		events = append(events, event)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate task events: %w", err)
	}
	return events, nil
}

func loadTask(ctx context.Context, q dbtx, taskID, today string, includeEvents bool) (Task, error) {
	task, err := scanTask(q.QueryRowContext(ctx,
		`SELECT `+taskColumns+` FROM tasks t WHERE t.id = ?`, taskID), today)
	if errors.Is(err, sql.ErrNoRows) {
		return Task{}, ErrNotFound
	}
	if err != nil {
		return Task{}, fmt.Errorf("load task: %w", err)
	}
	if err := loadTaskAttachments(ctx, q, []*Task{&task}); err != nil {
		return Task{}, err
	}
	if includeEvents {
		events, err := loadTaskEvents(ctx, q, taskID)
		if err != nil {
			return Task{}, err
		}
		task.Events = events
	}
	return task, nil
}

func loadTaskCardMessage(ctx context.Context, q dbtx, taskID string) (Message, error) {
	var messageID string
	err := q.QueryRowContext(ctx, `
		SELECT id FROM messages
		WHERE task_id = ? AND kind = 'task'
		ORDER BY created_at, id LIMIT 1`, taskID).Scan(&messageID)
	if errors.Is(err, sql.ErrNoRows) {
		return Message{}, ErrNotFound
	}
	if err != nil {
		return Message{}, fmt.Errorf("load task card id: %w", err)
	}
	return loadMessage(ctx, q, messageID)
}

func (s *Service) userRole(ctx context.Context, q dbtx, userID string) (string, error) {
	var role string
	err := q.QueryRowContext(ctx, `SELECT role FROM users WHERE id = ?`, userID).Scan(&role)
	if errors.Is(err, sql.ErrNoRows) {
		return "", ErrNotFound
	}
	if err != nil {
		return "", fmt.Errorf("load user role: %w", err)
	}
	return role, nil
}

func loadActiveAssignee(ctx context.Context, q dbtx, assigneeID string) error {
	var status string
	err := q.QueryRowContext(ctx,
		`SELECT status FROM users WHERE id = ?`, assigneeID).Scan(&status)
	if errors.Is(err, sql.ErrNoRows) {
		return validation("assignee_id", "исполнитель не найден")
	}
	if err != nil {
		return fmt.Errorf("load assignee: %w", err)
	}
	if status != "active" {
		return newTaskError(http.StatusUnprocessableEntity, "TASK_ASSIGNEE_DISABLED",
			"Исполнитель отключён", map[string]any{"assignee_id": assigneeID})
	}
	return nil
}

func normalizeTaskContent(title, description string) (string, string, error) {
	title = strings.TrimSpace(title)
	if title == "" {
		return "", "", validation("title", "заголовок обязателен")
	}
	if utf8.RuneCountInString(title) > MaxTaskTitleRunes {
		return "", "", validation("title", "заголовок не должен превышать 200 символов")
	}
	if utf8.RuneCountInString(description) > MaxTaskDescriptionRunes {
		return "", "", validation("description", "описание не должно превышать 10000 символов")
	}
	return title, description, nil
}

func parseTaskDueDate(raw string) (*string, error) {
	raw = strings.TrimSpace(raw)
	if raw == "" {
		return nil, validation("due_date", "дата обязательна для приоритета deadline")
	}
	parsed, err := time.Parse("2006-01-02", raw)
	if err != nil || parsed.Format("2006-01-02") != raw {
		return nil, validation("due_date", "дата должна быть в формате YYYY-MM-DD")
	}
	normalized := parsed.Format("2006-01-02")
	return &normalized, nil
}

func validateTaskPriorityDate(priority string, dueDate *string, today string) error {
	switch priority {
	case "normal", "urgent":
		if dueDate != nil {
			return newTaskError(http.StatusUnprocessableEntity, "TASK_PRIORITY_DATE_CONFLICT",
				"Для этого приоритета дата запрещена", map[string]any{
					"priority": priority,
					"due_date": *dueDate,
				})
		}
	case "deadline":
		if dueDate == nil {
			return newTaskError(http.StatusUnprocessableEntity, "TASK_PRIORITY_DATE_CONFLICT",
				"Для задания «К сроку» дата обязательна", map[string]any{
					"priority": priority,
					"due_date": nil,
				})
		}
		if *dueDate < today {
			return newTaskError(http.StatusUnprocessableEntity, "TASK_DUE_DATE_IN_PAST",
				"Дата не может быть в прошлом", map[string]any{
					"due_date": *dueDate,
					"today":    today,
				})
		}
	default:
		return validation("priority", "приоритет должен быть normal, deadline или urgent")
	}
	return nil
}

func (s *Service) taskRecipients(ctx context.Context, q dbtx, task Task) ([]string, error) {
	recipients, err := chatRecipients(ctx, q, task.ChatID)
	if err != nil {
		return nil, err
	}
	recipients = append(recipients, task.CreatorID, task.AssigneeID)
	rows, err := q.QueryContext(ctx,
		`SELECT id FROM users WHERE role = 'admin' AND status = 'active'`)
	if err != nil {
		return nil, fmt.Errorf("list task admin recipients: %w", err)
	}
	defer rows.Close()
	for rows.Next() {
		var adminID string
		if err := rows.Scan(&adminID); err != nil {
			return nil, fmt.Errorf("scan task admin recipient: %w", err)
		}
		recipients = append(recipients, adminID)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate task admin recipients: %w", err)
	}
	return uniqueStrings(recipients), nil
}

func insertTaskEvent(
	ctx context.Context,
	tx *sql.Tx,
	taskID, actorID, eventType, fromStatus, toStatus, ts string,
	details map[string]any,
) error {
	if details == nil {
		details = map[string]any{}
	}
	raw, err := json.Marshal(details)
	if err != nil {
		return fmt.Errorf("marshal task event: %w", err)
	}
	var actor any
	if actorID != "" {
		actor = actorID
	}
	var from any
	if fromStatus != "" {
		from = fromStatus
	}
	var to any
	if toStatus != "" {
		to = toStatus
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO task_events
			(id, task_id, actor_id, type, from_status, to_status, details_json, created_at)
		VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
		generateID(), taskID, actor, eventType, from, to, string(raw), ts,
	); err != nil {
		return fmt.Errorf("insert task event: %w", err)
	}
	return nil
}

// ---------------------------------------------------------------------------
// Task event helpers

func (s *Service) writeTaskEvent(
	ctx context.Context,
	tx *sql.Tx,
	taskID, eventType, actorID, ts, today string,
	extra map[string]any,
) (Task, Event, error) {
	seq, err := insertEvent(ctx, tx, eventType, actorID, "", ts)
	if err != nil {
		return Task{}, Event{}, err
	}
	// insertEvent needs the chat id for routing; fill it through the task row
	// so callers do not have to pass chat_id twice.
	var chatID string
	if err := tx.QueryRowContext(ctx,
		`SELECT chat_id FROM tasks WHERE id = ?`, taskID).Scan(&chatID); err != nil {
		return Task{}, Event{}, fmt.Errorf("load task chat id: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE events SET chat_id = ? WHERE seq = ?`, chatID, seq); err != nil {
		return Task{}, Event{}, fmt.Errorf("set task event chat: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE tasks SET last_event_seq = ? WHERE id = ?`, seq, taskID); err != nil {
		return Task{}, Event{}, fmt.Errorf("set task last event seq: %w", err)
	}
	task, err := loadTask(ctx, tx, taskID, today, true)
	if err != nil {
		return Task{}, Event{}, err
	}
	data := map[string]any{"task": task}
	for key, value := range extra {
		data[key] = value
	}
	if err := setEventData(ctx, tx, seq, data); err != nil {
		return Task{}, Event{}, err
	}
	recipients, err := s.taskRecipients(ctx, tx, task)
	if err != nil {
		return Task{}, Event{}, err
	}
	event, err := makeEvent(seq, eventType, ts, chatID, data, recipients)
	if err != nil {
		return Task{}, Event{}, err
	}
	return task, event, nil
}

// ---------------------------------------------------------------------------
// Task attachment refs (ACL only; never retention protection)

func addTaskAttachmentRefs(
	ctx context.Context,
	tx *sql.Tx,
	taskID, userID, messageID, refType, ts string,
) ([]string, error) {
	if messageID == "" {
		return nil, nil
	}
	rows, err := tx.QueryContext(ctx, `
		SELECT id, blob_id FROM attachments
		WHERE message_id = ? AND deleted_at IS NULL`, messageID)
	if err != nil {
		return nil, fmt.Errorf("list task attachments: %w", err)
	}
	type attachmentRow struct {
		id     string
		blobID string
	}
	items := make([]attachmentRow, 0, 2)
	for rows.Next() {
		var (
			item   attachmentRow
			blobID sql.NullString
		)
		if err := rows.Scan(&item.id, &blobID); err != nil {
			rows.Close()
			return nil, fmt.Errorf("scan task attachment: %w", err)
		}
		if blobID.Valid {
			item.blobID = blobID.String
		}
		items = append(items, item)
	}
	if err := rows.Close(); err != nil {
		return nil, fmt.Errorf("close task attachments: %w", err)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate task attachments: %w", err)
	}

	blobIDs := make([]string, 0, len(items))
	for _, item := range items {
		result, err := tx.ExecContext(ctx, `
			INSERT INTO attachment_refs
				(id, attachment_id, ref_type, ref_id, user_id, created_at)
			SELECT ?, ?, ?, ?, ?, ?
			WHERE NOT EXISTS (
				SELECT 1 FROM attachment_refs
				WHERE attachment_id = ? AND ref_type = ? AND ref_id = ?
				  AND revoked_at IS NULL
			)`,
			generateID(), item.id, refType, taskID, userID, ts,
			item.id, refType, taskID,
		)
		if err != nil {
			return nil, fmt.Errorf("insert task attachment ref: %w", err)
		}
		affected, err := result.RowsAffected()
		if err != nil {
			return nil, fmt.Errorf("task attachment ref rows: %w", err)
		}
		if affected > 0 && item.blobID != "" {
			blobIDs = append(blobIDs, item.blobID)
		}
	}
	return blobIDs, nil
}

func recomputeTaskBlobs(ctx context.Context, tx *sql.Tx, blobIDs []string) error {
	seen := make(map[string]bool, len(blobIDs))
	for _, blobID := range blobIDs {
		if blobID == "" || seen[blobID] {
			continue
		}
		seen[blobID] = true
		if _, err := storage.RecomputeBlobCounters(ctx, tx, blobID); err != nil {
			return err
		}
	}
	return nil
}

func activateTaskAttachmentRefs(
	ctx context.Context,
	tx *sql.Tx,
	taskID, creatorID, cardMessageID, sourceMessageID, ts string,
) error {
	blobs, err := addTaskAttachmentRefs(ctx, tx, taskID, creatorID, cardMessageID, "task", ts)
	if err != nil {
		return err
	}
	sourceBlobs, err := addTaskAttachmentRefs(ctx, tx, taskID, creatorID, sourceMessageID, "task_source", ts)
	if err != nil {
		return err
	}
	return recomputeTaskBlobs(ctx, tx, append(blobs, sourceBlobs...))
}

func deactivateTaskAttachmentRefs(ctx context.Context, tx *sql.Tx, taskID, ts string) error {
	rows, err := tx.QueryContext(ctx, `
		SELECT DISTINCT a.blob_id
		FROM attachment_refs ar
		JOIN attachments a ON a.id = ar.attachment_id
		WHERE ar.ref_id = ? AND ar.ref_type IN ('task', 'task_source')
		  AND ar.revoked_at IS NULL`, taskID)
	if err != nil {
		return fmt.Errorf("list task attachment ref blobs: %w", err)
	}
	blobIDs := make([]string, 0, 2)
	for rows.Next() {
		var blobID sql.NullString
		if err := rows.Scan(&blobID); err != nil {
			rows.Close()
			return fmt.Errorf("scan task attachment ref blob: %w", err)
		}
		if blobID.Valid {
			blobIDs = append(blobIDs, blobID.String)
		}
	}
	if err := rows.Close(); err != nil {
		return fmt.Errorf("close task attachment ref blobs: %w", err)
	}
	if err := rows.Err(); err != nil {
		return fmt.Errorf("iterate task attachment ref blobs: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE attachment_refs SET revoked_at = ?
		WHERE ref_id = ? AND ref_type IN ('task', 'task_source')
		  AND revoked_at IS NULL`, ts, taskID); err != nil {
		return fmt.Errorf("revoke task attachment refs: %w", err)
	}
	return recomputeTaskBlobs(ctx, tx, blobIDs)
}

// ---------------------------------------------------------------------------
// Create

func (s *Service) CreateTask(
	ctx context.Context,
	actorID, actorRole string,
	input TaskCreateInput,
) (TaskCreateResult, []Event, error) {
	if actorRole != "manager" && actorRole != "admin" {
		return TaskCreateResult{}, nil, newTaskError(http.StatusForbidden, "FORBIDDEN",
			"Создавать задания могут только manager/admin", nil)
	}
	input.ChatID = strings.TrimSpace(input.ChatID)
	input.SourceMessageID = strings.TrimSpace(input.SourceMessageID)
	input.AssigneeID = strings.TrimSpace(input.AssigneeID)
	input.IdempotencyKey = strings.TrimSpace(input.IdempotencyKey)
	if input.ChatID == "" || !validUUID(input.ChatID) {
		return TaskCreateResult{}, nil, validation("chat_id", "chat_id должен быть UUID")
	}
	if input.AssigneeID == "" || !validUUID(input.AssigneeID) {
		return TaskCreateResult{}, nil, validation("assignee_id", "assignee_id должен быть UUID")
	}
	if input.SourceMessageID != "" && !validUUID(input.SourceMessageID) {
		return TaskCreateResult{}, nil, validation("source_message_id", "source_message_id должен быть UUID")
	}
	if utf8.RuneCountInString(input.IdempotencyKey) > 200 {
		return TaskCreateResult{}, nil, validation("Idempotency-Key", "ключ идемпотентности слишком длинный")
	}
	title, description, err := normalizeTaskContent(input.Title, input.Description)
	if err != nil {
		return TaskCreateResult{}, nil, err
	}
	priority := strings.TrimSpace(input.Priority)
	if priority == "" {
		return TaskCreateResult{}, nil, validation("priority", "приоритет обязателен")
	}
	var dueDate *string
	if input.DueDate != nil {
		dueDate, err = parseTaskDueDate(*input.DueDate)
		if err != nil {
			return TaskCreateResult{}, nil, err
		}
	}
	if len(input.AttachmentIDs) > MaxTaskAttachments {
		return TaskCreateResult{}, nil, validation("attachment_ids", "не более 10 вложений")
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("begin create task: %w", err)
	}
	defer tx.Rollback()

	today := companyToday(ctx, tx)
	if err := validateTaskPriorityDate(priority, dueDate, today); err != nil {
		return TaskCreateResult{}, nil, err
	}

	if input.IdempotencyKey != "" {
		var existingID string
		err := tx.QueryRowContext(ctx, `
			SELECT id FROM tasks
			WHERE creator_id = ? AND idempotency_key = ?`,
			actorID, input.IdempotencyKey).Scan(&existingID)
		if err == nil {
			task, loadErr := loadTask(ctx, tx, existingID, today, true)
			if loadErr != nil {
				return TaskCreateResult{}, nil, loadErr
			}
			if !sameTaskCreateRequest(task, input, title, description, priority, dueDate) {
				return TaskCreateResult{}, nil, newTaskError(http.StatusConflict,
					"IDEMPOTENCY_MISMATCH",
					"Idempotency-Key уже использован с другими данными", nil)
			}
			message, loadErr := loadTaskCardMessage(ctx, tx, existingID)
			if loadErr != nil {
				return TaskCreateResult{}, nil, loadErr
			}
			if err := commit(tx); err != nil {
				return TaskCreateResult{}, nil, err
			}
			return TaskCreateResult{
				Task: task, Message: message, Seq: task.CreateEventSeq, Created: false,
			}, nil, nil
		}
		if !errors.Is(err, sql.ErrNoRows) {
			return TaskCreateResult{}, nil, fmt.Errorf("check task idempotency: %w", err)
		}
	}

	var chatType string
	err = tx.QueryRowContext(ctx,
		`SELECT type FROM chats WHERE id = ? AND deleted_at IS NULL`, input.ChatID,
	).Scan(&chatType)
	if errors.Is(err, sql.ErrNoRows) {
		return TaskCreateResult{}, nil, ErrNotFound
	}
	if err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("load task chat: %w", err)
	}
	if _, err := loadMember(ctx, tx, input.ChatID, actorID); err != nil {
		return TaskCreateResult{}, nil, err
	}
	if err := loadActiveAssignee(ctx, tx, input.AssigneeID); err != nil {
		return TaskCreateResult{}, nil, err
	}

	if input.SourceMessageID != "" {
		var (
			sourceChat   string
			sourceSender sql.NullString
			deletedAt    sql.NullString
		)
		err := tx.QueryRowContext(ctx, `
			SELECT chat_id, sender_id, deleted_at FROM messages WHERE id = ?`,
			input.SourceMessageID,
		).Scan(&sourceChat, &sourceSender, &deletedAt)
		if errors.Is(err, sql.ErrNoRows) || (err == nil && sourceChat != input.ChatID) ||
			(err == nil && deletedAt.Valid) {
			return TaskCreateResult{}, nil, validation("source_message_id",
				"исходное сообщение не найдено в этом чате")
		}
		if err != nil {
			return TaskCreateResult{}, nil, fmt.Errorf("load task source message: %w", err)
		}
		if !sourceSender.Valid || sourceSender.String != input.AssigneeID {
			details := map[string]any{"assignee_id": input.AssigneeID}
			if sourceSender.Valid {
				details["expected_assignee_id"] = sourceSender.String
			}
			return TaskCreateResult{}, nil, newTaskError(http.StatusUnprocessableEntity,
				"TASK_ASSIGNEE_CONTEXT_MISMATCH", "Исполнитель не соответствует контексту", details)
		}
	} else {
		switch chatType {
		case "direct":
			var peer string
			err := tx.QueryRowContext(ctx, `
				SELECT user_id FROM chat_members
				WHERE chat_id = ? AND user_id <> ? LIMIT 1`,
				input.ChatID, actorID).Scan(&peer)
			if errors.Is(err, sql.ErrNoRows) {
				return TaskCreateResult{}, nil, newTaskError(http.StatusUnprocessableEntity,
					"TASK_ASSIGNEE_CONTEXT_MISMATCH", "Исполнитель не соответствует контексту",
					map[string]any{"assignee_id": input.AssigneeID})
			}
			if err != nil {
				return TaskCreateResult{}, nil, fmt.Errorf("load direct peer: %w", err)
			}
			if input.AssigneeID != peer && input.AssigneeID != actorID {
				return TaskCreateResult{}, nil, newTaskError(http.StatusUnprocessableEntity,
					"TASK_ASSIGNEE_CONTEXT_MISMATCH", "Исполнитель не соответствует контексту",
					map[string]any{
						"assignee_id":          input.AssigneeID,
						"expected_assignee_id": peer,
					})
			}
		case "saved":
			if input.AssigneeID != actorID {
				return TaskCreateResult{}, nil, newTaskError(http.StatusUnprocessableEntity,
					"TASK_ASSIGNEE_CONTEXT_MISMATCH", "Исполнитель не соответствует контексту",
					map[string]any{"assignee_id": input.AssigneeID})
			}
		default:
			return TaskCreateResult{}, nil, newTaskError(http.StatusUnprocessableEntity,
				"TASK_ASSIGNEE_CONTEXT_MISMATCH",
				"Для группового чата нужен source_message_id", map[string]any{
					"assignee_id": input.AssigneeID,
					"chat_type":   chatType,
				})
		}
	}

	ts := now()
	taskID := generateID()
	messageID := generateID()
	var sourceValue any
	if input.SourceMessageID != "" {
		sourceValue = input.SourceMessageID
	}
	var dueValue any
	if dueDate != nil {
		dueValue = *dueDate
	}
	var idempotencyValue any
	if input.IdempotencyKey != "" {
		idempotencyValue = input.IdempotencyKey
	}
	_, err = tx.ExecContext(ctx, `
		INSERT INTO tasks
			(id, chat_id, source_message_id, creator_id, assignee_id, title,
			 description, priority, due_date, status, created_at, updated_at,
			 idempotency_key)
		VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'new', ?, ?, ?)`,
		taskID, input.ChatID, sourceValue, actorID, input.AssigneeID, title,
		description, priority, dueValue, ts, ts, idempotencyValue,
	)
	if err != nil {
		if isUniqueViolation(err) && input.IdempotencyKey != "" {
			// Lost a race with an identical Idempotency-Key. Return the
			// winner like the chat client_msg_id path does.
			_ = tx.Rollback()
			var existingID string
			if scanErr := s.db.QueryRowContext(ctx, `
				SELECT id FROM tasks WHERE creator_id = ? AND idempotency_key = ?`,
				actorID, input.IdempotencyKey).Scan(&existingID); scanErr != nil {
				return TaskCreateResult{}, nil, ErrConflict
			}
			task, loadErr := loadTask(ctx, s.db, existingID, today, true)
			if loadErr != nil {
				return TaskCreateResult{}, nil, loadErr
			}
			message, loadErr := loadTaskCardMessage(ctx, s.db, existingID)
			if loadErr != nil {
				return TaskCreateResult{}, nil, loadErr
			}
			return TaskCreateResult{
				Task: task, Message: message, Seq: task.CreateEventSeq, Created: false,
			}, nil, nil
		}
		return TaskCreateResult{}, nil, fmt.Errorf("insert task: %w", err)
	}
	if err := insertTaskEvent(ctx, tx, taskID, actorID, "created", "", "new", ts,
		map[string]any{
			"assignee_id":       input.AssigneeID,
			"priority":          priority,
			"due_date":          dueValue,
			"source_message_id": sourceValue,
			"attachment_ids":    input.AttachmentIDs,
		}); err != nil {
		return TaskCreateResult{}, nil, err
	}

	if _, err := tx.ExecContext(ctx, `
		INSERT INTO messages (id, chat_id, sender_id, kind, text, task_id, created_at)
		VALUES (?, ?, ?, 'task', '', ?, ?)`,
		messageID, input.ChatID, actorID, taskID, ts,
	); err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("insert task card: %w", err)
	}

	nowTime, err := store.ParseTime(ts)
	if err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("parse task timestamp: %w", err)
	}
	if len(input.AttachmentIDs) > 0 {
		if _, err := storage.LinkAttachmentsToMessage(
			ctx, tx, actorID, messageID, input.AttachmentIDs, nowTime,
		); err != nil {
			return TaskCreateResult{}, nil, err
		}
	}
	if err := activateTaskAttachmentRefs(
		ctx, tx, taskID, actorID, messageID, input.SourceMessageID, ts,
	); err != nil {
		return TaskCreateResult{}, nil, err
	}

	seq, err := insertEvent(ctx, tx, "task.created", actorID, input.ChatID, ts)
	if err != nil {
		return TaskCreateResult{}, nil, err
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE messages SET seq = ? WHERE id = ?`, seq, messageID); err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("set task card seq: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE tasks SET last_event_seq = ?, create_event_seq = ? WHERE id = ?`,
		seq, seq, taskID); err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("set task create seq: %w", err)
	}
	if _, err := tx.ExecContext(ctx,
		`UPDATE chats SET updated_at = ? WHERE id = ?`, ts, input.ChatID); err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("touch task chat: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE chat_members SET last_read_seq = ?
		WHERE chat_id = ? AND user_id = ? AND last_read_seq < ?`,
		seq, input.ChatID, actorID, seq); err != nil {
		return TaskCreateResult{}, nil, fmt.Errorf("advance task creator read seq: %w", err)
	}

	task, err := loadTask(ctx, tx, taskID, today, true)
	if err != nil {
		return TaskCreateResult{}, nil, err
	}
	message, err := loadMessage(ctx, tx, messageID)
	if err != nil {
		return TaskCreateResult{}, nil, err
	}
	data := map[string]any{"task": task, "message": message}
	if err := setEventData(ctx, tx, seq, data); err != nil {
		return TaskCreateResult{}, nil, err
	}
	recipients, err := s.taskRecipients(ctx, tx, task)
	if err != nil {
		return TaskCreateResult{}, nil, err
	}
	event, err := makeEvent(seq, "task.created", ts, input.ChatID, data, recipients)
	if err != nil {
		return TaskCreateResult{}, nil, err
	}
	if err := commit(tx); err != nil {
		return TaskCreateResult{}, nil, err
	}
	return TaskCreateResult{Task: task, Message: message, Seq: seq, Created: true},
		[]Event{event}, nil
}

func sameTaskCreateRequest(task Task, input TaskCreateInput, title, description, priority string, dueDate *string) bool {
	if task.ChatID != input.ChatID || task.AssigneeID != input.AssigneeID ||
		task.Title != title || task.Description != description ||
		task.Priority != priority || !sameOptionalString(task.DueDate, dueDate) {
		return false
	}
	source := input.SourceMessageID
	var sourcePtr *string
	if source != "" {
		sourcePtr = &source
	}
	if !sameOptionalString(task.SourceMessageID, sourcePtr) {
		return false
	}
	if len(task.Attachments) != len(input.AttachmentIDs) {
		return false
	}
	want := make(map[string]bool, len(input.AttachmentIDs))
	for _, attachmentID := range input.AttachmentIDs {
		want[strings.TrimSpace(attachmentID)] = true
	}
	for _, attachment := range task.Attachments {
		if !want[attachment.ID] {
			return false
		}
	}
	return true
}

// ---------------------------------------------------------------------------
// List / get

func validateTaskListFilter(filter *TaskListFilter) error {
	switch filter.Role {
	case "", "assignee", "creator", "all":
	default:
		return validation("role", "допустимо assignee, creator или all")
	}
	if filter.Role == "" {
		filter.Role = "assignee"
	}
	switch filter.Status {
	case "", "new", "in_progress", "done", "cancelled":
	default:
		return validation("status", "недопустимый статус")
	}
	switch filter.Priority {
	case "", "normal", "deadline", "urgent":
	default:
		return validation("priority", "недопустимый приоритет")
	}
	if filter.DueBefore != "" {
		parsed, err := parseTaskDueDate(filter.DueBefore)
		if err != nil {
			return validation("due_before", "дата должна быть в формате YYYY-MM-DD")
		}
		filter.DueBefore = *parsed
	}
	if utf8.RuneCountInString(filter.Query) > 200 {
		return validation("q", "поиск не должен превышать 200 символов")
	}
	if filter.Limit <= 0 {
		filter.Limit = DefaultTaskPageSize
	}
	if filter.Limit > MaxTaskPageSize {
		filter.Limit = MaxTaskPageSize
	}
	if filter.Offset < 0 {
		filter.Offset = 0
	}
	return nil
}

func (s *Service) ListTasks(
	ctx context.Context,
	actorID, actorRole string,
	filter TaskListFilter,
) (TaskPage, error) {
	if err := validateTaskListFilter(&filter); err != nil {
		return TaskPage{}, err
	}
	if filter.Role == "all" && actorRole != "admin" {
		return TaskPage{}, newTaskError(http.StatusForbidden, "FORBIDDEN",
			"Просмотр всех заданий доступен только администратору",
			map[string]any{"role": "all"})
	}
	today := companyToday(ctx, s.db)

	where := make([]string, 0, 6)
	args := make([]any, 0, 8)
	switch filter.Role {
	case "assignee":
		where = append(where, "t.assignee_id = ?")
		args = append(args, actorID)
	case "creator":
		where = append(where, "t.creator_id = ?")
		args = append(args, actorID)
	case "all":
		// Admin only; no owner filter.
	}
	if filter.Status != "" {
		where = append(where, "t.status = ?")
		args = append(args, filter.Status)
	}
	if filter.Priority != "" {
		where = append(where, "t.priority = ?")
		args = append(args, filter.Priority)
	}
	if filter.Overdue != nil {
		if *filter.Overdue {
			where = append(where,
				"t.due_date IS NOT NULL AND t.due_date < ? AND t.status IN ('new','in_progress')")
			args = append(args, today)
		} else {
			where = append(where,
				"(t.due_date IS NULL OR t.due_date >= ? OR t.status IN ('done','cancelled'))")
			args = append(args, today)
		}
	}
	if filter.DueBefore != "" {
		where = append(where, "t.due_date IS NOT NULL AND t.due_date <= ?")
		args = append(args, filter.DueBefore)
	}
	if filter.Query != "" {
		like := "%" + filter.Query + "%"
		where = append(where, `(t.title LIKE ? COLLATE NOCASE OR t.description LIKE ? COLLATE NOCASE)`)
		args = append(args, like, like)
	}
	condition := ""
	if len(where) > 0 {
		condition = " WHERE " + strings.Join(where, " AND ")
	}
	query := `SELECT ` + taskColumns + ` FROM tasks t` + condition + `
		ORDER BY
			CASE
				WHEN t.priority = 'urgent' AND t.status IN ('new','in_progress') THEN 0
				WHEN t.due_date IS NOT NULL AND t.due_date < ?
				     AND t.status IN ('new','in_progress') THEN 1
				WHEN t.due_date IS NOT NULL THEN 2
				ELSE 3
			END,
			t.due_date ASC, t.created_at DESC, t.id DESC
		LIMIT ? OFFSET ?`
	args = append(args, today, filter.Limit+1, filter.Offset)

	rows, err := s.db.QueryContext(ctx, query, args...)
	if err != nil {
		return TaskPage{}, fmt.Errorf("list tasks: %w", err)
	}
	tasks := make([]Task, 0, filter.Limit+1)
	for rows.Next() {
		task, err := scanTask(rows, today)
		if err != nil {
			rows.Close()
			return TaskPage{}, fmt.Errorf("scan task: %w", err)
		}
		tasks = append(tasks, task)
	}
	if err := rows.Close(); err != nil {
		return TaskPage{}, fmt.Errorf("close tasks: %w", err)
	}
	if err := rows.Err(); err != nil {
		return TaskPage{}, fmt.Errorf("iterate tasks: %w", err)
	}

	page := TaskPage{Items: make([]Task, 0, filter.Limit)}
	hasMore := len(tasks) > filter.Limit
	if hasMore {
		tasks = tasks[:filter.Limit]
	}
	pointers := make([]*Task, len(tasks))
	for i := range tasks {
		pointers[i] = &tasks[i]
	}
	if err := loadTaskAttachments(ctx, s.db, pointers); err != nil {
		return TaskPage{}, err
	}
	page.Items = tasks
	page.HasMore = hasMore
	if hasMore {
		next := strconv.Itoa(filter.Offset + len(tasks))
		page.NextCursor = &next
	}
	return page, nil
}

func (s *Service) GetTask(ctx context.Context, actorID, actorRole, taskID string) (Task, error) {
	today := companyToday(ctx, s.db)
	task, err := loadTask(ctx, s.db, strings.TrimSpace(taskID), today, true)
	if err != nil {
		return Task{}, err
	}
	if actorRole == "admin" || task.CreatorID == actorID || task.AssigneeID == actorID {
		return task, nil
	}
	if _, err := loadMember(ctx, s.db, task.ChatID, actorID); err != nil {
		if errors.Is(err, ErrForbidden) || errors.Is(err, ErrNotFound) {
			return Task{}, taskForbidden()
		}
		return Task{}, err
	}
	return task, nil
}

// ---------------------------------------------------------------------------
// Update

func canEditTask(actorID, actorRole string, task Task) bool {
	if actorRole == "admin" {
		return true
	}
	return actorRole == "manager" && task.CreatorID == actorID
}

func canChangeTaskStatus(actorID, actorRole string, task Task) bool {
	if actorRole == "admin" || task.AssigneeID == actorID {
		return true
	}
	return actorRole == "manager" && task.CreatorID == actorID
}

func canCancelTask(actorID, actorRole string, task Task) bool {
	if actorRole == "admin" {
		return true
	}
	return actorRole == "manager" && task.CreatorID == actorID
}

func (s *Service) UpdateTask(
	ctx context.Context,
	actorID, actorRole, taskID string,
	input TaskUpdateInput,
) (Task, []Event, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Task{}, nil, fmt.Errorf("begin update task: %w", err)
	}
	defer tx.Rollback()

	today := companyToday(ctx, tx)
	task, err := loadTask(ctx, tx, strings.TrimSpace(taskID), today, true)
	if err != nil {
		return Task{}, nil, err
	}
	if !canEditTask(actorID, actorRole, task) {
		return Task{}, nil, taskForbidden()
	}
	if input.AssigneeID != nil && actorRole != "admin" {
		return Task{}, nil, newTaskError(http.StatusForbidden, "FORBIDDEN",
			"Переназначать задание может только администратор", nil)
	}

	var changed []string
	details := map[string]any{}
	newTitle := task.Title
	newDescription := task.Description
	newPriority := task.Priority
	newDue := task.DueDate
	newAssignee := task.AssigneeID

	if input.Title != nil {
		value := strings.TrimSpace(*input.Title)
		if value == "" {
			return Task{}, nil, validation("title", "заголовок обязателен")
		}
		if utf8.RuneCountInString(value) > MaxTaskTitleRunes {
			return Task{}, nil, validation("title", "заголовок не должен превышать 200 символов")
		}
		if value != task.Title {
			newTitle = value
			changed = append(changed, "title")
			details["title"] = map[string]any{"from": task.Title, "to": value}
		}
	}
	if input.Description != nil {
		value := *input.Description
		if utf8.RuneCountInString(value) > MaxTaskDescriptionRunes {
			return Task{}, nil, validation("description", "описание не должно превышать 10000 символов")
		}
		if value != task.Description {
			newDescription = value
			changed = append(changed, "description")
		}
	}
	if input.Priority != nil {
		value := strings.TrimSpace(*input.Priority)
		if value != task.Priority {
			newPriority = value
			changed = append(changed, "priority")
			details["priority"] = map[string]any{"from": task.Priority, "to": value}
		}
	}
	if input.DueDateSet {
		normalizedDue := input.DueDate
		if normalizedDue != nil {
			parsed, err := parseTaskDueDate(*normalizedDue)
			if err != nil {
				return Task{}, nil, err
			}
			normalizedDue = parsed
		}
		if !sameOptionalString(normalizedDue, task.DueDate) {
			newDue = normalizedDue
			changed = append(changed, "due_date")
			details["due_date"] = map[string]any{
				"from": optionalStringValue(task.DueDate),
				"to":   optionalStringValue(normalizedDue),
			}
		}
	}
	if input.AssigneeID != nil {
		value := strings.TrimSpace(*input.AssigneeID)
		if !validUUID(value) {
			return Task{}, nil, validation("assignee_id", "assignee_id должен быть UUID")
		}
		if err := loadActiveAssignee(ctx, tx, value); err != nil {
			return Task{}, nil, err
		}
		if value != task.AssigneeID {
			newAssignee = value
			changed = append(changed, "assignee_id")
			details["assignee_id"] = map[string]any{"from": task.AssigneeID, "to": value}
		}
	}
	if len(changed) == 0 {
		if err := commit(tx); err != nil {
			return Task{}, nil, err
		}
		return task, nil, nil
	}
	if err := validateTaskPriorityDate(newPriority, newDue, today); err != nil {
		return Task{}, nil, err
	}

	ts := now()
	if _, err := tx.ExecContext(ctx, `
		UPDATE tasks SET title = ?, description = ?, priority = ?, due_date = ?,
			assignee_id = ?, updated_at = ? WHERE id = ?`,
		newTitle, newDescription, newPriority, optionalStringValue(newDue),
		newAssignee, ts, task.ID,
	); err != nil {
		return Task{}, nil, fmt.Errorf("update task: %w", err)
	}
	eventType := "updated"
	if newAssignee != task.AssigneeID {
		eventType = "reassigned"
	}
	if err := insertTaskEvent(ctx, tx, task.ID, actorID, eventType,
		task.Status, task.Status, ts, map[string]any{
			"changed_fields": changed,
			"old":            details,
		}); err != nil {
		return Task{}, nil, err
	}
	updated, event, err := s.writeTaskEvent(ctx, tx, task.ID, "task.updated",
		actorID, ts, today, map[string]any{"changed_fields": changed})
	if err != nil {
		return Task{}, nil, err
	}
	if err := commit(tx); err != nil {
		return Task{}, nil, err
	}
	return updated, []Event{event}, nil
}

func sameOptionalString(a, b *string) bool {
	if a == nil || b == nil {
		return a == nil && b == nil
	}
	return *a == *b
}

func optionalStringValue(value *string) any {
	if value == nil {
		return nil
	}
	return *value
}

// ---------------------------------------------------------------------------
// Status / cancel / reopen

func validateTaskStatusTransition(from, to string) error {
	if from == to {
		return nil
	}
	switch from {
	case "new":
		if to == "in_progress" || to == "done" {
			return nil
		}
	case "in_progress":
		if to == "done" {
			return nil
		}
	}
	return newTaskError(http.StatusConflict, "TASK_INVALID_TRANSITION",
		"Недопустимый переход статуса", map[string]any{"from": from, "to": to})
}

func (s *Service) ChangeTaskStatus(
	ctx context.Context,
	actorID, actorRole, taskID, status, comment string,
) (Task, []Event, error) {
	status = strings.TrimSpace(status)
	if status != "in_progress" && status != "done" {
		return Task{}, nil, validation("status", "допустимо in_progress или done")
	}
	comment = strings.TrimSpace(comment)
	if utf8.RuneCountInString(comment) > MaxTaskCommentRunes {
		return Task{}, nil, validation("comment", "комментарий не должен превышать 2000 символов")
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Task{}, nil, fmt.Errorf("begin task status: %w", err)
	}
	defer tx.Rollback()

	today := companyToday(ctx, tx)
	task, err := loadTask(ctx, tx, strings.TrimSpace(taskID), today, true)
	if err != nil {
		return Task{}, nil, err
	}
	if !canChangeTaskStatus(actorID, actorRole, task) {
		return Task{}, nil, taskForbidden()
	}
	if err := validateTaskStatusTransition(task.Status, status); err != nil {
		return Task{}, nil, err
	}
	if task.Status == status {
		if err := commit(tx); err != nil {
			return Task{}, nil, err
		}
		return task, nil, nil
	}

	ts := now()
	var completed any
	if status == "done" {
		completed = ts
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE tasks SET status = ?, completed_at = ?, updated_at = ? WHERE id = ?`,
		status, completed, ts, task.ID,
	); err != nil {
		return Task{}, nil, fmt.Errorf("update task status: %w", err)
	}
	if status == "done" {
		if err := deactivateTaskAttachmentRefs(ctx, tx, task.ID, ts); err != nil {
			return Task{}, nil, err
		}
	}
	eventDetails := map[string]any{"comment": comment}
	if err := insertTaskEvent(ctx, tx, task.ID, actorID, "status_changed",
		task.Status, status, ts, eventDetails); err != nil {
		return Task{}, nil, err
	}
	updated, event, err := s.writeTaskEvent(ctx, tx, task.ID, "task.status_changed",
		actorID, ts, today, map[string]any{
			"task_id":         task.ID,
			"chat_id":         task.ChatID,
			"status":          status,
			"previous_status": task.Status,
			"actor_id":        actorID,
			"at":              ts,
			"comment":         comment,
		})
	if err != nil {
		return Task{}, nil, err
	}
	if err := commit(tx); err != nil {
		return Task{}, nil, err
	}
	return updated, []Event{event}, nil
}

func (s *Service) CancelTask(
	ctx context.Context,
	actorID, actorRole, taskID, reason string,
) (Task, []Event, error) {
	reason = strings.TrimSpace(reason)
	if utf8.RuneCountInString(reason) > MaxTaskCommentRunes {
		return Task{}, nil, validation("reason", "причина не должна превышать 2000 символов")
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Task{}, nil, fmt.Errorf("begin cancel task: %w", err)
	}
	defer tx.Rollback()

	today := companyToday(ctx, tx)
	task, err := loadTask(ctx, tx, strings.TrimSpace(taskID), today, true)
	if err != nil {
		return Task{}, nil, err
	}
	if !canCancelTask(actorID, actorRole, task) {
		return Task{}, nil, taskForbidden()
	}
	if task.Status == "cancelled" {
		if err := commit(tx); err != nil {
			return Task{}, nil, err
		}
		return task, nil, nil
	}
	if task.Status == "done" {
		return Task{}, nil, newTaskError(http.StatusConflict, "TASK_INVALID_TRANSITION",
			"Нельзя отменить выполненное задание: сначала переоткройте его",
			map[string]any{"from": task.Status, "to": "cancelled"})
	}

	ts := now()
	if _, err := tx.ExecContext(ctx, `
		UPDATE tasks SET status = 'cancelled', cancelled_at = ?, updated_at = ?
		WHERE id = ?`, ts, ts, task.ID); err != nil {
		return Task{}, nil, fmt.Errorf("cancel task: %w", err)
	}
	if err := deactivateTaskAttachmentRefs(ctx, tx, task.ID, ts); err != nil {
		return Task{}, nil, err
	}
	if err := insertTaskEvent(ctx, tx, task.ID, actorID, "cancelled",
		task.Status, "cancelled", ts, map[string]any{"reason": reason}); err != nil {
		return Task{}, nil, err
	}
	updated, event, err := s.writeTaskEvent(ctx, tx, task.ID, "task.cancelled",
		actorID, ts, today, map[string]any{
			"task_id":  task.ID,
			"chat_id":  task.ChatID,
			"actor_id": actorID,
			"reason":   reason,
			"at":       ts,
		})
	if err != nil {
		return Task{}, nil, err
	}
	if err := commit(tx); err != nil {
		return Task{}, nil, err
	}
	return updated, []Event{event}, nil
}

func (s *Service) ReopenTask(
	ctx context.Context,
	actorID, actorRole, taskID, comment string,
) (Task, []Event, error) {
	comment = strings.TrimSpace(comment)
	if utf8.RuneCountInString(comment) > MaxTaskCommentRunes {
		return Task{}, nil, validation("comment", "комментарий не должен превышать 2000 символов")
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Task{}, nil, fmt.Errorf("begin reopen task: %w", err)
	}
	defer tx.Rollback()

	today := companyToday(ctx, tx)
	task, err := loadTask(ctx, tx, strings.TrimSpace(taskID), today, true)
	if err != nil {
		return Task{}, nil, err
	}
	if actorRole != "admin" && !(actorRole == "manager" && task.CreatorID == actorID) {
		return Task{}, nil, taskForbidden()
	}
	if task.Status != "done" {
		return Task{}, nil, newTaskError(http.StatusConflict, "TASK_INVALID_TRANSITION",
			"Переоткрыть можно только выполненное задание",
			map[string]any{"from": task.Status, "to": "in_progress"})
	}

	ts := now()
	if _, err := tx.ExecContext(ctx, `
		UPDATE tasks SET status = 'in_progress', completed_at = NULL, updated_at = ?
		WHERE id = ?`, ts, task.ID); err != nil {
		return Task{}, nil, fmt.Errorf("reopen task: %w", err)
	}
	if err := activateTaskAttachmentRefs(ctx, tx, task.ID, task.CreatorID,
		taskCardMessageID(task), optionalStringRaw(task.SourceMessageID), ts); err != nil {
		return Task{}, nil, err
	}
	if err := insertTaskEvent(ctx, tx, task.ID, actorID, "reopened",
		"done", "in_progress", ts, map[string]any{"comment": comment}); err != nil {
		return Task{}, nil, err
	}
	updated, event, err := s.writeTaskEvent(ctx, tx, task.ID, "task.reopened",
		actorID, ts, today, map[string]any{
			"task_id":         task.ID,
			"chat_id":         task.ChatID,
			"previous_status": "done",
			"status":          "in_progress",
			"actor_id":        actorID,
			"at":              ts,
			"comment":         comment,
		})
	if err != nil {
		return Task{}, nil, err
	}
	if err := commit(tx); err != nil {
		return Task{}, nil, err
	}
	return updated, []Event{event}, nil
}

func taskCardMessageID(task Task) string {
	if task.TaskCardMessageID == nil {
		return ""
	}
	return *task.TaskCardMessageID
}

func optionalStringRaw(value *string) string {
	if value == nil {
		return ""
	}
	return *value
}

// ---------------------------------------------------------------------------
// Snapshot

func listSnapshotTasks(ctx context.Context, q dbtx, userID, role, today string) ([]Task, error) {
	query := `SELECT ` + taskColumns + ` FROM tasks t`
	var args []any
	if role != "admin" {
		query += ` WHERE t.assignee_id = ? OR t.creator_id = ?`
		args = append(args, userID, userID)
	}
	query += ` ORDER BY t.created_at DESC, t.id DESC`
	rows, err := q.QueryContext(ctx, query, args...)
	if err != nil {
		return nil, fmt.Errorf("snapshot tasks: %w", err)
	}
	tasks := make([]Task, 0, 8)
	for rows.Next() {
		task, err := scanTask(rows, today)
		if err != nil {
			rows.Close()
			return nil, fmt.Errorf("scan snapshot task: %w", err)
		}
		tasks = append(tasks, task)
	}
	if err := rows.Close(); err != nil {
		return nil, fmt.Errorf("close snapshot tasks: %w", err)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate snapshot tasks: %w", err)
	}
	pointers := make([]*Task, len(tasks))
	for i := range tasks {
		pointers[i] = &tasks[i]
	}
	if err := loadTaskAttachments(ctx, q, pointers); err != nil {
		return nil, err
	}
	// Keep deterministic order (created_at DESC, id DESC) and stable output.
	sort.SliceStable(tasks, func(i, j int) bool {
		if tasks[i].CreatedAt != tasks[j].CreatedAt {
			return tasks[i].CreatedAt > tasks[j].CreatedAt
		}
		return tasks[i].ID > tasks[j].ID
	})
	return tasks, nil
}

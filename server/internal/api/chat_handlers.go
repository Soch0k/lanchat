package api

import (
	"errors"
	"net/http"
	"strconv"
	"strings"

	"lanchat/server/internal/chat"
	"lanchat/server/internal/storage"
)

// failChat maps chat service errors to the existing JSON error envelope.
func (a *App) failChat(w http.ResponseWriter, r *http.Request, err error) {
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
	var snapshotErr *chat.SnapshotRequiredError
	if errors.As(err, &snapshotErr) {
		a.writeError(w, r, http.StatusConflict, "SNAPSHOT_REQUIRED",
			"История событий недоступна, требуется снапшот", map[string]any{
				"current_seq":       snapshotErr.CurrentSeq,
				"min_available_seq": snapshotErr.MinAvailableSeq,
				"server_epoch":      snapshotErr.ServerEpoch,
			})
		return
	}
	switch {
	case errors.Is(err, chat.ErrNotFound), errors.Is(err, storage.ErrNotFound):
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Ресурс не найден", nil)
	case errors.Is(err, chat.ErrForbidden), errors.Is(err, storage.ErrForbidden):
		a.writeError(w, r, http.StatusForbidden, "FORBIDDEN", "Нет доступа к чату", nil)
	case errors.Is(err, storage.ErrGone):
		a.writeError(w, r, http.StatusGone, "GONE", "Файл удалён", nil)
	case errors.Is(err, chat.ErrIdempotencyMismatch):
		a.writeError(w, r, http.StatusConflict, "IDEMPOTENCY_MISMATCH",
			"client_msg_id уже использован с другим содержимым", nil)
	case errors.Is(err, chat.ErrPinLimit):
		a.writeError(w, r, http.StatusConflict, "PIN_LIMIT_REACHED",
			"Можно закрепить не более 20 чатов", map[string]any{"limit": chat.MaxPinnedChats})
	case errors.Is(err, chat.ErrConflict), errors.Is(err, storage.ErrConflict):
		a.writeError(w, r, http.StatusConflict, "CONFLICT", "Операция конфликтует с текущим состоянием", nil)
	default:
		a.internalError(w, r, err)
	}
}

// ---------------------------------------------------------------------------
// Chats

func (a *App) handleListChats(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	query := r.URL.Query()
	limit := parseBoundedInt(query.Get("limit"), chat.DefaultPageSize, 1, chat.MaxPageSize)
	offset := 0
	if raw := strings.TrimSpace(query.Get("cursor")); raw != "" {
		parsed, err := strconv.Atoi(raw)
		if err != nil || parsed < 0 {
			a.fail(w, r, validationError(map[string]string{"cursor": "некорректный курсор"}))
			return
		}
		offset = parsed
	}

	page, events, err := a.chats.ListChats(r.Context(), user.ID, limit, offset)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, page)
}

type createChatRequest struct {
	Type      string   `json:"type"`
	Title     *string  `json:"title"`
	MemberIDs []string `json:"member_ids"`
}

func (a *App) handleCreateChat(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req createChatRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	title := ""
	if req.Title != nil {
		title = *req.Title
	}
	created, events, isNew, err := a.chats.CreateChat(
		r.Context(), user.ID, req.Type, title, req.MemberIDs,
	)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	status := http.StatusOK
	if isNew {
		status = http.StatusCreated
	}
	a.writeJSON(w, r, status, created)
}

func (a *App) handleGetChat(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	item, err := a.chats.GetChat(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, item)
}

// ---------------------------------------------------------------------------
// Messages

func (a *App) handleListMessages(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	query := r.URL.Query()
	before := strings.TrimSpace(query.Get("before_id"))
	if before == "" {
		before = strings.TrimSpace(query.Get("before"))
	}
	limit := parseBoundedInt(query.Get("limit"), chat.DefaultPageSize, 1, chat.MaxPageSize)
	page, err := a.chats.ListChatMessages(r.Context(), user.ID, r.PathValue("id"), before, limit)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, page)
}

type sendMessageRequest struct {
	ClientMsgID   string   `json:"client_msg_id"`
	Text          *string  `json:"text"`
	ReplyToID     *string  `json:"reply_to_id"`
	AttachmentIDs []string `json:"attachment_ids"`
}

func (a *App) handleSendMessage(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	if !a.allowUserRequest(w, r, a.messageLimiter) {
		return
	}
	var req sendMessageRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	text := ""
	if req.Text != nil {
		text = *req.Text
	}
	replyTo := ""
	if req.ReplyToID != nil {
		replyTo = *req.ReplyToID
	}
	message, events, created, err := a.chats.SendMessage(
		r.Context(), user.ID, r.PathValue("id"), text, req.ClientMsgID, replyTo,
		req.AttachmentIDs,
	)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	status := http.StatusOK
	if created {
		status = http.StatusCreated
	}
	a.writeJSON(w, r, status, message)
}

type updateMessageRequest struct {
	Text *string `json:"text"`
}

func (a *App) handleUpdateMessage(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req updateMessageRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	text := ""
	if req.Text != nil {
		text = *req.Text
	}
	message, events, err := a.chats.UpdateMessage(r.Context(), user.ID, r.PathValue("id"), text)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, message)
}

func (a *App) handleDeleteMessage(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	events, err := a.chats.DeleteMessage(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	w.WriteHeader(http.StatusNoContent)
}

type readRequest struct {
	LastReadSeq *int64 `json:"last_read_seq"`
}

func (a *App) handleReadChat(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req readRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	if req.LastReadSeq == nil {
		a.fail(w, r, validationError(map[string]string{"last_read_seq": "last_read_seq обязателен"}))
		return
	}
	receipt, events, err := a.chats.MarkRead(r.Context(), user.ID, r.PathValue("id"), *req.LastReadSeq)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, receipt)
}

func (a *App) handleReadMessage(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	receipt, events, err := a.chats.MarkMessageRead(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, receipt)
}

// ---------------------------------------------------------------------------
// Pins

func (a *App) handlePinChat(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	pin, events, err := a.chats.PinChat(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	a.writeJSON(w, r, http.StatusOK, pin)
}

func (a *App) handleUnpinChat(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	events, err := a.chats.UnpinChat(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.broadcastEvents(events)
	w.WriteHeader(http.StatusNoContent)
}

// ---------------------------------------------------------------------------
// Sync / snapshot

func (a *App) handleSync(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	query := r.URL.Query()
	rawSince := strings.TrimSpace(query.Get("since_seq"))
	if rawSince == "" {
		a.fail(w, r, validationError(map[string]string{"since_seq": "since_seq обязателен"}))
		return
	}
	since, err := strconv.ParseInt(rawSince, 10, 64)
	if err != nil || since < 0 {
		a.fail(w, r, validationError(map[string]string{"since_seq": "since_seq должен быть неотрицательным целым"}))
		return
	}
	limit := parseBoundedInt(query.Get("limit"), chat.DefaultSyncLimit, 1, chat.MaxSyncLimit)

	result, err := a.chats.Sync(
		r.Context(), user.ID, since, limit, strings.TrimSpace(query.Get("server_epoch")),
	)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, result)
}

func (a *App) handleSnapshot(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	perChat := 20
	if raw := strings.TrimSpace(r.URL.Query().Get("message_limit_per_chat")); raw != "" {
		parsed, err := strconv.Atoi(raw)
		if err != nil || parsed < 0 || parsed > chat.MaxPageSize {
			a.fail(w, r, validationError(map[string]string{
				"message_limit_per_chat": "допустимо целое от 0 до 100",
			}))
			return
		}
		perChat = parsed
	}
	result, err := a.chats.Snapshot(r.Context(), user.ID, perChat)
	if err != nil {
		a.failChat(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, result)
}

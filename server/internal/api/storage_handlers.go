package api

import (
	"errors"
	"net/http"
	"os"
	"regexp"
	"strconv"
	"strings"

	"lanchat/server/internal/storage"
)

var contentRangePattern = regexp.MustCompile(`^bytes ([0-9]+)-([0-9]+)/([0-9]+)$`)

// failStorage maps storage errors to the protocol error envelope.
func (a *App) failStorage(w http.ResponseWriter, r *http.Request, err error) {
	var validationErr *storage.ValidationError
	if errors.As(err, &validationErr) {
		a.fail(w, r, validationError(validationErr.Fields))
		return
	}
	var tooLarge *storage.FileTooLargeError
	if errors.As(err, &tooLarge) {
		a.writeError(w, r, http.StatusRequestEntityTooLarge, "FILE_TOO_LARGE",
			"Файл больше лимита", map[string]any{
				"size":           tooLarge.Size,
				"max_file_bytes": tooLarge.Max,
			})
		return
	}
	var quota *storage.QuotaExceededError
	if errors.As(err, &quota) {
		a.writeError(w, r, http.StatusInsufficientStorage, "QUOTA_EXCEEDED",
			"Недостаточно места в квоте", map[string]any{
				"used_bytes":      quota.Used,
				"reserved_bytes":  quota.Reserved,
				"size":            quota.Size,
				"quota_effective": quota.Target,
				"protected_bytes": quota.Protected,
			})
		return
	}
	var disk *storage.DiskFullError
	if errors.As(err, &disk) {
		a.writeError(w, r, http.StatusInsufficientStorage, "DISK_FULL",
			"Недостаточно свободного места на диске", map[string]any{
				"disk_free": disk.DiskFree,
				"size":      disk.Size,
				"reserve":   disk.Reserve,
				"reserved":  disk.Reserved,
			})
		return
	}
	var offset *storage.OffsetMismatchError
	if errors.As(err, &offset) {
		a.writeError(w, r, http.StatusConflict, "OFFSET_MISMATCH",
			"Неверный offset чанка", map[string]any{
				"expected_offset": offset.Expected,
				"received_offset": offset.Received,
			})
		return
	}
	var incomplete *storage.UploadIncompleteError
	if errors.As(err, &incomplete) {
		a.writeError(w, r, http.StatusConflict, "UPLOAD_INCOMPLETE",
			"Загружены не все байты", map[string]any{
				"received_bytes": incomplete.Received,
				"declared_size":  incomplete.Declared,
			})
		return
	}
	switch {
	case errors.Is(err, storage.ErrHashMismatch):
		a.writeError(w, r, http.StatusUnprocessableEntity, "VALIDATION",
			"Ошибка валидации", map[string]any{
				"fields": map[string]string{"sha256": "SHA-256 не совпадает с содержимым файла"},
			})
	case errors.Is(err, storage.ErrChunkTooLarge):
		a.writeError(w, r, http.StatusRequestEntityTooLarge, "CHUNK_TOO_LARGE",
			"Чанк превышает declared_size", nil)
	case errors.Is(err, storage.ErrUploadExpired):
		a.writeError(w, r, http.StatusGone, "UPLOAD_EXPIRED",
			"Сессия загрузки истекла", nil)
	case errors.Is(err, storage.ErrUploadLimit):
		w.Header().Set("Retry-After", "30")
		a.writeError(w, r, http.StatusTooManyRequests, "UPLOAD_LIMIT",
			"Слишком много открытых загрузок или резерв квоты пользователя", nil)
	case errors.Is(err, storage.ErrCleanupInProgress):
		w.Header().Set("Retry-After", "5")
		a.writeError(w, r, http.StatusServiceUnavailable, "CLEANUP_IN_PROGRESS",
			"Очистка уже выполняется", nil)
	case errors.Is(err, storage.ErrNotFound):
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Ресурс не найден", nil)
	case errors.Is(err, storage.ErrForbidden):
		a.writeError(w, r, http.StatusForbidden, "FORBIDDEN", "Нет доступа к файлу", nil)
	case errors.Is(err, storage.ErrGone):
		a.writeError(w, r, http.StatusGone, "GONE", "Файл удалён", nil)
	case errors.Is(err, storage.ErrConflict):
		a.writeError(w, r, http.StatusConflict, "CONFLICT",
			"Операция конфликтует с текущим состоянием", nil)
	default:
		a.internalError(w, r, err)
	}
}

// ---------------------------------------------------------------------------
// Uploads

type uploadStartRequest struct {
	Filename string `json:"filename"`
	Size     *int64 `json:"size"`
	SHA256   string `json:"sha256"`
	MIME     string `json:"mime"`
}

func (a *App) handleStartUpload(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	if !a.allowUserRequest(w, r, a.uploadLimiter) {
		return
	}
	var req uploadStartRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	fields := map[string]string{}
	if strings.TrimSpace(req.Filename) == "" {
		fields["filename"] = "обязательное поле"
	}
	if req.Size == nil {
		fields["size"] = "обязательное поле"
	} else if *req.Size <= 0 {
		fields["size"] = "размер должен быть больше 0"
	}
	if strings.TrimSpace(req.SHA256) == "" {
		fields["sha256"] = "обязательное поле"
	}
	if strings.TrimSpace(req.MIME) == "" {
		fields["mime"] = "обязательное поле"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}
	size := *req.Size
	session, err := a.storage.StartUpload(r.Context(), user.ID, storage.StartUploadRequest{
		Filename: req.Filename,
		Size:     size,
		SHA256:   req.SHA256,
		MIME:     req.MIME,
	})
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusCreated, session)
}

func (a *App) handleUploadChunk(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	rawRange := strings.TrimSpace(r.Header.Get("Content-Range"))
	match := contentRangePattern.FindStringSubmatch(rawRange)
	if match == nil {
		a.fail(w, r, validationError(map[string]string{
			"content_range": "ожидается Content-Range: bytes start-end/total",
		}))
		return
	}
	start, err1 := strconv.ParseInt(match[1], 10, 64)
	end, err2 := strconv.ParseInt(match[2], 10, 64)
	total, err3 := strconv.ParseInt(match[3], 10, 64)
	if err1 != nil || err2 != nil || err3 != nil || start < 0 || end < start || total <= 0 {
		a.fail(w, r, validationError(map[string]string{"content_range": "некорректный Content-Range"}))
		return
	}
	received, err := a.storage.WriteChunk(r.Context(), user.ID, r.PathValue("id"), start, end, total, r.Body)
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	w.Header().Set("X-Upload-Received", strconv.FormatInt(received, 10))
	w.WriteHeader(http.StatusNoContent)
}

func (a *App) handleUploadProgress(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	session, err := a.storage.GetUpload(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	w.Header().Set("X-Upload-Received", strconv.FormatInt(session.ReceivedBytes, 10))
	w.Header().Set("X-Upload-Size", strconv.FormatInt(session.Size, 10))
	w.Header().Set("X-Upload-Status", uploadStatus(session.Status))
	w.Header().Set("X-Upload-Expires-At", session.ExpiresAt)
	w.WriteHeader(http.StatusOK)
}

func uploadStatus(status string) string {
	switch status {
	case "open":
		return "active"
	case "complete":
		return "completed"
	default:
		return status
	}
}

func (a *App) handleCancelUpload(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	if err := a.storage.CancelUpload(r.Context(), user.ID, r.PathValue("id")); err != nil {
		a.failStorage(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

type uploadCompleteRequest struct {
	SHA256 string `json:"sha256"`
}

type uploadCompleteResponse struct {
	Upload                   storage.UploadSession `json:"upload"`
	Attachment               storage.Attachment    `json:"attachment"`
	AttachmentID             string                `json:"attachment_id"`
	ReservationRetainedUntil string                `json:"reservation_retained_until"`
}

func (a *App) handleCompleteUpload(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req uploadCompleteRequest
	if err := decodeOptionalJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	session, attachment, err := a.storage.CompleteUpload(
		r.Context(), user.ID, r.PathValue("id"), req.SHA256,
	)
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, uploadCompleteResponse{
		Upload:                   session,
		Attachment:               attachment,
		AttachmentID:             attachment.ID,
		ReservationRetainedUntil: session.ExpiresAt,
	})
}

// ---------------------------------------------------------------------------
// Download

func (a *App) handleDownloadFile(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	file, err := a.storage.OpenFile(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	f, err := os.Open(file.Path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			a.writeError(w, r, http.StatusGone, "GONE", "Файл удалён", nil)
			return
		}
		a.internalError(w, r, err)
		return
	}
	defer f.Close()

	contentType := safeContentType(file.Attachment.MIME)
	if contentType != "" {
		w.Header().Set("Content-Type", contentType)
	}
	w.Header().Set("Content-Disposition", storage.ContentDisposition(file.Attachment.Filename))
	w.Header().Set("ETag", `"`+file.Attachment.SHA256+`"`)
	w.Header().Set("Accept-Ranges", "bytes")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	http.ServeContent(w, r, file.Attachment.Filename, file.ModTime, f)
}

func safeContentType(mime string) string {
	value := strings.ToLower(strings.TrimSpace(strings.Split(mime, ";")[0]))
	switch value {
	case "", "text/html", "application/xhtml+xml", "image/svg+xml",
		"application/javascript", "text/javascript":
		// Never render active content inline. Content-Disposition is also
		// attachment, but forcing a neutral type adds defence in depth.
		return "application/octet-stream"
	default:
		return mime
	}
}

func (a *App) handleFileThumbnail(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	// Enforce the same ACL as the original file before saying "no preview".
	if _, err := a.storage.OpenFile(r.Context(), user.ID, r.PathValue("id")); err != nil {
		a.failStorage(w, r, err)
		return
	}
	a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Превью отсутствует", nil)
}

// ---------------------------------------------------------------------------
// «Избранное»

type saveMessageRequest struct {
	AttachmentIDs []string `json:"attachment_ids"`
}

func (a *App) handleSaveMessage(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req saveMessageRequest
	if err := decodeOptionalJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	result, created, err := a.storage.SaveMessage(
		r.Context(), user.ID, r.PathValue("id"), req.AttachmentIDs,
	)
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	status := http.StatusOK
	if created {
		status = http.StatusCreated
	}
	a.writeJSON(w, r, status, result)
}

func (a *App) handleListSaved(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	query := r.URL.Query()
	limit := parseBoundedInt(query.Get("limit"), 50, 1, 100)
	offset := 0
	if raw := strings.TrimSpace(query.Get("cursor")); raw != "" {
		parsed, err := strconv.Atoi(raw)
		if err != nil || parsed < 0 {
			a.fail(w, r, validationError(map[string]string{"cursor": "некорректный курсор"}))
			return
		}
		offset = parsed
	}
	page, err := a.storage.ListSaved(r.Context(), user.ID, limit, offset)
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, page)
}

func (a *App) handleDeleteSaved(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	if err := a.storage.DeleteSaved(r.Context(), user.ID, r.PathValue("id")); err != nil {
		a.failStorage(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (a *App) handleSaveFile(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	item, created, err := a.storage.SaveFile(r.Context(), user.ID, r.PathValue("id"))
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	status := http.StatusOK
	if created {
		status = http.StatusCreated
	}
	a.writeJSON(w, r, status, item)
}

// ---------------------------------------------------------------------------
// Admin cleanup

type cleanupRequest struct {
	DryRun bool   `json:"dry_run"`
	Reason string `json:"reason"`
}

func (a *App) handleAdminStorageCleanup(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	var req cleanupRequest
	if err := decodeOptionalJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	if req.DryRun {
		a.fail(w, r, validationError(map[string]string{
			"dry_run": "dry_run пока не поддерживается",
		}))
		return
	}
	run, err := a.storage.RunCleanup(r.Context(), "manual", truncateRunes(req.Reason, 500))
	if err != nil {
		a.failStorage(w, r, err)
		return
	}
	_ = a.store.Audit(r.Context(), a.auditEntry(
		r, actor.ID, "admin.storage_cleanup", "storage", run.ID,
		map[string]any{
			"trigger":       run.Trigger,
			"freed_bytes":   run.FreedBytes,
			"deleted_blobs": run.DeletedBlobs,
			"status":        run.Status,
			"reason":        req.Reason,
		},
	))
	a.writeJSON(w, r, http.StatusAccepted, run)
}

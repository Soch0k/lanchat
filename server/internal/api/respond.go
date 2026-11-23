package api

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"strings"
)

type contextKey int

const (
	requestIDKey contextKey = iota
	userKey
	sessionKey
)

const maxJSONBody = 1 << 20 // 1 MiB, per protocol draft

// errorResponse is the protocol error envelope.
type errorResponse struct {
	Code      string `json:"code"`
	Message   string `json:"message"`
	Details   any    `json:"details,omitempty"`
	RequestID string `json:"request_id"`
}

type apiError struct {
	Status  int
	Code    string
	Message string
	Details any
}

func (e *apiError) Error() string {
	return fmt.Sprintf("%s: %s", e.Code, e.Message)
}

func newAPIError(status int, code, message string) *apiError {
	return &apiError{Status: status, Code: code, Message: message}
}

func (a *App) writeJSON(w http.ResponseWriter, r *http.Request, status int, payload any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	if payload == nil {
		return
	}
	if err := json.NewEncoder(w).Encode(payload); err != nil {
		a.logger.Error("encode response",
			"request_id", requestIDFrom(r.Context()),
			"error", err,
		)
	}
}

func (a *App) writeError(w http.ResponseWriter, r *http.Request, status int, code, message string, details any) {
	a.writeJSON(w, r, status, errorResponse{
		Code:      code,
		Message:   message,
		Details:   details,
		RequestID: requestIDFrom(r.Context()),
	})
}

func (a *App) fail(w http.ResponseWriter, r *http.Request, err *apiError) {
	a.writeError(w, r, err.Status, err.Code, err.Message, err.Details)
}

func (a *App) internalError(w http.ResponseWriter, r *http.Request, err error) {
	a.logger.Error("request failed",
		"request_id", requestIDFrom(r.Context()),
		"method", r.Method,
		"path", r.URL.Path,
		"error", err,
	)
	a.writeError(w, r, http.StatusInternalServerError, "INTERNAL", "Внутренняя ошибка сервера", nil)
}

func requestIDFrom(ctx context.Context) string {
	id, _ := ctx.Value(requestIDKey).(string)
	return id
}

// decodeJSON decodes a single JSON object with a hard body-size limit.
func decodeJSON(w http.ResponseWriter, r *http.Request, dst any) *apiError {
	r.Body = http.MaxBytesReader(w, r.Body, maxJSONBody)
	decoder := json.NewDecoder(r.Body)
	if err := decoder.Decode(dst); err != nil {
		var maxErr *http.MaxBytesError
		if errors.As(err, &maxErr) {
			return newAPIError(http.StatusRequestEntityTooLarge, "PAYLOAD_TOO_LARGE", "Тело запроса слишком велико")
		}
		if errors.Is(err, io.EOF) {
			return newAPIError(http.StatusBadRequest, "VALIDATION", "Пустое тело запроса")
		}
		return newAPIError(http.StatusBadRequest, "VALIDATION", "Некорректный JSON")
	}
	if err := decoder.Decode(&struct{}{}); !errors.Is(err, io.EOF) {
		return newAPIError(http.StatusBadRequest, "VALIDATION", "В теле запроса должен быть один JSON-объект")
	}
	return nil
}

// decodeOptionalJSON is used by logout, where a refresh token body is optional.
func decodeOptionalJSON(w http.ResponseWriter, r *http.Request, dst any) *apiError {
	r.Body = http.MaxBytesReader(w, r.Body, maxJSONBody)
	decoder := json.NewDecoder(r.Body)
	if err := decoder.Decode(dst); err != nil {
		if errors.Is(err, io.EOF) {
			return nil
		}
		var maxErr *http.MaxBytesError
		if errors.As(err, &maxErr) {
			return newAPIError(http.StatusRequestEntityTooLarge, "PAYLOAD_TOO_LARGE", "Тело запроса слишком велико")
		}
		return newAPIError(http.StatusBadRequest, "VALIDATION", "Некорректный JSON")
	}
	if err := decoder.Decode(&struct{}{}); !errors.Is(err, io.EOF) {
		return newAPIError(http.StatusBadRequest, "VALIDATION", "В теле запроса должен быть один JSON-объект")
	}
	return nil
}

func (a *App) clientIP(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err == nil {
		return host
	}
	return strings.TrimSpace(r.RemoteAddr)
}

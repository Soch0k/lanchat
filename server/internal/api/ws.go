package api

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/coder/websocket"

	"lanchat/server/internal/chat"
	"lanchat/server/internal/security"
	"lanchat/server/internal/store"
	"lanchat/server/internal/version"
)

const (
	wsHeartbeatSeconds = 30
	wsPongTimeoutSecs  = 90
	wsMaxFrameBytes    = 1 << 20
	wsSendBuffer       = 256

	wsCloseUnauthorized websocket.StatusCode = 4401
	wsCloseForbidden    websocket.StatusCode = 4403
)

// ---------------------------------------------------------------------------
// Hub

type wsHub struct {
	mu      sync.RWMutex
	clients map[string]map[*wsClient]struct{}
}

func newWSHub() *wsHub {
	return &wsHub{clients: make(map[string]map[*wsClient]struct{})}
}

func (h *wsHub) add(client *wsClient) {
	h.mu.Lock()
	defer h.mu.Unlock()
	set := h.clients[client.userID]
	if set == nil {
		set = make(map[*wsClient]struct{})
		h.clients[client.userID] = set
	}
	set[client] = struct{}{}
}

func (h *wsHub) remove(client *wsClient) {
	h.mu.Lock()
	defer h.mu.Unlock()
	set := h.clients[client.userID]
	if set == nil {
		return
	}
	delete(set, client)
	if len(set) == 0 {
		delete(h.clients, client.userID)
	}
}

// broadcast delivers one pre-encoded frame to all connections of the listed
// users. Slow consumers are disconnected instead of blocking the hub.
func (h *wsHub) broadcast(recipients []string, payload []byte) {
	if len(recipients) == 0 || len(payload) == 0 {
		return
	}
	seen := make(map[string]bool, len(recipients))
	h.mu.RLock()
	defer h.mu.RUnlock()
	for _, userID := range recipients {
		if seen[userID] {
			continue
		}
		seen[userID] = true
		for client := range h.clients[userID] {
			select {
			case client.send <- payload:
			default:
				go client.shutdown(websocket.StatusInternalError, "slow consumer")
			}
		}
	}
}

// closeUserExcept immediately closes all WebSocket connections of a user,
// optionally keeping one session (for password changes). Connections are
// collected under a read lock and shut down after unlocking: shutdown removes
// itself from the hub and therefore needs the write lock.
func (h *wsHub) closeUserExcept(userID, keepSessionID string, status websocket.StatusCode, reason string) int {
	h.mu.RLock()
	clients := make([]*wsClient, 0, len(h.clients[userID]))
	for client := range h.clients[userID] {
		if keepSessionID != "" && client.sessionID == keepSessionID {
			continue
		}
		clients = append(clients, client)
	}
	h.mu.RUnlock()

	for _, client := range clients {
		// Do not block the HTTP request on the peer's close handshake (the
		// library waits up to 5s). The client still receives the 4403 close
		// frame immediately; the API responds without waiting for the reply.
		go client.shutdown(status, reason)
	}
	return len(clients)
}

// closeSession closes matching connections of one session.
func (h *wsHub) closeSession(userID, sessionID string, status websocket.StatusCode, reason string) int {
	if sessionID == "" {
		return 0
	}
	h.mu.RLock()
	clients := make([]*wsClient, 0, len(h.clients[userID]))
	for client := range h.clients[userID] {
		if client.sessionID == sessionID {
			clients = append(clients, client)
		}
	}
	h.mu.RUnlock()

	for _, client := range clients {
		go client.shutdown(status, reason)
	}
	return len(clients)
}

func (a *App) closeWSSession(userID, sessionID, reason string) {
	if a.hub == nil {
		return
	}
	if closed := a.hub.closeSession(userID, sessionID, wsCloseForbidden, reason); closed > 0 {
		a.logger.Info("websocket closed after session revoke",
			"user_id", userID, "session_id", sessionID, "closed", closed, "reason", reason)
	}
}

func (a *App) closeWSUser(userID, reason string) {
	if a.hub == nil {
		return
	}
	if closed := a.hub.closeUserExcept(userID, "", wsCloseForbidden, reason); closed > 0 {
		a.logger.Info("websocket closed after user revoke",
			"user_id", userID, "closed", closed, "reason", reason)
	}
}

func (a *App) closeWSUserExcept(userID, keepSessionID, reason string) {
	if a.hub == nil {
		return
	}
	if closed := a.hub.closeUserExcept(userID, keepSessionID, wsCloseForbidden, reason); closed > 0 {
		a.logger.Info("websocket closed after session revoke",
			"user_id", userID, "kept_session_id", keepSessionID,
			"closed", closed, "reason", reason)
	}
}

type wsClient struct {
	hub       *wsHub
	conn      *websocket.Conn
	userID    string
	sessionID string
	send      chan []byte

	closeOnce sync.Once
}

func (c *wsClient) shutdown(status websocket.StatusCode, reason string) {
	c.closeOnce.Do(func() {
		c.hub.remove(c)
		_ = c.conn.Close(status, reason)
	})
}

func (c *wsClient) enqueue(ctx context.Context, payload []byte) bool {
	select {
	case c.send <- payload:
		return true
	case <-ctx.Done():
		return false
	}
}

func (c *wsClient) writeLoop(ctx context.Context) {
	for {
		select {
		case <-ctx.Done():
			return
		case payload := <-c.send:
			writeCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
			err := c.conn.Write(writeCtx, websocket.MessageText, payload)
			cancel()
			if err != nil {
				c.shutdown(websocket.StatusInternalError, "write failed")
				return
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Frames

type wsHelloFrame struct {
	Type             string `json:"type"`
	Seq              int64  `json:"seq"`
	ServerEpoch      string `json:"server_epoch"`
	ServerTime       string `json:"server_time"`
	Protocol         int    `json:"protocol"`
	HeartbeatSeconds int    `json:"heartbeat_seconds"`
	PongTimeoutSecs  int    `json:"pong_timeout_seconds"`
	ResumeSupported  bool   `json:"resume_supported"`
	MaxFrameBytes    int    `json:"max_frame_bytes"`
	UserID           string `json:"user_id"`
	SessionID        string `json:"session_id"`
}

type wsEventFrame struct {
	Type      string          `json:"type"`
	Seq       int64           `json:"seq"`
	EventType string          `json:"event_type"`
	TS        string          `json:"ts"`
	Data      json.RawMessage `json:"data"`
}

type wsPongFrame struct {
	Type       string `json:"type"`
	TS         string `json:"ts"`
	ServerTime string `json:"server_time"`
}

type wsSubscribedFrame struct {
	Type       string `json:"type"`
	FromSeq    int64  `json:"from_seq"`
	CurrentSeq int64  `json:"current_seq"`
}

type wsClientFrame struct {
	Type     string `json:"type"`
	TS       string `json:"ts"`
	SinceSeq *int64 `json:"since_seq"`
}

// broadcastEvents encodes each committed event once and delivers it to the
// event audience. It is intentionally called after the service transaction has
// committed.
func (a *App) broadcastEvents(events []chat.Event) {
	for _, event := range events {
		payload, err := wsEventPayload(event)
		if err != nil {
			a.logger.Error("encode ws event", "event_type", event.Type, "seq", event.Seq, "error", err)
			continue
		}
		a.hub.broadcast(event.Recipients, payload)
	}
}

func wsEventPayload(event chat.Event) ([]byte, error) {
	data := event.Data
	if len(data) == 0 || !json.Valid(data) {
		data = json.RawMessage(`{}`)
	}
	return json.Marshal(wsEventFrame{
		Type:      "event",
		Seq:       event.Seq,
		EventType: event.Type,
		TS:        event.TS,
		Data:      data,
	})
}

// ---------------------------------------------------------------------------
// WebSocket handler

func (a *App) handleWS(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	session, ok := sessionFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	accessHash := security.HashToken(bearerToken(r))

	conn, err := websocket.Accept(w, r, &websocket.AcceptOptions{
		CompressionMode: websocket.CompressionDisabled,
	})
	if err != nil {
		a.logger.Warn("websocket accept failed", "request_id", requestIDFrom(r.Context()), "error", err)
		return
	}
	conn.SetReadLimit(wsMaxFrameBytes)

	ctx, cancel := context.WithCancel(r.Context())
	defer cancel()

	settings, err := a.store.GetSettings(ctx)
	if err != nil {
		_ = conn.Close(websocket.StatusInternalError, "settings unavailable")
		return
	}
	seq, err := a.chats.CurrentSeq(ctx)
	if err != nil {
		_ = conn.Close(websocket.StatusInternalError, "event stream unavailable")
		return
	}

	hello, err := json.Marshal(wsHelloFrame{
		Type:             "hello",
		Seq:              seq,
		ServerEpoch:      settings.ServerEpoch,
		ServerTime:       store.Now(),
		Protocol:         version.Protocol,
		HeartbeatSeconds: wsHeartbeatSeconds,
		PongTimeoutSecs:  wsPongTimeoutSecs,
		ResumeSupported:  true,
		MaxFrameBytes:    wsMaxFrameBytes,
		UserID:           user.ID,
		SessionID:        session.ID,
	})
	if err != nil {
		_ = conn.Close(websocket.StatusInternalError, "hello encoding failed")
		return
	}
	// hello must be the first frame, so it is written before the client is
	// registered with the hub.
	helloCtx, helloCancel := context.WithTimeout(ctx, 10*time.Second)
	err = conn.Write(helloCtx, websocket.MessageText, hello)
	helloCancel()
	if err != nil {
		_ = conn.Close(websocket.StatusInternalError, "hello failed")
		return
	}

	client := &wsClient{
		hub:       a.hub,
		conn:      conn,
		userID:    user.ID,
		sessionID: session.ID,
		send:      make(chan []byte, wsSendBuffer),
	}
	a.hub.add(client)
	defer client.shutdown(websocket.StatusNormalClosure, "")

	// The session may have been revoked between requireAuth and hub.add (for
	// example by DELETE /me/sessions/{id} arriving immediately after hello).
	// Re-checking after registration closes that race: either the revoke sees
	// the registered client, or this check observes the revoked row.
	if wsStatus, reason, valid := a.wsSessionState(ctx, client.sessionID, accessHash); !valid {
		client.shutdown(wsStatus, reason)
		return
	}

	go client.writeLoop(ctx)
	go a.wsKeepalive(ctx, client, accessHash)

	if rawSince := strings.TrimSpace(r.URL.Query().Get("since_seq")); rawSince != "" {
		if since, parseErr := strconv.ParseInt(rawSince, 10, 64); parseErr == nil && since >= 0 {
			a.replayWSEvents(ctx, client, since)
		}
	}

	for {
		_, data, err := conn.Read(ctx)
		if err != nil {
			return
		}
		a.handleWSFrame(ctx, client, data)
	}
}

func bearerToken(r *http.Request) string {
	header := strings.TrimSpace(r.Header.Get("Authorization"))
	scheme, token, ok := strings.Cut(header, " ")
	if !ok || !strings.EqualFold(scheme, "Bearer") {
		return ""
	}
	return strings.TrimSpace(token)
}

func (a *App) handleWSFrame(ctx context.Context, client *wsClient, data []byte) {
	var frame wsClientFrame
	if err := json.Unmarshal(data, &frame); err != nil {
		return
	}
	switch frame.Type {
	case "ping":
		pong, err := json.Marshal(wsPongFrame{
			Type:       "pong",
			TS:         frame.TS,
			ServerTime: store.Now(),
		})
		if err == nil {
			_ = client.enqueue(ctx, pong)
		}
	case "pong":
		// The library handles protocol-level pongs; JSON pongs are a no-op.
	case "subscribe":
		since := int64(0)
		if frame.SinceSeq != nil && *frame.SinceSeq >= 0 {
			since = *frame.SinceSeq
		}
		current, err := a.chats.CurrentSeq(ctx)
		if err != nil {
			return
		}
		subscribed, err := json.Marshal(wsSubscribedFrame{
			Type: "subscribed", FromSeq: since, CurrentSeq: current,
		})
		if err != nil || !client.enqueue(ctx, subscribed) {
			return
		}
		a.replayWSEvents(ctx, client, since)
	}
}

// replayWSEvents sends persisted events from since to the connection. The
// client is expected to de-duplicate by seq if a live event arrives during the
// replay.
func (a *App) replayWSEvents(ctx context.Context, client *wsClient, since int64) {
	replayCtx, cancel := context.WithTimeout(ctx, 30*time.Second)
	defer cancel()
	for {
		result, err := a.chats.Sync(replayCtx, client.userID, since, chat.MaxSyncLimit, "")
		if err != nil {
			return
		}
		for _, event := range result.Events {
			payload, encodeErr := wsEventPayload(event)
			if encodeErr != nil {
				continue
			}
			if !client.enqueue(replayCtx, payload) {
				return
			}
		}
		if !result.HasMore || result.NextSeq <= since {
			return
		}
		since = result.NextSeq
	}
}

// wsKeepalive verifies that the access token/session is still valid and sends
// protocol-level pings. Expired tokens close with 4401; revoked sessions and
// disabled users close with 4403.
func (a *App) wsKeepalive(ctx context.Context, client *wsClient, accessHash string) {
	ticker := time.NewTicker(wsHeartbeatSeconds * time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			status, reason, ok := a.wsSessionState(ctx, client.sessionID, accessHash)
			if !ok {
				client.shutdown(status, reason)
				return
			}
			pingCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
			err := client.conn.Ping(pingCtx)
			cancel()
			if err != nil {
				client.shutdown(websocket.StatusInternalError, "ping timeout")
				return
			}
		}
	}
}

func (a *App) wsSessionState(
	ctx context.Context,
	sessionID, accessHash string,
) (websocket.StatusCode, string, bool) {
	session, err := a.store.GetSessionByAccessHash(ctx, accessHash)
	if errors.Is(err, store.ErrNotFound) {
		return wsCloseUnauthorized, "session not found", false
	}
	if err != nil {
		return websocket.StatusInternalError, "session check failed", false
	}
	if session.ID != sessionID {
		return wsCloseUnauthorized, "session changed", false
	}
	if session.RevokedAt != nil {
		return wsCloseForbidden, "session revoked", false
	}
	expiresAt, err := store.ParseTime(session.AccessExpiresAt)
	if err != nil || !time.Now().Before(expiresAt) {
		return wsCloseUnauthorized, "access token expired", false
	}
	user, err := a.store.GetUserByID(ctx, session.UserID)
	if errors.Is(err, store.ErrNotFound) {
		return wsCloseUnauthorized, "user not found", false
	}
	if err != nil {
		return websocket.StatusInternalError, "user check failed", false
	}
	if user.Status != "active" {
		return wsCloseForbidden, "user disabled", false
	}
	return 0, "", true
}

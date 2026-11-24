package api

import (
	"errors"
	"fmt"
	"net/http"
	"strings"
	"unicode/utf8"

	"lanchat/server/internal/store"
)

type supportInfoResponse struct {
	UserID        string  `json:"user_id"`
	FullName      string  `json:"full_name"`
	RDPHost       *string `json:"rdp_host"`
	RDPPort       int     `json:"rdp_port"`
	RDPEnabled    bool    `json:"rdp_enabled"`
	Available     bool    `json:"available"`
	Hostname      *string `json:"hostname"`
	LastIP        *string `json:"last_ip"`
	LastSeenAt    *string `json:"last_seen_at"`
	Instructions  string  `json:"instructions"`
	AuditRequired bool    `json:"audit_required"`
}

func optionalRDPString(value string) *string {
	if strings.TrimSpace(value) == "" {
		return nil
	}
	copied := value
	return &copied
}

func rdpInstructions(host string, port int) string {
	target := host
	if target == "" {
		target = "<host>"
	}
	if port <= 0 {
		port = 3389
	}
	return fmt.Sprintf(
		"RDP не проксируется сервером. Включите RDP/NLA и разрешите порт %d в firewall на машине пользователя. "+
			"Windows: mstsc /v:%s:%d. Linux: xfreerdp /v:%s:%d (или remmina). "+
			"Пароли Windows не хранятся и не передаются; ввод учётных данных выполняет сам администратор.",
		port, target, port, target, port,
	)
}

func (a *App) handleAdminSupport(w http.ResponseWriter, r *http.Request) {
	targetID := strings.TrimSpace(r.PathValue("id"))
	user, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	host := optionalRDPString(user.RDPHost)
	available := user.RDPEnabled && host != nil
	a.writeJSON(w, r, http.StatusOK, supportInfoResponse{
		UserID:        user.ID,
		FullName:      user.FullName,
		RDPHost:       host,
		RDPPort:       user.RDPPort,
		RDPEnabled:    user.RDPEnabled,
		Available:     available,
		Hostname:      optionalRDPString(user.Hostname),
		LastIP:        optionalRDPString(user.LastIP),
		LastSeenAt:    user.LastSeenAt,
		Instructions:  rdpInstructions(user.RDPHost, user.RDPPort),
		AuditRequired: true,
	})
}

type rdpAuditRequest struct {
	Action     string `json:"action"`
	TargetHost string `json:"target_host"`
	TargetPort *int   `json:"target_port"`
	// Protocol/openapi.yaml names these host/port/client. Both spellings are
	// accepted so existing clients and the task specification agree.
	Host   string  `json:"host"`
	Port   *int    `json:"port"`
	Client string  `json:"client"`
	Note   *string `json:"note"`
}

func (a *App) handleAdminRDPAudit(w http.ResponseWriter, r *http.Request) {
	actor, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	targetID := strings.TrimSpace(r.PathValue("id"))
	target, err := a.store.GetUserByID(r.Context(), targetID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusNotFound, "NOT_FOUND", "Пользователь не найден", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}

	var req rdpAuditRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	fields := map[string]string{}
	action := strings.TrimSpace(req.Action)
	if action != "" && action != "launch" {
		fields["action"] = "допустимо launch"
	}
	host := strings.TrimSpace(req.TargetHost)
	if host == "" {
		host = strings.TrimSpace(req.Host)
	}
	if host == "" {
		fields["target_host"] = "target_host обязателен"
	} else if fieldErr := validateRDPHostField(host); fieldErr != "" {
		fields["target_host"] = fieldErr
	}
	port := req.TargetPort
	if port == nil {
		port = req.Port
	}
	if port == nil {
		fields["target_port"] = "target_port обязателен"
	} else if *port < 1 || *port > 65535 {
		fields["target_port"] = "порт должен быть в диапазоне 1–65535"
	}
	client := strings.TrimSpace(req.Client)
	if client == "" {
		client = "unknown"
	}
	if len(client) > 64 {
		fields["client"] = "client слишком длинный"
	}
	note := ""
	if req.Note != nil {
		note = strings.TrimSpace(*req.Note)
	}
	if utf8.RuneCountInString(note) > 500 {
		fields["note"] = "note не должен превышать 500 символов"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	if !target.RDPEnabled {
		a.writeError(w, r, http.StatusConflict, "RDP_DISABLED",
			"RDP не разрешён пользователем", map[string]any{"rdp_enabled": false})
		return
	}
	if strings.TrimSpace(target.RDPHost) == "" {
		a.writeError(w, r, http.StatusConflict, "RDP_NOT_CONFIGURED",
			"Не задан rdp_host", map[string]any{"rdp_host": nil})
		return
	}
	if !strings.EqualFold(host, target.RDPHost) || *port != target.RDPPort {
		a.writeError(w, r, http.StatusUnprocessableEntity, "RDP_TARGET_MISMATCH",
			"Адрес не совпадает с настройками пользователя", map[string]any{
				"target_host":  host,
				"target_port":  *port,
				"support_host": target.RDPHost,
				"support_port": target.RDPPort,
			})
		return
	}

	audit := a.auditEntry(r, actor.ID, "support.rdp_launched", "user", target.ID, map[string]any{
		"action":          "launch",
		"target_user_id":  target.ID,
		"target_host":     host,
		"target_port":     *port,
		"client":          client,
		"note":            note,
		"matched_support": true,
	})
	if err := a.store.Audit(r.Context(), audit); err != nil {
		a.internalError(w, r, err)
		return
	}
	a.logger.Info("admin recorded RDP launch",
		"actor_id", actor.ID, "target_user_id", target.ID,
		"target_host", host, "target_port", *port,
		"request_id", requestIDFrom(r.Context()),
	)
	w.WriteHeader(http.StatusNoContent)
}

package api

import (
	"net/http"
	"strings"

	"lanchat/server/internal/store"
)

func (a *App) handleAdminAudit(w http.ResponseWriter, r *http.Request) {
	query := r.URL.Query()
	limit := parseBoundedInt(query.Get("limit"), 100, 1, 500)
	offset := parseBoundedInt(query.Get("offset"), 0, 0, 1_000_000)

	records, err := a.store.ListAudit(r.Context(), store.AuditFilter{
		Limit:   limit,
		Offset:  offset,
		Action:  strings.TrimSpace(query.Get("action")),
		ActorID: strings.TrimSpace(query.Get("actor_id")),
	})
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	a.writeJSON(w, r, http.StatusOK, map[string]any{
		"items":  records,
		"limit":  limit,
		"offset": offset,
	})
}

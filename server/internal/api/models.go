package api

import (
	"net/http"

	"lanchat/server/internal/store"
)

type userView struct {
	ID                 string  `json:"id"`
	Username           string  `json:"username"`
	FullName           string  `json:"full_name"`
	Position           string  `json:"position"`
	Workplace          string  `json:"workplace"`
	Department         string  `json:"department"`
	Role               string  `json:"role"`
	Status             string  `json:"status"`
	ManagerID          *string `json:"manager_id,omitempty"`
	Phone              string  `json:"phone"`
	Email              string  `json:"email"`
	RDPHost            string  `json:"rdp_host"`
	RDPPort            int     `json:"rdp_port"`
	RDPEnabled         bool    `json:"rdp_enabled"`
	Hostname           string  `json:"hostname"`
	MustChangePassword bool    `json:"must_change_password"`
	LastLoginAt        *string `json:"last_login_at,omitempty"`
	LastSeenAt         *string `json:"last_seen_at,omitempty"`
	CreatedAt          string  `json:"created_at"`
	UpdatedAt          string  `json:"updated_at"`
}

type adminUserView struct {
	userView
	Notes  string `json:"notes"`
	LastIP string `json:"last_ip"`
}

type briefUserView struct {
	ID         string `json:"id"`
	Username   string `json:"username"`
	FullName   string `json:"full_name"`
	Role       string `json:"role"`
	Position   string `json:"position"`
	Workplace  string `json:"workplace"`
	Department string `json:"department"`
}

func makeUserView(user store.User) userView {
	return userView{
		ID:                 user.ID,
		Username:           user.Username,
		FullName:           user.FullName,
		Position:           user.Position,
		Workplace:          user.Workplace,
		Department:         user.Department,
		Role:               user.Role,
		Status:             user.Status,
		ManagerID:          user.ManagerID,
		Phone:              user.Phone,
		Email:              user.Email,
		RDPHost:            user.RDPHost,
		RDPPort:            user.RDPPort,
		RDPEnabled:         user.RDPEnabled,
		Hostname:           user.Hostname,
		MustChangePassword: user.MustChangePassword,
		LastLoginAt:        user.LastLoginAt,
		LastSeenAt:         user.LastSeenAt,
		CreatedAt:          user.CreatedAt,
		UpdatedAt:          user.UpdatedAt,
	}
}

func makeAdminUserView(user store.User) adminUserView {
	return adminUserView{
		userView: makeUserView(user),
		Notes:    user.Notes,
		LastIP:   user.LastIP,
	}
}

func makeBriefUserView(user store.User) briefUserView {
	return briefUserView{
		ID:         user.ID,
		Username:   user.Username,
		FullName:   user.FullName,
		Role:       user.Role,
		Position:   user.Position,
		Workplace:  user.Workplace,
		Department: user.Department,
	}
}

func (a *App) auditEntry(r *http.Request, actorID, action, targetType, targetID string, details map[string]any) store.AuditEntry {
	return store.AuditEntry{
		ActorID:    actorID,
		Action:     action,
		TargetType: targetType,
		TargetID:   targetID,
		IP:         a.clientIP(r),
		RequestID:  requestIDFrom(r.Context()),
		Details:    details,
	}
}

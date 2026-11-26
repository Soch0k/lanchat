package api

import (
	"errors"
	"net/http"
	"strings"
	"time"

	"lanchat/server/internal/config"
	"lanchat/server/internal/id"
	"lanchat/server/internal/security"
	"lanchat/server/internal/store"
)

const (
	minPairingTTLSeconds = 60
	maxPairingTTLSeconds = 600
)

type pairingStartRequest struct {
	DeviceName string `json:"device_name"`
	TTLSeconds *int   `json:"ttl_seconds"`
	ServerURL  string `json:"server_url"`
}

type pairingStartResponse struct {
	PairingID         string `json:"pairing_id"`
	PairingToken      string `json:"pairing_token"`
	ExpiresAt         string `json:"expires_at"`
	QRPayload         string `json:"qr_payload"`
	UserID            string `json:"user_id"`
	ServerFingerprint string `json:"server_fingerprint"`
	CAFingerprint     string `json:"ca_fingerprint"`
}

func (a *App) handlePairingStart(w http.ResponseWriter, r *http.Request) {
	user, ok := userFrom(r.Context())
	if !ok {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Требуется авторизация", nil)
		return
	}
	if !a.pairingTLSAllowed(w, r) {
		return
	}

	var req pairingStartRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}

	fields := map[string]string{}
	deviceName := truncateRunes(strings.TrimSpace(req.DeviceName), 200)
	if deviceName == "" {
		fields["device_name"] = "device_name обязателен"
	}

	ttl := a.cfg.PairingTTL
	if ttl <= 0 {
		ttl = config.DefaultPairingTTL
	}
	if req.TTLSeconds != nil {
		seconds := *req.TTLSeconds
		if seconds < minPairingTTLSeconds || seconds > maxPairingTTLSeconds {
			fields["ttl_seconds"] = "ttl_seconds: от 60 до 600 секунд"
		} else {
			ttl = time.Duration(seconds) * time.Second
		}
	}
	if strings.TrimSpace(req.ServerURL) != "" {
		host, err := hostFromValue(req.ServerURL)
		if err != nil || host == "" {
			fields["server_url"] = "server_url должен содержать хост"
		}
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}
	if a.tls == nil || a.tls.FingerprintSHA256 == "" {
		a.internalError(w, r, errors.New("api: TLS fingerprint is missing"))
		return
	}

	token, err := security.RandomToken(32)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	now := time.Now().UTC()
	expiresAt := now.Add(ttl)
	pairing := store.PairingToken{
		ID:         id.New(),
		UserID:     user.ID,
		TokenHash:  security.HashToken(token),
		DeviceName: deviceName,
		ExpiresAt:  store.FormatTime(expiresAt),
		CreatedAt:  store.FormatTime(now),
	}
	audit := a.auditEntry(r, user.ID, "auth.pairing_started", "pairing", pairing.ID, map[string]any{
		"device_name": deviceName,
		"expires_at":  pairing.ExpiresAt,
	})
	if err := a.store.CreatePairingToken(r.Context(), pairing, audit); err != nil {
		a.internalError(w, r, err)
		return
	}

	host := a.qrHost(r, req.ServerURL)
	payload := buildQRPayload(host, a.tls.HTTPSPort, a.tls.FingerprintSHA256, a.tls.CAFingerprintSHA256, token, user.ID)
	a.writeJSON(w, r, http.StatusCreated, pairingStartResponse{
		PairingID:         pairing.ID,
		PairingToken:      token,
		ExpiresAt:         pairing.ExpiresAt,
		QRPayload:         payload,
		UserID:            user.ID,
		ServerFingerprint: a.tls.FingerprintSHA256,
		CAFingerprint:     a.tls.CAFingerprintSHA256,
	})
}

type pairingRedeemRequest struct {
	PairingToken string `json:"pairing_token"`
	DeviceName   string `json:"device_name"`
	Platform     string `json:"platform"`
	AppVersion   string `json:"app_version"`
}

type pairingRedeemResponse struct {
	loginResponse
	DeviceID string      `json:"device_id"`
	Session  sessionView `json:"session"`
}

func (a *App) handlePairingRedeem(w http.ResponseWriter, r *http.Request) {
	if !a.pairingTLSAllowed(w, r) {
		return
	}

	var req pairingRedeemRequest
	if err := decodeJSON(w, r, &req); err != nil {
		a.fail(w, r, err)
		return
	}
	fields := map[string]string{}
	token := strings.TrimSpace(req.PairingToken)
	if token == "" {
		fields["pairing_token"] = "pairing_token обязателен"
	}
	deviceName := truncateRunes(strings.TrimSpace(req.DeviceName), 200)
	if deviceName == "" {
		fields["device_name"] = "device_name обязателен"
	}
	platform := truncateRunes(strings.TrimSpace(req.Platform), 64)
	if platform == "" {
		fields["platform"] = "platform обязателен"
	}
	if len(fields) > 0 {
		a.fail(w, r, validationError(fields))
		return
	}

	pairing, err := a.store.GetPairingTokenByHash(r.Context(), security.HashToken(token))
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusBadRequest, "PAIRING_INVALID", "Pairing-токен не распознан", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if pairing.UsedAt != nil {
		a.writeError(w, r, http.StatusConflict, "PAIRING_ALREADY_REDEEMED",
			"Pairing-токен уже использован", map[string]any{"redeemed_at": *pairing.UsedAt})
		return
	}
	expiresAt, err := store.ParseTime(pairing.ExpiresAt)
	if err != nil || !time.Now().Before(expiresAt) {
		a.writeError(w, r, http.StatusGone, "PAIRING_EXPIRED",
			"Срок действия pairing-токена истёк", map[string]any{"expires_at": pairing.ExpiresAt})
		return
	}

	user, err := a.store.GetUserByID(r.Context(), pairing.UserID)
	if errors.Is(err, store.ErrNotFound) {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Недействительный pairing-токен", nil)
		return
	}
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if user.Status != "active" {
		a.writeError(w, r, http.StatusUnauthorized, "AUTH_INVALID", "Учётная запись отключена", nil)
		return
	}

	settings, err := a.store.GetSettings(r.Context())
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	tokens, err := a.newTokenPair()
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	now := store.Now()
	ip := a.clientIP(r)
	device := store.Device{
		ID:         id.New(),
		UserID:     user.ID,
		Name:       deviceName,
		Platform:   platform,
		AppVersion: truncateRunes(strings.TrimSpace(req.AppVersion), 64),
		LastIP:     ip,
		CreatedAt:  now,
		LastSeenAt: now,
	}
	session := store.Session{
		ID:               id.New(),
		UserID:           user.ID,
		DeviceID:         &device.ID,
		AccessTokenHash:  security.HashToken(tokens.AccessToken),
		RefreshTokenHash: security.HashToken(tokens.RefreshToken),
		AccessExpiresAt:  store.FormatTime(tokens.AccessExpiresAt),
		RefreshExpiresAt: store.FormatTime(tokens.RefreshExpiresAt),
		CreatedAt:        now,
		IP:               ip,
		UserAgent:        truncateRunes(r.UserAgent(), 512),
	}
	audit := a.auditEntry(r, user.ID, "auth.pairing_redeemed", "session", session.ID, map[string]any{
		"device_name": device.Name,
		"platform":    device.Platform,
		"device_id":   device.ID,
	})
	redeemed, err := a.store.RedeemPairingToken(r.Context(), pairing.ID, pairing.TokenHash, device, session, audit)
	if err != nil {
		a.internalError(w, r, err)
		return
	}
	if !redeemed {
		// A concurrent redeem won the race.
		current, getErr := a.store.GetPairingTokenByHash(r.Context(), pairing.TokenHash)
		if errors.Is(getErr, store.ErrNotFound) {
			a.writeError(w, r, http.StatusBadRequest, "PAIRING_INVALID", "Pairing-токен не распознан", nil)
			return
		}
		if getErr != nil {
			a.internalError(w, r, getErr)
			return
		}
		if current.UsedAt != nil {
			a.writeError(w, r, http.StatusConflict, "PAIRING_ALREADY_REDEEMED",
				"Pairing-токен уже использован", map[string]any{"redeemed_at": *current.UsedAt})
			return
		}
		a.writeError(w, r, http.StatusGone, "PAIRING_EXPIRED",
			"Срок действия pairing-токена истёк", map[string]any{"expires_at": pairing.ExpiresAt})
		return
	}

	lastSeen := now
	detail := store.SessionDetail{
		Session:          session,
		DeviceName:       device.Name,
		Platform:         device.Platform,
		AppVersion:       device.AppVersion,
		DeviceLastSeenAt: &lastSeen,
	}
	detail.LastUsedAt = &lastSeen
	a.writeJSON(w, r, http.StatusOK, pairingRedeemResponse{
		loginResponse: loginResponse{
			User:               makeUserView(user),
			Server:             a.makeServerSummary(settings, r),
			AccessToken:        tokens.AccessToken,
			RefreshToken:       tokens.RefreshToken,
			TokenType:          "Bearer",
			AccessExpiresIn:    int64(a.cfg.AccessTokenTTL.Seconds()),
			RefreshExpiresIn:   int64(a.cfg.RefreshTokenTTL.Seconds()),
			MustChangePassword: user.MustChangePassword,
		},
		DeviceID: device.ID,
		Session:  makeSessionView(detail, session.ID),
	})
}

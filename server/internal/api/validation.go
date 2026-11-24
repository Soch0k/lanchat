package api

import (
	"net"
	"regexp"
	"strings"
	"unicode/utf8"
)

var usernamePattern = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$`)

var validRoles = map[string]bool{
	"admin":    true,
	"manager":  true,
	"employee": true,
}

func normalizeUsername(value string) string {
	return strings.TrimSpace(value)
}

func validateUsername(username string) string {
	if !usernamePattern.MatchString(username) {
		return "логин: 1–64 символа, латиница, цифры, точка, дефис или подчёркивание; должен начинаться с буквы или цифры"
	}
	return ""
}

func validateRole(role string) string {
	if !validRoles[role] {
		return "роль должна быть admin, manager или employee"
	}
	return ""
}

func validationError(fields map[string]string) *apiError {
	err := newAPIError(422, "VALIDATION", "Ошибка валидации")
	err.Details = map[string]any{"fields": fields}
	return err
}

func truncateRunes(value string, limit int) string {
	if limit <= 0 || utf8.RuneCountInString(value) <= limit {
		return value
	}
	runes := []rune(value)
	return string(runes[:limit])
}

// validateRDPHostField accepts a DNS name, IPv4 or bracketed/plain IPv6 host.
// It deliberately rejects schemes, paths and credentials: rdp_port is a
// separate field and passwords are never stored.
func validateRDPHostField(value string) string {
	if value == "" {
		return ""
	}
	if utf8.RuneCountInString(value) > 255 {
		return "хост не должен превышать 255 символов"
	}
	if strings.Contains(value, "://") || strings.ContainsAny(value, " /\\?#@\"'<>") {
		return "укажите только хост без схемы, пути и порта"
	}
	ipCandidate := strings.TrimSuffix(strings.TrimPrefix(value, "["), "]")
	if net.ParseIP(ipCandidate) == nil && strings.Contains(value, ":") {
		return "укажите хост и порт в отдельных полях"
	}
	for _, ch := range value {
		if ch < 0x20 || ch == 0x7f {
			return "хост содержит недопустимые символы"
		}
	}
	return ""
}

func validateHostnameField(value string) string {
	if value == "" {
		return ""
	}
	if utf8.RuneCountInString(value) > 255 {
		return "hostname не должен превышать 255 символов"
	}
	for _, ch := range value {
		if ch <= 0x20 || ch == 0x7f {
			return "hostname не должен содержать пробелы и управляющие символы"
		}
	}
	return ""
}

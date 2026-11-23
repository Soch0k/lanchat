package api

import (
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

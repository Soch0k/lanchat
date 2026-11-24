// Package security contains password hashing and random token helpers.
package security

import (
	"crypto/rand"
	"crypto/subtle"
	"encoding/base64"
	"errors"
	"fmt"
	"strconv"
	"strings"
	"unicode/utf8"

	"golang.org/x/crypto/argon2"
)

// Argon2id parameters follow the OWASP minimum recommendation for
// memory-constrained environments (19 MiB, t=2, p=1). They can be raised
// later; the PHC string stores the parameters used for each password.
const (
	argonMemoryKiB = 19 * 1024
	argonTime      = 2
	argonThreads   = 1
	argonSaltLen   = 16
	argonKeyLen    = 32

	MinPasswordRunes = 10
	// Temporary passwords are generated/reset by an administrator and must be
	// changed on first login, so the product policy allows 8 characters for
	// this narrow case (the default is 11111111).
	MinTemporaryPasswordRunes = 8
	MaxPasswordBytes          = 1024
)

var errInvalidHash = errors.New("invalid password hash")

// ValidatePassword enforces the product password policy. The length is
// measured in Unicode code points so that non-Latin passwords are not
// penalised.
func ValidatePassword(password string) error {
	if utf8.RuneCountInString(password) < MinPasswordRunes {
		return fmt.Errorf("пароль должен содержать не менее %d символов", MinPasswordRunes)
	}
	if len(password) > MaxPasswordBytes {
		return fmt.Errorf("пароль слишком длинный (максимум %d байт)", MaxPasswordBytes)
	}
	return nil
}

// ValidateTemporaryPassword is the relaxed policy for admin-issued temporary
// passwords. Such a password is always paired with must_change_password=true.
func ValidateTemporaryPassword(password string) error {
	if utf8.RuneCountInString(password) < MinTemporaryPasswordRunes {
		return fmt.Errorf("временный пароль должен содержать не менее %d символов", MinTemporaryPasswordRunes)
	}
	if len(password) > MaxPasswordBytes {
		return fmt.Errorf("пароль слишком длинный (максимум %d байт)", MaxPasswordBytes)
	}
	return nil
}

// HashPassword returns an Argon2id PHC string.
func HashPassword(password string) (string, error) {
	salt := make([]byte, argonSaltLen)
	if _, err := rand.Read(salt); err != nil {
		return "", fmt.Errorf("generate password salt: %w", err)
	}
	key := argon2.IDKey([]byte(password), salt, argonTime, argonMemoryKiB, argonThreads, argonKeyLen)
	return fmt.Sprintf(
		"$argon2id$v=%d$m=%d,t=%d,p=%d$%s$%s",
		argon2.Version,
		argonMemoryKiB,
		argonTime,
		argonThreads,
		base64.RawStdEncoding.EncodeToString(salt),
		base64.RawStdEncoding.EncodeToString(key),
	), nil
}

// VerifyPassword checks a password against a PHC encoded Argon2id hash.
func VerifyPassword(encoded, password string) (bool, error) {
	parts := strings.Split(encoded, "$")
	if len(parts) != 6 || parts[1] != "argon2id" {
		return false, errInvalidHash
	}
	version, err := parseVersion(parts[2])
	if err != nil {
		return false, err
	}
	if version != argon2.Version {
		return false, fmt.Errorf("unsupported argon2 version %d", version)
	}

	var memory uint32
	var iterations uint32
	var threads uint8
	for _, param := range strings.Split(parts[3], ",") {
		name, value, ok := strings.Cut(param, "=")
		if !ok {
			return false, errInvalidHash
		}
		n, err := strconv.ParseUint(value, 10, 32)
		if err != nil {
			return false, errInvalidHash
		}
		switch name {
		case "m":
			memory = uint32(n)
		case "t":
			iterations = uint32(n)
		case "p":
			threads = uint8(n)
		}
	}
	if memory == 0 || iterations == 0 || threads == 0 {
		return false, errInvalidHash
	}

	salt, err := base64.RawStdEncoding.DecodeString(parts[4])
	if err != nil || len(salt) == 0 {
		return false, errInvalidHash
	}
	want, err := base64.RawStdEncoding.DecodeString(parts[5])
	if err != nil || len(want) == 0 {
		return false, errInvalidHash
	}

	got := argon2.IDKey([]byte(password), salt, iterations, memory, threads, uint32(len(want)))
	return subtle.ConstantTimeCompare(got, want) == 1, nil
}

func parseVersion(raw string) (int, error) {
	value, ok := strings.CutPrefix(raw, "v=")
	if !ok {
		return 0, errInvalidHash
	}
	n, err := strconv.Atoi(value)
	if err != nil {
		return 0, errInvalidHash
	}
	return n, nil
}

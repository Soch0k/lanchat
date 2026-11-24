package security

import (
	"strings"
	"testing"
)

func TestPasswordHashRoundTrip(t *testing.T) {
	const password = "correct horse battery staple"
	hash, err := HashPassword(password)
	if err != nil {
		t.Fatalf("HashPassword: %v", err)
	}
	if !strings.HasPrefix(hash, "$argon2id$") {
		t.Fatalf("unexpected hash format: %q", hash)
	}
	ok, err := VerifyPassword(hash, password)
	if err != nil {
		t.Fatalf("VerifyPassword: %v", err)
	}
	if !ok {
		t.Fatal("valid password did not verify")
	}
	ok, err = VerifyPassword(hash, "wrong password")
	if err != nil {
		t.Fatalf("VerifyPassword wrong: %v", err)
	}
	if ok {
		t.Fatal("wrong password verified")
	}
}

func TestVerifyPasswordRejectsMalformedHash(t *testing.T) {
	for _, encoded := range []string{"", "plain", "$argon2id$v=19$m=1$salt$key", "$argon2i$v=19$m=1,t=1,p=1$c2FsdA$a2V5"} {
		ok, err := VerifyPassword(encoded, "whatever")
		if ok {
			t.Fatalf("malformed hash %q verified", encoded)
		}
		if err == nil {
			t.Fatalf("malformed hash %q produced no error", encoded)
		}
	}
}

func TestValidatePassword(t *testing.T) {
	cases := []struct {
		password string
		valid    bool
	}{
		{"123456789", false},
		{"1234567890", true},
		{"короткий", false},
		{"пароль-из-десяти", true},
		{strings.Repeat("a", 1025), false},
	}
	for _, tc := range cases {
		err := ValidatePassword(tc.password)
		if (err == nil) != tc.valid {
			t.Fatalf("ValidatePassword(%q) error = %v, want valid=%v", tc.password, err, tc.valid)
		}
	}
}

func TestValidateTemporaryPassword(t *testing.T) {
	cases := []struct {
		password string
		valid    bool
	}{
		{"1234567", false},
		{"11111111", true},
		{"12345678", true},
		{strings.Repeat("a", 1025), false},
	}
	for _, tc := range cases {
		err := ValidateTemporaryPassword(tc.password)
		if (err == nil) != tc.valid {
			t.Fatalf("ValidateTemporaryPassword(%q) error = %v, want valid=%v", tc.password, err, tc.valid)
		}
	}
}

func TestTokensAndPasswords(t *testing.T) {
	one, err := RandomToken(32)
	if err != nil {
		t.Fatalf("RandomToken: %v", err)
	}
	two, err := RandomToken(32)
	if err != nil {
		t.Fatalf("RandomToken: %v", err)
	}
	if one == two || len(one) < 40 {
		t.Fatalf("unexpected tokens: %q %q", one, two)
	}
	if HashToken(one) == HashToken(two) {
		t.Fatal("token hashes collide")
	}
	if !TokensEqual(one, one) || TokensEqual(one, two) {
		t.Fatal("TokensEqual is wrong")
	}
	password, err := RandomPassword(16)
	if err != nil {
		t.Fatalf("RandomPassword: %v", err)
	}
	if len(password) != 16 {
		t.Fatalf("RandomPassword length = %d", len(password))
	}
	if err := ValidatePassword(password); err != nil {
		t.Fatalf("generated password invalid: %v", err)
	}
}

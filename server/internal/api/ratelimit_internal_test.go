package api

import (
	"testing"
	"time"
)

func TestLoginLimiterPerIPAndUsername(t *testing.T) {
	now := time.Date(2026, 11, 24, 10, 0, 0, 0, time.UTC)
	clock := func() time.Time { return now }
	limiter := newLoginLimiter(2, 10*time.Minute, clock)

	limiter.recordFailure("192.168.1.10", "alice")
	limiter.recordFailure("192.168.1.10", "alice")

	// The username is locked even from another IP.
	if wait, allowed := limiter.check("192.168.1.99", "alice"); allowed || wait <= 0 {
		t.Fatalf("username lock not enforced: allowed=%v wait=%s", allowed, wait)
	}
	// The IP is locked for a different username too.
	if wait, allowed := limiter.check("192.168.1.10", "bob"); allowed || wait <= 0 {
		t.Fatalf("IP lock not enforced: allowed=%v wait=%s", allowed, wait)
	}
	// An unrelated pair is unaffected.
	if _, allowed := limiter.check("192.168.1.20", "bob"); !allowed {
		t.Fatal("unrelated IP/username was locked")
	}

	// The lockout is finite.
	now = now.Add(5 * time.Minute)
	if _, allowed := limiter.check("192.168.1.99", "alice"); allowed {
		t.Fatal("username unlocked before lockout expiry")
	}
	now = now.Add(6 * time.Minute)
	if _, allowed := limiter.check("192.168.1.99", "alice"); !allowed {
		t.Fatal("username still locked after lockout expiry")
	}

	// A successful login clears both keys.
	limiter.recordFailure("192.168.1.30", "carol")
	limiter.recordFailure("192.168.1.30", "carol")
	limiter.reset("192.168.1.30", "carol")
	if _, allowed := limiter.check("192.168.1.30", "carol"); !allowed {
		t.Fatal("reset did not clear the IP key")
	}
	if _, allowed := limiter.check("192.168.1.31", "carol"); !allowed {
		t.Fatal("reset did not clear the username key")
	}
}

func TestLoginLimiterZeroLockoutUsesWindow(t *testing.T) {
	now := time.Date(2026, 11, 24, 10, 0, 0, 0, time.UTC)
	limiter := newLoginLimiter(1, 0, func() time.Time { return now })

	limiter.recordFailure("10.0.0.1", "dave")
	if _, allowed := limiter.check("10.0.0.1", "dave"); allowed {
		t.Fatal("limit not enforced without explicit lockout")
	}
	now = now.Add(loginFailureWindow + time.Second)
	if _, allowed := limiter.check("10.0.0.1", "dave"); !allowed {
		t.Fatal("failure window did not expire")
	}
}

func TestLoginLimiterSweepsExpiredEntries(t *testing.T) {
	now := time.Date(2026, 11, 24, 10, 0, 0, 0, time.UTC)
	limiter := newLoginLimiter(2, 10*time.Minute, func() time.Time { return now })

	limiter.recordFailure("10.0.0.1", "alice")
	limiter.recordFailure("10.0.0.1", "alice")
	if limiter.count() == 0 {
		t.Fatal("expected limiter entries")
	}

	now = now.Add(11 * time.Minute)
	limiter.mu.Lock()
	limiter.sweepLocked(now)
	limiter.mu.Unlock()
	if got := limiter.count(); got != 0 {
		t.Fatalf("expired limiter entries were not swept: %d", got)
	}
}

func TestTokenBucketRefillAndSweep(t *testing.T) {
	now := time.Date(2026, 11, 24, 10, 0, 0, 0, time.UTC)
	limiter := newTokenBucketLimiter(2, func() time.Time { return now })

	if _, allowed := limiter.allow("user-1"); !allowed {
		t.Fatal("first token rejected")
	}
	if _, allowed := limiter.allow("user-1"); !allowed {
		t.Fatal("second token rejected")
	}
	wait, allowed := limiter.allow("user-1")
	if allowed {
		t.Fatal("third token within the same minute was allowed")
	}
	if wait < 29*time.Second || wait > 31*time.Second {
		t.Fatalf("unexpected refill wait: %s", wait)
	}

	now = now.Add(30 * time.Second)
	if _, allowed := limiter.allow("user-1"); !allowed {
		t.Fatal("token was not refilled")
	}

	now = now.Add(11 * time.Minute)
	limiter.mu.Lock()
	limiter.sweepLocked(now)
	limiter.mu.Unlock()
	if got := limiter.count(); got != 0 {
		t.Fatalf("idle token buckets were not swept: %d", got)
	}
}

package api

import (
	"math"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	loginFailureWindow = time.Minute
	// Best-effort memory bound for in-memory limiters. Entries are swept by
	// age first; a hard cap protects the process from username/IP spraying.
	rateLimiterMaxEntries = 10000
	rateLimiterSweepEvery = time.Minute
	tokenBucketIdle       = 10 * time.Minute
)

// loginAttempt is the per-key state of the login failure limiter. Keys are
// independent: "ip:<addr>" and "user:<normalized username>".
type loginAttempt struct {
	windowStart time.Time
	failures    int
	lockedUntil time.Time
	lastSeen    time.Time
}

type loginLimiter struct {
	mu      sync.Mutex
	limit   int
	window  time.Duration
	lockout time.Duration
	now     func() time.Time
	entries map[string]*loginAttempt
	lastCut time.Time
}

func newLoginLimiter(limit int, lockout time.Duration, now func() time.Time) *loginLimiter {
	if limit <= 0 {
		return nil
	}
	if now == nil {
		now = time.Now
	}
	return &loginLimiter{
		limit:   limit,
		window:  loginFailureWindow,
		lockout: lockout,
		now:     now,
		entries: make(map[string]*loginAttempt),
	}
}

func loginIPKey(ip string) string { return "ip:" + ip }

// Bound the key even for malformed/usernames that never reach validation; the
// map cap then limits memory under a spray of arbitrary long names.
func loginUsernameKey(name string) string {
	return "user:" + strings.ToLower(truncateRunes(name, 256))
}

// check reports whether a login attempt may proceed and, when it is blocked,
// how long the client should wait. A locked username is blocked from any IP and
// a locked IP is blocked for any username, which keeps username enumeration and
// distributed guessing expensive.
func (l *loginLimiter) check(ip, username string) (time.Duration, bool) {
	if l == nil {
		return 0, true
	}
	now := l.now()
	l.mu.Lock()
	defer l.mu.Unlock()
	l.sweepLocked(now)

	var retry time.Duration
	for _, key := range []string{loginIPKey(ip), loginUsernameKey(username)} {
		entry := l.entries[key]
		if entry == nil {
			continue
		}
		if entry.lockedUntil.After(now) {
			if wait := entry.lockedUntil.Sub(now); wait > retry {
				retry = wait
			}
			continue
		}
		// With lockout=0 the key stays blocked only for the rest of the
		// one-minute failure window.
		windowEnd := entry.windowStart.Add(l.window)
		if entry.failures >= l.limit && windowEnd.After(now) {
			if wait := windowEnd.Sub(now); wait > retry {
				retry = wait
			}
		}
	}
	if retry > 0 {
		return retry, false
	}
	return 0, true
}

// recordFailure increments both keys. The attempt that reaches the limit still
// returns AUTH_INVALID; subsequent requests are rejected with 429 until the
// lockout expires.
func (l *loginLimiter) recordFailure(ip, username string) {
	if l == nil {
		return
	}
	now := l.now()
	l.mu.Lock()
	defer l.mu.Unlock()
	l.sweepLocked(now)

	for _, key := range []string{loginIPKey(ip), loginUsernameKey(username)} {
		entry := l.entries[key]
		if entry == nil {
			entry = &loginAttempt{windowStart: now}
			l.entries[key] = entry
		}
		entry.lastSeen = now
		if entry.lockedUntil.After(now) {
			continue
		}
		if !now.Before(entry.windowStart.Add(l.window)) {
			entry.windowStart = now
			entry.failures = 0
		}
		entry.failures++
		if entry.failures >= l.limit && l.lockout > 0 {
			entry.lockedUntil = now.Add(l.lockout)
		}
	}
	l.enforceCapLocked()
}

// reset clears both keys after a successful login.
func (l *loginLimiter) reset(ip, username string) {
	if l == nil {
		return
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	delete(l.entries, loginIPKey(ip))
	delete(l.entries, loginUsernameKey(username))
}

func (l *loginLimiter) sweepLocked(now time.Time) {
	if !l.lastCut.IsZero() && now.Sub(l.lastCut) < rateLimiterSweepEvery && len(l.entries) <= rateLimiterMaxEntries {
		return
	}
	l.lastCut = now
	for key, entry := range l.entries {
		if entry.lockedUntil.After(now) {
			continue
		}
		if now.Before(entry.windowStart.Add(l.window)) {
			continue
		}
		delete(l.entries, key)
	}
	l.enforceCapLocked()
}

func (l *loginLimiter) enforceCapLocked() {
	if len(l.entries) <= rateLimiterMaxEntries {
		return
	}
	// The map is deliberately bounded. Evicting arbitrary (rarely active)
	// entries is acceptable for an in-memory best-effort limiter: SQLite-backed
	// auth state and audit remain the source of truth.
	for key := range l.entries {
		if len(l.entries) <= rateLimiterMaxEntries {
			return
		}
		delete(l.entries, key)
	}
}

func (l *loginLimiter) count() int {
	if l == nil {
		return 0
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	return len(l.entries)
}

// tokenBucketLimiter is a per-user, per-class limiter with continuous refill.
// It is used for chat messages, upload starts and admin API calls.
type tokenBucket struct {
	tokens   float64
	lastSeen time.Time
}

type tokenBucketLimiter struct {
	mu           sync.Mutex
	capacity     float64
	refillPerSec float64
	now          func() time.Time
	buckets      map[string]*tokenBucket
	lastSweep    time.Time
}

func newTokenBucketLimiter(perMinute int, now func() time.Time) *tokenBucketLimiter {
	if perMinute <= 0 {
		return nil
	}
	if now == nil {
		now = time.Now
	}
	return &tokenBucketLimiter{
		capacity:     float64(perMinute),
		refillPerSec: float64(perMinute) / 60.0,
		now:          now,
		buckets:      make(map[string]*tokenBucket),
	}
}

// allow consumes one token or returns the time until one is available.
func (l *tokenBucketLimiter) allow(userID string) (time.Duration, bool) {
	if l == nil {
		return 0, true
	}
	now := l.now()
	l.mu.Lock()
	defer l.mu.Unlock()
	l.sweepLocked(now)

	bucket := l.buckets[userID]
	if bucket == nil {
		bucket = &tokenBucket{tokens: l.capacity, lastSeen: now}
		l.buckets[userID] = bucket
	}
	elapsed := now.Sub(bucket.lastSeen).Seconds()
	if elapsed < 0 {
		elapsed = 0
	}
	bucket.tokens = math.Min(l.capacity, bucket.tokens+elapsed*l.refillPerSec)
	bucket.lastSeen = now
	if bucket.tokens >= 1 {
		bucket.tokens--
		return 0, true
	}
	wait := time.Duration(((1 - bucket.tokens) / l.refillPerSec) * float64(time.Second))
	if wait < time.Second {
		wait = time.Second
	}
	return wait, false
}

func (l *tokenBucketLimiter) sweepLocked(now time.Time) {
	if !l.lastSweep.IsZero() && now.Sub(l.lastSweep) < rateLimiterSweepEvery && len(l.buckets) <= rateLimiterMaxEntries {
		return
	}
	l.lastSweep = now
	for key, bucket := range l.buckets {
		if now.Sub(bucket.lastSeen) > tokenBucketIdle {
			delete(l.buckets, key)
		}
	}
	if len(l.buckets) <= rateLimiterMaxEntries {
		return
	}
	for key := range l.buckets {
		if len(l.buckets) <= rateLimiterMaxEntries {
			return
		}
		delete(l.buckets, key)
	}
}

func (l *tokenBucketLimiter) count() int {
	if l == nil {
		return 0
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	return len(l.buckets)
}

func retryAfterSeconds(wait time.Duration) string {
	seconds := int64(math.Ceil(wait.Seconds()))
	if seconds < 1 {
		seconds = 1
	}
	return strconv.FormatInt(seconds, 10)
}

func (a *App) writeRateLimited(w http.ResponseWriter, r *http.Request, wait time.Duration, message string) {
	w.Header().Set("Retry-After", retryAfterSeconds(wait))
	a.writeError(w, r, http.StatusTooManyRequests, "RATE_LIMITED", message, nil)
}

// rejectLoginRateLimit checks both the IP and username buckets before any
// database lookup. The response is identical for known, unknown and disabled
// usernames so a locked account cannot be used as an enumeration oracle.
func (a *App) rejectLoginRateLimit(w http.ResponseWriter, r *http.Request, ip, username string) bool {
	wait, ok := a.loginLimiter.check(ip, username)
	if ok {
		return false
	}
	a.logger.Warn("login rate limited",
		"ip", ip,
		"request_id", requestIDFrom(r.Context()),
		"retry_after_seconds", retryAfterSeconds(wait),
	)
	a.writeRateLimited(w, r, wait, "Слишком много неудачных попыток входа. Повторите позже")
	return true
}

func (a *App) recordLoginLimitFailure(ip, username string) {
	a.loginLimiter.recordFailure(ip, username)
}

func (a *App) resetLoginRateLimit(ip, username string) {
	a.loginLimiter.reset(ip, username)
}

// allowUserRequest applies a per-user token bucket. The caller must have put
// the authenticated user into the request context (requireAuth).
func (a *App) allowUserRequest(w http.ResponseWriter, r *http.Request, limiter *tokenBucketLimiter) bool {
	if limiter == nil {
		return true
	}
	user, ok := userFrom(r.Context())
	if !ok {
		return true
	}
	wait, allowed := limiter.allow(user.ID)
	if allowed {
		return true
	}
	a.logger.Warn("per-user rate limited",
		"user_id", user.ID,
		"path", r.URL.Path,
		"request_id", requestIDFrom(r.Context()),
		"retry_after_seconds", retryAfterSeconds(wait),
	)
	a.writeRateLimited(w, r, wait, "Слишком много запросов. Повторите позже")
	return false
}

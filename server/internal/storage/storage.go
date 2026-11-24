// Package storage implements the v2 file lifecycle: chunked uploads, quota
// reservations, attachment linking, downloads, "Избранное" and retention
// cleanup (Q + E, midnight reset, disk pressure).
//
// The package deliberately operates on the same SQLite database as the chat
// package. It never exposes blob IDs or filesystem paths through the HTTP API.
package storage

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"lanchat/server/internal/id"
	"lanchat/server/internal/store"
)

// Defaults from docs/03-storage-and-retention.md.
const (
	DefaultMaxFileBytes      int64 = 2 << 30 // 2 GiB
	DefaultChunkSize         int64 = 4 << 20 // 4 MiB
	DefaultUploadTTL               = 24 * time.Hour
	DefaultCleanupInterval         = 15 * time.Minute
	DefaultDiskReserve       int64 = 1 << 30
	MaxAttachmentsPerMessage       = 10
	MaxOpenUploadsPerUser           = 3
	RetentionNotice                = "Сервис для пересылки, не для хранения. Файлы могут быть удалены автоочисткой."
)

// Errors returned by the storage service. The API package maps them to the
// protocol error envelope.
var (
	ErrNotFound          = errors.New("storage: not found")
	ErrForbidden         = errors.New("storage: forbidden")
	ErrGone              = errors.New("storage: gone")
	ErrConflict          = errors.New("storage: conflict")
	ErrFileTooLarge      = errors.New("storage: file too large")
	ErrQuotaExceeded     = errors.New("storage: quota exceeded")
	ErrDiskFull          = errors.New("storage: disk full")
	ErrUploadIncomplete  = errors.New("storage: upload incomplete")
	ErrHashMismatch      = errors.New("storage: hash mismatch")
	ErrOffsetMismatch    = errors.New("storage: offset mismatch")
	ErrChunkTooLarge     = errors.New("storage: chunk too large")
	ErrUploadExpired     = errors.New("storage: upload expired")
	ErrCleanupInProgress = errors.New("storage: cleanup in progress")
	ErrUploadLimit       = errors.New("storage: upload limit")
)

// ValidationError carries per-field validation messages.
type ValidationError struct {
	Fields map[string]string
}

func (e *ValidationError) Error() string { return "storage: validation" }

func validation(field, message string) error {
	return &ValidationError{Fields: map[string]string{field: message}}
}

// OffsetMismatchError tells the client which offset the server expects.
type OffsetMismatchError struct {
	Expected int64
	Received int64
}

func (e *OffsetMismatchError) Error() string { return "storage: offset mismatch" }

// UploadIncompleteError carries progress for 409 UPLOAD_INCOMPLETE.
type UploadIncompleteError struct {
	Received int64
	Declared int64
}

func (e *UploadIncompleteError) Error() string { return "storage: upload incomplete" }

// Options configures the storage service. Zero values select production
// defaults; tests may inject a clock, disk statistics and smaller limits.
type Options struct {
	DB      *sql.DB
	DataDir string
	// Location is the server timezone used for the 00:00 cleanup.
	Location *time.Location
	Logger   *slog.Logger
	// Now is injectable for deterministic cleanup tests.
	Now func() time.Time
	// DiskStats is injectable for disk-full tests.
	DiskStats func(path string) (free, total int64, err error)

	MaxFileBytes     int64
	ChunkSize        int64
	UploadTTL        time.Duration
	CleanupInterval  time.Duration
	DiskReserveBytes int64 // fixed override; 0 = max(1 GiB, 10% of volume)
}

// Service owns upload sessions, blobs, attachments, saved items and cleanup.
type Service struct {
	db        *sql.DB
	dataDir   string
	blobDir   string
	tempDir   string
	location  *time.Location
	logger    *slog.Logger
	nowFn     func() time.Time
	diskStats func(path string) (free, total int64, err error)

	maxFileBytes     int64
	chunkSize        int64
	uploadTTL        time.Duration
	cleanupInterval  time.Duration
	diskReserveBytes int64

	// mu serialises upload session changes and cleanup. SQLite itself is a
	// single-writer database, but this also protects temp files and makes the
	// quota decision deterministic within one process.
	mu      sync.Mutex
	running atomic.Bool
	started atomic.Bool
	bgWG    sync.WaitGroup

	// uploadLocks serialise chunks for one upload without holding the global
	// storage mutex while an HTTP body is being read.
	uploadLocksMu sync.Mutex
	uploadLocks   map[string]*uploadLock
}

type uploadLock struct {
	mu   sync.Mutex
	refs int
}

// lockUpload returns an unlock function for the per-upload critical section.
// Refcounting removes the entry when the last waiter leaves.
func (s *Service) lockUpload(uploadID string) func() {
	s.uploadLocksMu.Lock()
	if s.uploadLocks == nil {
		s.uploadLocks = make(map[string]*uploadLock)
	}
	entry := s.uploadLocks[uploadID]
	if entry == nil {
		entry = &uploadLock{}
		s.uploadLocks[uploadID] = entry
	}
	entry.refs++
	s.uploadLocksMu.Unlock()

	entry.mu.Lock()
	return func() {
		entry.mu.Unlock()
		s.uploadLocksMu.Lock()
		entry.refs--
		if entry.refs == 0 {
			delete(s.uploadLocks, uploadID)
		}
		s.uploadLocksMu.Unlock()
	}
}

// New constructs the storage service and prepares the data directories.
func New(opts Options) (*Service, error) {
	if opts.DB == nil {
		return nil, errors.New("storage: database is required")
	}
	if strings.TrimSpace(opts.DataDir) == "" {
		return nil, errors.New("storage: data dir is required")
	}
	logger := opts.Logger
	if logger == nil {
		logger = slog.Default()
	}
	loc := opts.Location
	if loc == nil {
		loc = time.Local
	}
	nowFn := opts.Now
	if nowFn == nil {
		nowFn = time.Now
	}
	diskStats := opts.DiskStats
	if diskStats == nil {
		diskStats = store.DiskStats
	}
	maxFile := opts.MaxFileBytes
	if maxFile <= 0 {
		maxFile = DefaultMaxFileBytes
	}
	chunkSize := opts.ChunkSize
	if chunkSize <= 0 {
		chunkSize = DefaultChunkSize
	}
	uploadTTL := opts.UploadTTL
	if uploadTTL <= 0 {
		uploadTTL = DefaultUploadTTL
	}
	cleanupInterval := opts.CleanupInterval
	if cleanupInterval <= 0 {
		cleanupInterval = DefaultCleanupInterval
	}

	dataDir, err := filepath.Abs(opts.DataDir)
	if err != nil {
		return nil, fmt.Errorf("storage: resolve data dir: %w", err)
	}
	s := &Service{
		db:               opts.DB,
		dataDir:          dataDir,
		blobDir:          filepath.Join(dataDir, "blobs"),
		tempDir:          filepath.Join(dataDir, "tmp", "uploads"),
		location:         loc,
		logger:           logger,
		nowFn:            nowFn,
		diskStats:        diskStats,
		maxFileBytes:     maxFile,
		chunkSize:        chunkSize,
		uploadTTL:        uploadTTL,
		cleanupInterval:  cleanupInterval,
		diskReserveBytes: opts.DiskReserveBytes,
	}
	for _, dir := range []string{s.blobDir, s.tempDir} {
		if err := os.MkdirAll(dir, 0o700); err != nil {
			return nil, fmt.Errorf("storage: create %s: %w", dir, err)
		}
	}
	return s, nil
}

// DB exposes the underlying database for tests and wiring.
func (s *Service) DB() *sql.DB { return s.db }

// DataDir returns the absolute data directory.
func (s *Service) DataDir() string { return s.dataDir }

// CleanupRunning reports whether a cleanup run is active.
func (s *Service) CleanupRunning() bool { return s.running.Load() }

// Now returns the service clock truncated to UTC storage precision.
func (s *Service) Now() time.Time { return s.nowFn().UTC() }

func (s *Service) nowString() string { return formatTime(s.Now()) }

func formatTime(t time.Time) string { return store.FormatTime(t) }

func parseTime(raw string) (time.Time, error) { return store.ParseTime(raw) }

// BlobPath returns the absolute on-disk path for a blob ID. The path is
// derived from the ID, never from a client-supplied filename.
func (s *Service) BlobPath(blobID string) string {
	if len(blobID) < 4 {
		return ""
	}
	return filepath.Join(s.blobDir, blobID[:2], blobID[2:4], blobID)
}

func (s *Service) tempPath(uploadID string) string {
	return filepath.Join(s.tempDir, uploadID+".part")
}

func (s *Service) removeTemp(uploadID string) {
	if uploadID == "" {
		return
	}
	if err := os.Remove(s.tempPath(uploadID)); err != nil && !errors.Is(err, os.ErrNotExist) {
		s.logger.Warn("remove upload temp", "upload_id", uploadID, "error", err)
	}
}

func (s *Service) removeBlobFile(blobID string) {
	path := s.BlobPath(blobID)
	if path == "" {
		return
	}
	if err := os.Remove(path); err != nil && !errors.Is(err, os.ErrNotExist) {
		s.logger.Warn("remove blob file", "blob_id", blobID, "error", err)
	}
	// Best effort: remove now-empty shard directories.
	_ = os.Remove(filepath.Dir(path))
	_ = os.Remove(filepath.Dir(filepath.Dir(path)))
}

func (s *Service) settings(ctx context.Context) (store.Settings, error) {
	return store.New(s.db).GetSettings(ctx)
}

// ---------------------------------------------------------------------------
// Wire types

// UploadSession is the API representation of upload_sessions.
type UploadSession struct {
	ID            string         `json:"id"`
	UploadID      string         `json:"upload_id"`
	UserID        string         `json:"user_id"`
	Filename      string         `json:"filename"`
	Size          int64          `json:"size"`
	SHA256        string         `json:"sha256"`
	MIME          string         `json:"mime"`
	ChunkSize     int64          `json:"chunk_size"`
	ReceivedBytes int64          `json:"received_bytes"`
	ReservedBytes int64          `json:"reserved_bytes"`
	Status        string         `json:"status"`
	CreatedAt     string         `json:"created_at"`
	ExpiresAt     string         `json:"expires_at"`
	CompletedAt   *string        `json:"completed_at"`
	AttachmentID  *string        `json:"attachment_id"`
	Quota         *QuotaDecision `json:"quota,omitempty"`
}

// MarshalJSON maps the internal database state to the protocol UploadStatus
// enum (active/completed/cancelled/expired) without changing the values used by
// the persistence layer.
func (u UploadSession) MarshalJSON() ([]byte, error) {
	type wire UploadSession
	copied := wire(u)
	switch u.Status {
	case "open":
		copied.Status = "active"
	case "complete":
		copied.Status = "completed"
	}
	return json.Marshal(copied)
}

// QuotaDecision documents the quota check performed when an upload starts.
type QuotaDecision struct {
	QuotaBytes            int64 `json:"quota_bytes"`
	DailyExtraQuotaBytes  int64 `json:"daily_extra_quota_bytes"`
	QuotaEffectiveToday   int64 `json:"quota_effective_today"`
	CleanupBytes          int64 `json:"cleanup_bytes"`
	UsedBytes             int64 `json:"used_bytes"`
	ReservedBytes         int64 `json:"reserved_bytes"`
	ForceCleanupPerformed bool  `json:"force_cleanup_performed"`
	FreedBytes            int64 `json:"freed_bytes"`
}

// Attachment is the public file metadata. The public file ID is the
// attachment ID; blob IDs never leave the server.
type Attachment struct {
	ID                 string   `json:"id"`
	MessageID          *string  `json:"message_id"`
	Filename           string   `json:"filename"`
	MIME               string   `json:"mime"`
	Size               int64    `json:"size"`
	SHA256             string   `json:"sha256"`
	Kind               string   `json:"kind"`
	Width              *int     `json:"width"`
	Height             *int     `json:"height"`
	DurationSeconds    *float64 `json:"duration_seconds"`
	ThumbnailAvailable bool     `json:"thumbnail_available"`
	UploadedBy         string   `json:"uploaded_by"`
	LinkedAt           *string  `json:"linked_at"`
	CreatedAt          string   `json:"created_at"`
	DeletedAt          *string  `json:"deleted_at"`
	DeletedReason      *string  `json:"deleted_reason"`
	Protected          bool     `json:"protected"`
	SavedReference     bool     `json:"saved_reference"`
}

// File is an attachment plus the internal filesystem location used by the API
// to stream it. BlobID/Path are never serialised.
type File struct {
	Attachment Attachment `json:"attachment"`
	BlobID     string     `json:"-"`
	Path       string     `json:"-"`
	ModTime    time.Time  `json:"-"`
}

// SavedMessage is a compact message representation embedded in saved items.
type SavedMessage struct {
	ID          string       `json:"id"`
	ChatID      string       `json:"chat_id"`
	Seq         int64        `json:"seq"`
	SenderID    *string      `json:"sender_id"`
	Type        string       `json:"type"`
	Text        *string      `json:"text"`
	ReplyToID   *string      `json:"reply_to_id"`
	Attachments []Attachment `json:"attachments"`
	CreatedAt   string       `json:"created_at"`
	EditedAt    *string      `json:"edited_at"`
	DeletedAt   *string      `json:"deleted_at"`
	DeletedBy   *string      `json:"deleted_by"`
	ClientMsgID *string      `json:"client_msg_id,omitempty"`
}

// SavedItem is one row of the personal forwarding inbox.
type SavedItem struct {
	ID              string        `json:"id"`
	UserID          string        `json:"user_id"`
	MessageID       *string       `json:"message_id"`
	AttachmentID    *string       `json:"attachment_id"`
	CreatedAt       string        `json:"created_at"`
	Message         *SavedMessage `json:"message,omitempty"`
	Attachment      *Attachment   `json:"attachment,omitempty"`
	Protected       bool          `json:"protected"`
	RetentionNotice string        `json:"retention_notice"`
}

// SavedItemsResponse is returned by POST save endpoints.
type SavedItemsResponse struct {
	Items           []SavedItem `json:"items"`
	RetentionNotice string      `json:"retention_notice"`
}

// SavedPage is a cursor page of saved items.
type SavedPage struct {
	Items           []SavedItem `json:"items"`
	HasMore         bool        `json:"has_more"`
	NextCursor      *string     `json:"next_cursor"`
	RetentionNotice string      `json:"retention_notice"`
}

// Usage contains real counters for the admin panel.
type Usage struct {
	UsedBytes      int64 `json:"used_bytes"`
	ReservedBytes  int64 `json:"reserved_bytes"`
	ProtectedBytes int64 `json:"protected_bytes"`
	SavedBytes     int64 `json:"saved_bytes"`
	DiskFree       int64 `json:"disk_free"`
	DiskTotal      int64 `json:"disk_total"`
	DiskReserve    int64 `json:"disk_reserve"`
	ActiveBlobs    int64 `json:"active_blobs"`
	UnlinkedCount  int64 `json:"unlinked_uploads"`
}

// CleanupRun mirrors cleanup_runs.
type CleanupRun struct {
	ID                    string         `json:"id"`
	Trigger               string         `json:"trigger"`
	Status                string         `json:"status"`
	StartedAt             string         `json:"started_at"`
	FinishedAt            *string        `json:"finished_at"`
	UsageBeforeBytes      int64          `json:"usage_before_bytes"`
	UsageAfterBytes       *int64         `json:"usage_after_bytes"`
	FreedBytes            int64          `json:"freed_bytes"`
	DeletedBlobs          int64          `json:"deleted_blobs"`
	DeletedAttachments    int64          `json:"deleted_attachments"`
	SkippedProtectedBytes int64          `json:"skipped_protected_bytes"`
	Error                 *string        `json:"error"`
	Details               map[string]any `json:"details"`
}

// attachmentKind classifies a file for clients.
func attachmentKind(mime, filename string) string {
	m := strings.ToLower(strings.TrimSpace(mime))
	ext := strings.ToLower(filepath.Ext(strings.TrimSpace(filename)))
	switch {
	case strings.HasPrefix(m, "image/"):
		return "image"
	case strings.HasPrefix(m, "video/"):
		return "video"
	case strings.HasPrefix(m, "audio/"):
		return "audio"
	case strings.Contains(m, "zip"), strings.Contains(m, "rar"),
		strings.Contains(m, "7z"), strings.Contains(m, "tar"),
		strings.Contains(m, "gzip"),
		ext == ".zip", ext == ".rar", ext == ".7z", ext == ".tar",
		ext == ".gz", ext == ".tgz":
		return "archive"
	case strings.Contains(m, "pdf"), strings.HasPrefix(m, "text/"),
		strings.Contains(m, "word"), strings.Contains(m, "document"),
		strings.Contains(m, "sheet"), strings.Contains(m, "presentation"),
		ext == ".pdf", ext == ".doc", ext == ".docx", ext == ".xls",
		ext == ".xlsx", ext == ".ppt", ext == ".pptx", ext == ".txt",
		ext == ".odt", ext == ".ods", ext == ".odp":
		return "document"
	case strings.TrimSpace(filename) != "":
		return "file"
	default:
		return "other"
	}
}

func newAttachmentID() string { return id.New() }

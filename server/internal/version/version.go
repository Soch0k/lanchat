// Package version exposes build/protocol information.
package version

const (
	// Version is the server release version. It can be overridden at build
	// time with -ldflags "-X lanchat/server/internal/version.Version=...".
	Version = "0.4.1"

	// Protocol is the API contract version exposed to clients.
	Protocol = 2
)

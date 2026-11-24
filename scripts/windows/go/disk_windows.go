//go:build windows

// This file is not part of the upstream server source tree. It is used only
// by scripts/windows/build-server-windows.sh as a build overlay until the
// Unix-only DiskStats implementation is split with build tags upstream.
package store

import (
	"fmt"

	"golang.org/x/sys/windows"
)

// DiskStats returns free and total bytes of the volume containing path.
// freeBytesAvailable is used for free, matching the Bavail semantics of the
// Unix implementation (space available to the current user).
func DiskStats(path string) (free, total int64, err error) {
	volumePath, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return 0, 0, fmt.Errorf("disk stats %s: %w", path, err)
	}

	var freeAvailable, totalBytes, totalFree uint64
	if err := windows.GetDiskFreeSpaceEx(volumePath, &freeAvailable, &totalBytes, &totalFree); err != nil {
		return 0, 0, fmt.Errorf("disk stats %s: %w", path, err)
	}

	return int64(freeAvailable), int64(totalBytes), nil
}

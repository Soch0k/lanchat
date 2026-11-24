//go:build windows

package store

import (
	"fmt"

	"golang.org/x/sys/windows"
)

// DiskStats returns free and total bytes of the filesystem containing path.
func DiskStats(path string) (free, total int64, err error) {
	ptr, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return 0, 0, fmt.Errorf("disk path %s: %w", path, err)
	}
	var freeAvailable, totalBytes, totalFree uint64
	if err := windows.GetDiskFreeSpaceEx(ptr, &freeAvailable, &totalBytes, &totalFree); err != nil {
		return 0, 0, fmt.Errorf("GetDiskFreeSpaceEx %s: %w", path, err)
	}
	return int64(freeAvailable), int64(totalBytes), nil
}

//go:build !windows

// This file is not part of the upstream server source tree. It is used only
// by scripts/windows/build-server-windows.sh as a build overlay until the
// Unix-only DiskStats implementation is split with build tags upstream.
package store

import (
	"fmt"
	"syscall"
)

// DiskStats returns free and total bytes of the filesystem containing path.
func DiskStats(path string) (free, total int64, err error) {
	var stat syscall.Statfs_t
	if err := syscall.Statfs(path, &stat); err != nil {
		return 0, 0, fmt.Errorf("statfs %s: %w", path, err)
	}
	blockSize := int64(stat.Bsize)
	free = int64(stat.Bavail) * blockSize
	total = int64(stat.Blocks) * blockSize
	return free, total, nil
}

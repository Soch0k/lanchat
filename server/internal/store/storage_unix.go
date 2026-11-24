//go:build !windows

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

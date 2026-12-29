// SPDX-License-Identifier: GPL-3.0-or-later
// Linux renameat2 RENAME_NOREPLACE, without a native library dependency.
// On filesystems/older kernels that cannot support it, the caller falls
// back to an exclusively created final file, never an overwriting rename.
package main

import (
	"os"
	"path"
	"runtime"
	"syscall"
	"unsafe"
)

func renameNoReplace(root *os.Root, old, new string) error {
	if path.Dir(old) != path.Dir(new) {
		return syscall.EINVAL
	}
	var nr uintptr
	switch runtime.GOARCH {
	case "amd64":
		nr = 316
	case "mipsle", "mips":
		nr = 4351
	default:
		return syscall.ENOSYS
	}
	dir, e := root.Open(path.Dir(old))
	if e != nil {
		return e
	}
	defer dir.Close()
	from, e := syscall.BytePtrFromString(path.Base(old))
	if e != nil {
		return e
	}
	to, e := syscall.BytePtrFromString(path.Base(new))
	if e != nil {
		return e
	}
	_, _, err := syscall.Syscall6(nr, dir.Fd(), uintptr(unsafe.Pointer(from)), dir.Fd(), uintptr(unsafe.Pointer(to)), 1, 0)
	runtime.KeepAlive(dir)
	runtime.KeepAlive(from)
	runtime.KeepAlive(to)
	if err != 0 {
		return err
	}
	return nil
}

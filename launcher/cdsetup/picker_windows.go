package main

import (
	"fmt"
	"runtime"
	"syscall"
	"unsafe"
)

type fileDialog struct{ methods *fileDialogMethods }
type fileDialogMethods struct {
	queryInterface, addRef, release uintptr
	show                            uintptr
	setFileTypes                    uintptr
	_                               [4]uintptr
	setOptions                      uintptr
	_                               [7]uintptr
	setTitle                        uintptr
	_                               [2]uintptr
	getResult                       uintptr
}

type shellItem struct{ methods *shellItemMethods }
type shellItemMethods struct {
	queryInterface, addRef, release uintptr
	bindToHandler, getParent        uintptr
	getDisplayName                  uintptr
}

type fileFilter struct{ name, pattern *uint16 }

func dialogResult(result uintptr) error {
	const cancelled = 0x800704c7
	if uint32(result) == cancelled {
		return errCancelled
	}
	if int32(result) < 0 {
		return fmt.Errorf("Windows file picker (0x%08x)", uint32(result))
	}
	return nil
}

// IFileOpenDialog is owned by Setup, so it follows the application's focus and taskbar entry.
func pickWindowsMedia(owner uintptr, kind string, english bool) (string, error) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	ole := syscall.NewLazyDLL("ole32.dll")
	result, _, _ := ole.NewProc("CoInitializeEx").Call(0, 2) // COINIT_APARTMENTTHREADED
	if err := dialogResult(result); err != nil {
		return "", err
	}
	defer ole.NewProc("CoUninitialize").Call()

	class := syscall.GUID{Data1: 0xdc1c5a9c, Data2: 0xe88a, Data3: 0x4dde, Data4: [8]byte{0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}}
	iid := syscall.GUID{Data1: 0xd57c7288, Data2: 0xd4ad, Data3: 0x4768, Data4: [8]byte{0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}}
	var dialog *fileDialog
	result, _, _ = ole.NewProc("CoCreateInstance").Call(uintptr(unsafe.Pointer(&class)), 0, 1,
		uintptr(unsafe.Pointer(&iid)), uintptr(unsafe.Pointer(&dialog)))
	if err := dialogResult(result); err != nil {
		return "", err
	}
	defer syscall.SyscallN(dialog.methods.release, uintptr(unsafe.Pointer(dialog)))
	result, _, _ = syscall.SyscallN(dialog.methods.setTitle, uintptr(unsafe.Pointer(dialog)),
		uintptr(unsafe.Pointer(wide(pickerTitle(kind, english)))))
	if err := dialogResult(result); err != nil {
		return "", err
	}

	const forceFileSystem, pathMustExist, fileMustExist, pickFolders = 0x40, 0x800, 0x1000, 0x20
	options := uintptr(forceFileSystem | pathMustExist)
	switch kind {
	case "folder", "installation", "hd-source":
		options |= pickFolders
	default:
		options |= fileMustExist
		filter := fileFilter{wide("Disc images (*.iso;*.mdf;*.mds)"), wide("*.iso;*.mdf;*.mds")}
		if !english {
			filter.name = wide("Cd-images (*.iso;*.mdf;*.mds)")
		}
		if kind == "patch" {
			filter = fileFilter{wide("Westwood 1.006 (*.exe)"), wide("*.exe")}
		}
		result, _, _ = syscall.SyscallN(dialog.methods.setFileTypes, uintptr(unsafe.Pointer(dialog)), 1, uintptr(unsafe.Pointer(&filter)))
		if err := dialogResult(result); err != nil {
			return "", err
		}
	}
	result, _, _ = syscall.SyscallN(dialog.methods.setOptions, uintptr(unsafe.Pointer(dialog)), options)
	if err := dialogResult(result); err != nil {
		return "", err
	}
	result, _, _ = syscall.SyscallN(dialog.methods.show, uintptr(unsafe.Pointer(dialog)), owner)
	if err := dialogResult(result); err != nil {
		return "", err
	}

	var item *shellItem
	result, _, _ = syscall.SyscallN(dialog.methods.getResult, uintptr(unsafe.Pointer(dialog)), uintptr(unsafe.Pointer(&item)))
	if err := dialogResult(result); err != nil {
		return "", err
	}
	defer syscall.SyscallN(item.methods.release, uintptr(unsafe.Pointer(item)))
	var path *uint16
	result, _, _ = syscall.SyscallN(item.methods.getDisplayName, uintptr(unsafe.Pointer(item)), 0x80058000,
		uintptr(unsafe.Pointer(&path))) // SIGDN_FILESYSPATH
	if err := dialogResult(result); err != nil {
		return "", err
	}
	defer ole.NewProc("CoTaskMemFree").Call(uintptr(unsafe.Pointer(path)))
	var length int
	for *(*uint16)(unsafe.Add(unsafe.Pointer(path), 2*length)) != 0 {
		length++
	}
	return syscall.UTF16ToString(unsafe.Slice(path, length)), nil
}

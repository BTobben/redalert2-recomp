package main

import (
	"bytes"
	_ "embed"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"unsafe"
)

//go:embed placement_windows.ps1
var linkScript string

// SHGetKnownFolderPath honours folder redirection (including OneDrive Desktop).
func knownFolder(id syscall.GUID) string {
	var p *uint16
	get := syscall.NewLazyDLL("shell32.dll").NewProc("SHGetKnownFolderPath")
	hr, _, _ := get.Call(uintptr(unsafe.Pointer(&id)), 0x4000, 0, uintptr(unsafe.Pointer(&p))) // KF_FLAG_DONT_VERIFY
	if int32(hr) < 0 || p == nil {
		return ""
	}
	defer syscall.NewLazyDLL("ole32.dll").NewProc("CoTaskMemFree").Call(uintptr(unsafe.Pointer(p)))
	var n int
	for *(*uint16)(unsafe.Add(unsafe.Pointer(p), 2*n)) != 0 {
		n++
	}
	return syscall.UTF16ToString(unsafe.Slice(p, n))
}

func programDestination() string {
	folder := knownFolder(syscall.GUID{Data1: 0x5cd7aee2, Data2: 0x2219, Data3: 0x4a67, Data4: [8]byte{0xb8, 0x5d, 0x6c, 0x9c, 0xe1, 0x56, 0x60, 0xcb}})
	if !filepath.IsAbs(folder) {
		local := os.Getenv("LOCALAPPDATA")
		if !filepath.IsAbs(local) {
			return ""
		}
		folder = filepath.Join(local, "Programs")
	}
	return filepath.Join(folder, "Red Alert 2 Recomp")
}
func preferredInstall() string {
	dst := programDestination()
	if dst != "" {
		if _, err := selectedRoot(dst); err == nil {
			return dst
		}
	}
	return ""
}
func userLocations() (string, string) {
	desktop := knownFolder(syscall.GUID{Data1: 0xb4bfcc3a, Data2: 0xdb2c, Data3: 0x424c, Data4: [8]byte{0xb0, 0x29, 0x7f, 0xe9, 0x9a, 0x87, 0xc6, 0x41}})
	downloads := knownFolder(syscall.GUID{Data1: 0x374de290, Data2: 0x123f, Data3: 0x4565, Data4: [8]byte{0x91, 0x64, 0x39, 0xc4, 0x92, 0x5e, 0x46, 0x7b}})
	return desktop, downloads
}
func installCandidates(root string) []string {
	desktop, downloads := userLocations()
	return discoverInstalls(root, desktop, downloads)
}
func placementDestination(source string) placementPlan {
	plan := placementPlan{}
	desktop, downloads := userLocations()
	if below(desktop, source) || below(downloads, source) {
		dst := programDestination()
		if dst != "" && !strings.EqualFold(source, dst) && !below(source, dst) {
			_, err := os.Lstat(dst)
			if errors.Is(err, os.ErrNotExist) {
				plan.Destination = dst
			} else if dst == preferredInstall() {
				plan.Destination = dst
				plan.Existing = true
			}
		}
	}
	return plan
}

func inspectPlacement(root, shortcutSource string, offerFolder bool) (*placementPlan, error) {
	plan := placementPlan{}
	target := root
	if offerFolder {
		plan = placementDestination(root)
		if plan.Destination != "" && !plan.Existing {
			target = plan.Destination
		}
	}
	if regularFile(hostPath(root)) {
		links, err := windowsLinks(shortcutSource, target, false, false)
		if err != nil {
			return &plan, err
		}
		plan.Desktop = links.Desktop
		plan.Menu = links.Menu
	}
	return &plan, nil
}
func windowsLinks(source, root string, desktop, menu bool) (placementPlan, error) {
	header := fmt.Sprintf("$source=%s\n$root=%s\n$writeDesktop=$%t\n$writeMenu=$%t\n", psQuote(source), psQuote(root), desktop, menu)
	cmd := exec.Command(powerShell(), "-NoProfile", "-NonInteractive", "-STA", "-EncodedCommand", encodePowerShell(header+linkScript))
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
	var result placementPlan
	out, err := cmd.Output()
	if err != nil {
		var exit *exec.ExitError
		if errors.As(err, &exit) {
			return result, fmt.Errorf("Windows shortcuts: %s (%w)", exit.Stderr, err)
		}
		return result, err
	}
	err = json.Unmarshal(out, &result)
	return result, err
}
func removeInstallLinks(root string) error {
	header := "$source=$root=" + psQuote(root) + "\n$removeLinks=$true\n"
	cmd := exec.Command(powerShell(), "-NoProfile", "-NonInteractive", "-STA", "-EncodedCommand", encodePowerShell(header+linkScript))
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
	return cmd.Run()
}

func installLinks(source, root string, desktop, menu bool) error {
	if !desktop && !menu {
		return nil
	}
	icon, err := content.ReadFile("ui/favicon.ico")
	if err != nil {
		return err
	}
	c, err := readChange(root, "recomp.ico")
	if err != nil {
		return err
	}
	if !bytes.Equal(c.before, icon) {
		if err = replaceFile(c.path, icon, c.mode); err != nil {
			return err
		}
	}
	_, err = windowsLinks(source, root, desktop, menu)
	return err
}

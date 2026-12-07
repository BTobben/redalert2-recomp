package main

import (
	"context"
	"encoding/base64"
	"encoding/binary"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"unicode/utf16"
	"unsafe"
)

const gameExecutable = `build-game\ra2.exe`

func normalizeDrive(path string) string {
	if len(path) == 2 && path[1] == ':' {
		return path + `\`
	}
	return path
}

func powerShell() string {
	return filepath.Join(os.Getenv("SystemRoot"), `System32\WindowsPowerShell\v1.0\powershell.exe`)
}

func openBrowser(string) error {
	return errors.New("Windows Setup uses its own window.")
}

func showStartupError(message string) {
	title, _ := syscall.UTF16PtrFromString("Red Alert 2 Recomp")
	body, _ := syscall.UTF16PtrFromString(message)
	user32 := syscall.NewLazyDLL("user32.dll")
	_, _, _ = user32.NewProc("MessageBoxW").Call(0, uintptr(unsafe.Pointer(body)), uintptr(unsafe.Pointer(title)), 0x10)
}

func pickMedia(ctx context.Context, kind string, english bool) (string, error) {
	if err := ctx.Err(); err != nil {
		return "", err
	}
	return pickWindowsMedia(0, kind, english)
}

func reserveBuild(root string) (func(), error) {
	dir := filepath.Join(root, "work")
	if err := os.MkdirAll(dir, 0755); err != nil {
		return nil, err
	}
	path, err := syscall.UTF16PtrFromString(filepath.Join(dir, ".cdsetup.lock"))
	if err != nil {
		return nil, err
	}
	handle, err := syscall.CreateFile(path, syscall.GENERIC_WRITE, syscall.FILE_SHARE_DELETE, nil, syscall.OPEN_ALWAYS, syscall.FILE_ATTRIBUTE_NORMAL, 0)
	if err == syscall.Errno(32) {
		return nil, errors.New("Een ander installatievenster gebruikt deze Recomp-map.")
	}
	if err != nil {
		return nil, err
	}
	return func() { _ = syscall.CloseHandle(handle) }, nil
}

func moveForUninstall(root, backup string) error {
	// Explorer normally launches Setup with the installation as its working
	// directory. Release that directory before asking Windows to move it.
	if cwd, err := os.Getwd(); err == nil && (strings.EqualFold(root, cwd) || below(root, cwd)) {
		if err = os.Chdir(filepath.Dir(root)); err != nil {
			return err
		}
	}
	if err := os.Rename(root, backup); err != nil {
		return errors.New("Sluit het spel en andere Setup-vensters. Open Setup vanuit een andere map als Windows de installatiemap in gebruik houdt.")
	}
	return nil
}

func buildCommand(root, output, toolkit string, discs []string, patch string, update bool) *exec.Cmd {
	args := "-Yes -Games ra2"
	if len(discs) == 2 {
		args += " -Cd1 " + psQuote(discs[0]) + " -Cd2 " + psQuote(discs[1])
		if patch != "" {
			args += " -CdPatch " + psQuote(patch)
		}
	}
	environment := "$env:RECOMP_LAUNCHER = '1'\n"
	if toolkit != "" {
		environment += "$env:PCRECOMP = " + psQuote(toolkit) + "\n"
	}
	// Close the output file after each record so the wizard sees a single
	// newly completed compile task even when the next task takes minutes.
	worker := environment +
		"$log = " + psQuote(output) + "\n" +
		"try {\n" +
		"  $global:LASTEXITCODE = 0\n" +
		"  & " + psQuote(filepath.Join(root, "tools", "setup.ps1")) + " " + args + " *>&1 | ForEach-Object { $_ | Out-File -LiteralPath $log -Encoding utf8 -Width 4000 -Append }\n" +
		"  exit $LASTEXITCODE\n" +
		"} catch { $_.ToString() | Out-File -LiteralPath $log -Encoding utf8 -Append; exit 1 }"
	if update {
		cmd := exec.Command(powerShell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-EncodedCommand", encodePowerShell(worker))
		cmd.Dir = root
		cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
		return cmd
	}
	workerArguments := "-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + encodePowerShell(worker)
	elevate := "$ErrorActionPreference = 'Stop'\n" +
		"try {\n  $p = Start-Process -Verb RunAs -FilePath " + psQuote(powerShell()) +
		" -ArgumentList " + psQuote(workerArguments) + " -WindowStyle Hidden -Wait -PassThru\n" +
		"  exit $p.ExitCode\n" +
		"} catch {\n" +
		"  if ($_.Exception.NativeErrorCode -eq 1223 -or $_.Exception.InnerException.NativeErrorCode -eq 1223) { exit 1223 }\n" +
		"  $_.ToString() | Out-File -LiteralPath " + psQuote(output) + " -Encoding utf8 -Append\n" +
		"  exit 1\n}"
	cmd := exec.Command(powerShell(), "-NoProfile", "-EncodedCommand", encodePowerShell(elevate))
	cmd.Dir = root
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
	return cmd
}

func psQuote(s string) string {
	return "'" + strings.ReplaceAll(s, "'", "''") + "'"
}

func encodePowerShell(s string) string {
	units := utf16.Encode([]rune(s))
	data := make([]byte, len(units)*2)
	for i, unit := range units {
		binary.LittleEndian.PutUint16(data[2*i:], unit)
	}
	return base64.StdEncoding.EncodeToString(data)
}

func configureHDEngine(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
}

func openVulkan() (func(string) uintptr, func()) {
	root := os.Getenv("SystemRoot")
	if !filepath.IsAbs(root) {
		return nil, nil
	}
	lib, err := syscall.LoadDLL(filepath.Join(root, "System32", "vulkan-1.dll"))
	if err != nil {
		return nil, nil
	}
	return func(name string) uintptr {
		proc, err := lib.FindProc(name)
		if err != nil {
			return 0
		}
		return proc.Addr()
	}, func() { _ = lib.Release() }
}

func runFrontend(a *installer, noBrowser bool) error {
	if noBrowser {
		return runBrowser(a, true)
	}
	return runWindowsWizard(a)
}

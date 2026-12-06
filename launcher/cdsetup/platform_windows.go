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

func openBrowser(url string) error {
	for _, dir := range []string{os.Getenv("ProgramFiles(x86)"), os.Getenv("ProgramFiles"), os.Getenv("LOCALAPPDATA")} {
		if dir == "" {
			continue
		}
		for _, browser := range []string{`Microsoft\Edge\Application\msedge.exe`, `Google\Chrome\Application\chrome.exe`} {
			if path := filepath.Join(dir, browser); regularFile(path) {
				if detached(exec.Command(path, "--app="+url)) == nil {
					return nil
				}
			}
		}
	}
	return detached(exec.Command(filepath.Join(os.Getenv("SystemRoot"), "System32", "rundll32.exe"), "url.dll,FileProtocolHandler", url))
}

func showStartupError(message string) {
	title, _ := syscall.UTF16PtrFromString("Red Alert 2 Recomp")
	body, _ := syscall.UTF16PtrFromString(message)
	user32 := syscall.NewLazyDLL("user32.dll")
	_, _, _ = user32.NewProc("MessageBoxW").Call(0, uintptr(unsafe.Pointer(body)), uintptr(unsafe.Pointer(title)), 0x10)
}

func pickMedia(ctx context.Context, kind string, english bool) (string, error) {
	script := `
[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
Add-Type -AssemblyName System.Windows.Forms
$owner = New-Object Windows.Forms.Form
$owner.TopMost = $true
$owner.ShowInTaskbar = $false
$owner.Opacity = 0
$owner.Show()
`
	if kind == "folder" || kind == "installation" || kind == "hd-source" {
		script += `
$dialog = New-Object Windows.Forms.FolderBrowserDialog
$dialog.Description = @@TITLE@@
$dialog.ShowNewFolderButton = $false
if ($dialog.ShowDialog($owner) -eq 'OK') { [Console]::WriteLine($dialog.SelectedPath) }
`
	} else {
		script += `
$dialog = New-Object Windows.Forms.OpenFileDialog
$dialog.Title = @@TITLE@@
$dialog.Filter = 'Disc images (*.iso;*.mdf;*.mds)|*.iso;*.mdf;*.mds'
$dialog.CheckFileExists = $true
if ($dialog.ShowDialog($owner) -eq 'OK') { [Console]::WriteLine($dialog.FileName) }
`
	}
	script = strings.ReplaceAll(script, "@@TITLE@@", psQuote(pickerTitle(kind, english)))
	if kind == "patch" {
		script = strings.ReplaceAll(script, "Disc images (*.iso;*.mdf;*.mds)|*.iso;*.mdf;*.mds", "Westwood 1.006 (*.exe)|*.exe")
	}
	script += "\n$dialog.Dispose()\n$owner.Dispose()"
	cmd := exec.CommandContext(ctx, powerShell(), "-NoProfile", "-STA", "-EncodedCommand", encodePowerShell("$ErrorActionPreference = 'Stop'\n"+script))
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
	out, err := cmd.Output()
	if err != nil {
		return "", errors.New("De bestandskiezer kon niet openen. Vul het volledige pad in.")
	}
	if len(out) == 0 {
		return "", errCancelled
	}
	return strings.TrimRight(string(out), "\r\n"), nil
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
	handle, err := syscall.CreateFile(path, syscall.GENERIC_WRITE, 0, nil, syscall.OPEN_ALWAYS, syscall.FILE_ATTRIBUTE_NORMAL, 0)
	if err == syscall.Errno(32) {
		return nil, errors.New("Een ander installatievenster gebruikt deze Recomp-map.")
	}
	if err != nil {
		return nil, err
	}
	return func() { _ = syscall.CloseHandle(handle) }, nil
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
	worker := environment +
		"$log = " + psQuote(output) + "\n" +
		"try {\n" +
		"  $global:LASTEXITCODE = 0\n" +
		"  & " + psQuote(filepath.Join(root, "tools", "setup.ps1")) + " " + args + " *>&1 | Out-File -LiteralPath $log -Encoding utf8 -Width 4000\n" +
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

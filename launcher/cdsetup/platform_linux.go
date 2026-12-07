package main

import (
	"context"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"

	"github.com/ebitengine/purego"
)

const gameExecutable = "build-linux64-game/ra2"

func normalizeDrive(path string) string { return path }

func openBrowser(url string) error {
	for _, browser := range []string{"chromium", "google-chrome", "microsoft-edge"} {
		if path, err := exec.LookPath(browser); err == nil {
			if detached(exec.Command(path, "--app="+url)) == nil {
				return nil
			}
		}
	}
	return detached(exec.Command("xdg-open", url))
}

func showStartupError(message string) {
	_ = exec.Command("zenity", "--error", "--title=Red Alert 2 Recomp", "--text="+message, "--no-markup").Run()
}

func pickMedia(ctx context.Context, kind string, english bool) (string, error) {
	var cmd *exec.Cmd
	title := pickerTitle(kind, english)
	if path, err := exec.LookPath("zenity"); err == nil {
		args := []string{"--file-selection", "--title=" + title}
		if kind == "folder" || kind == "installation" || kind == "hd-source" {
			args = append(args, "--directory")
		} else if kind == "patch" {
			args = append(args, "--file-filter=Westwood 1.006 | *.[eE][xX][eE]")
		} else {
			args = append(args, "--file-filter=ISO / MDF / MDS | *.[iI][sS][oO] *.[mM][dD][fFsS]")
		}
		cmd = exec.CommandContext(ctx, path, args...)
	} else if path, err := exec.LookPath("kdialog"); err == nil {
		args := []string{"--title", title, "--getopenfilename", ".", "*.iso *.mdf *.mds *.ISO *.MDF *.MDS|ISO / MDF / MDS"}
		if kind == "folder" || kind == "installation" || kind == "hd-source" {
			args = []string{"--title", title, "--getexistingdirectory", "."}
		} else if kind == "patch" {
			args = []string{"--title", title, "--getopenfilename", ".", "*.exe *.EXE|Westwood 1.006"}
		}
		cmd = exec.CommandContext(ctx, path, args...)
	} else {
		return "", errors.New("Vul het volledige pad in of installeer Zenity of KDialog om te bladeren.")
	}
	cmd.Stderr = os.Stderr
	out, err := cmd.Output()
	if err != nil {
		var exit *exec.ExitError
		if errors.As(err, &exit) && exit.ExitCode() == 1 {
			return "", errCancelled
		}
		return "", errors.New("De bestandskiezer kon niet openen. Vul het volledige pad in.")
	}
	return strings.TrimRight(string(out), "\r\n"), nil
}

func reserveBuild(root string) (func(), error) {
	dir := filepath.Join(root, "work")
	if err := os.MkdirAll(dir, 0755); err != nil {
		return nil, err
	}
	lock, err := os.OpenFile(filepath.Join(dir, ".cdsetup.lock"), os.O_CREATE|os.O_RDWR, 0600)
	if err != nil {
		return nil, err
	}
	if err := syscall.Flock(int(lock.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		_ = lock.Close()
		return nil, errors.New("Een ander installatievenster gebruikt deze Recomp-map.")
	}
	return func() { _ = lock.Close() }, nil
}

func buildCommand(root, output, toolkit string, discs []string, patch string, update bool) *exec.Cmd {
	args := []string{
		"-c", `output=$1; shift; exec bash ./setup.sh "$@" >"$output" 2>&1`,
		"cdsetup", output, "ra2", "--yes", "--linux64",
	}
	if len(discs) == 2 {
		args = append(args, "--cd1", discs[0], "--cd2", discs[1])
		if patch != "" {
			args = append(args, "--cd-patch", patch)
		}
	}
	cmd := exec.Command("bash", args...)
	cmd.Dir = root
	cmd.Env = append(os.Environ(), "RECOMP_LAUNCHER=1")
	if toolkit != "" {
		cmd.Env = append(cmd.Env, "PCRECOMP="+toolkit)
	}
	return cmd
}

func placementDestination(string) placementPlan { return placementPlan{} }
func inspectPlacement(root, shortcutSource string, offerFolder bool) (*placementPlan, error) {
	return nil, nil
}
func installLinks(source, root string, desktop, menu bool) error { return errors.New("Windows only") }
func preferredInstall() string                                   { return "" }

func installCandidates(root string) []string { return nil }

func moveForUninstall(root, backup string) error { return os.Rename(root, backup) }
func removeInstallLinks(string) error            { return nil }

func configureHDEngine(_ *exec.Cmd) {}

func openVulkan() (func(string) uintptr, func()) {
	lib, err := purego.Dlopen("libvulkan.so.1", purego.RTLD_NOW|purego.RTLD_LOCAL)
	if err != nil {
		return nil, nil
	}
	return func(name string) uintptr {
		address, _ := purego.Dlsym(lib, name)
		return address
	}, func() { _ = purego.Dlclose(lib) }
}

func runFrontend(a *installer, noBrowser bool) error { return runBrowser(a, noBrowser) }

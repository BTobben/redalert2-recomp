package main

import (
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

func TestDisplayPreservesSettings(t *testing.T) {
	root := t.TempDir()
	game := filepath.Join(root, "game")
	host := hostPath(root)
	for _, dir := range []string{game, filepath.Dir(host)} {
		if err := os.MkdirAll(dir, 0755); err != nil {
			t.Fatal(err)
		}
	}
	old := "[Video]\r\nScreenWidth=640\r\nScreenHeight=480\r\n[Audio]\r\nVolume=70\r\n"
	settings := filepath.Join(game, "RA2.INI")
	for path, data := range map[string]string{settings: old, host: "test host"} {
		if err := os.WriteFile(path, []byte(data), 0644); err != nil {
			t.Fatal(err)
		}
	}
	if got := activeScale(root); got != "sharp" {
		t.Fatalf("default scaling: %s", got)
	}
	q := updateRequest{Resolution: "3840x2160", Scale: "integer", Window: "0"}
	changes, err := displayChanges(root, q)
	if err != nil || len(changes) != 2 {
		t.Fatal(changes, err)
	}
	backup, err := applyChanges(root, changes)
	if err != nil {
		t.Fatal(err)
	}
	for path, want := range map[string]string{
		settings:                                     "[Video]\r\nScreenWidth=3840\r\nScreenHeight=2160\r\nAllowHiResModes=yes\r\nRecompAutoSize=manual\r\n[Audio]\r\nVolume=70\r\n",
		filepath.Join(backup, "game", "RA2.INI"):     old,
		filepath.Join(filepath.Dir(host), "ra2.ini"): "[present]\nscale=integer\nfullscreen=0\n",
	} {
		b, err := os.ReadFile(path)
		if err != nil || string(b) != want {
			t.Fatalf("%s: %q, %v", path, b, err)
		}
	}
	if got := activeScale(root); got != "integer" {
		t.Fatalf("saved scaling: %s", got)
	}
	if changes, err = displayChanges(root, q); err != nil || len(changes) != 0 {
		t.Fatal("second apply", changes, err)
	}
	preset := updateRequest{Resolution: "1280x720", Window: "0", External: true}
	changes, err = displayChanges(root, preset)
	if runtime.GOOS == "windows" {
		if err != nil || len(changes) != 2 {
			t.Fatalf("Windows capture preset: %v, %v", changes, err)
		}
		if _, err := applyChanges(root, changes); err != nil {
			t.Fatal(err)
		}
		data, err := os.ReadFile(filepath.Join(filepath.Dir(host), "ra2.ini"))
		if err != nil || !strings.Contains(string(data), "window=center720") || activeScale(root) != "integer" {
			t.Fatalf("capture window: %q, %v", data, err)
		}
	} else if err == nil || len(changes) != 0 {
		t.Fatal("Windows capture preset accepted on another OS")
	}
}

func TestDisplayEnablesHighResModesWithoutReplacingSavedSize(t *testing.T) {
	root := t.TempDir()
	game := filepath.Join(root, "game")
	if err := os.Mkdir(game, 0755); err != nil {
		t.Fatal(err)
	}
	settings := filepath.Join(game, "RA2.INI")
	initial := "[Video]\nScreenWidth=1024\nScreenHeight=768\nAllowHiResModes=no\n"
	tests := []string{"auto"}
	if runtime.GOOS == "windows" {
		tests = append(tests, "")
	}
	for _, resolution := range tests {
		if err := os.WriteFile(settings, []byte(initial), 0644); err != nil {
			t.Fatal(err)
		}
		changes, err := displayChanges(root, updateRequest{Resolution: resolution})
		if err != nil || len(changes) != 1 {
			t.Fatal(changes, err)
		}
		want := strings.Replace(initial, "AllowHiResModes=no", "AllowHiResModes=yes", 1)
		if resolution == "auto" {
			want += "RecompAutoSize=auto\n"
		}
		if got := string(changes[0].after); got != want {
			t.Fatalf("resolution %q: got %q, want %q", resolution, got, want)
		}
	}
}

func TestUpdateRestoresAfterWriteFailure(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, "setup.sh")
	if err := os.WriteFile(path, []byte("original"), 0755); err != nil {
		t.Fatal(err)
	}
	changes := []change{{path: path, before: []byte("original"), after: []byte("new"), mode: 0755, exists: true},
		{path: filepath.Join(root, "missing", "test"), after: []byte("new"), mode: 0644}}
	if _, err := applyChanges(root, changes); err == nil {
		t.Fatal("expected failure")
	}
	got, err := os.ReadFile(path)
	if err != nil || string(got) != "original" {
		t.Fatal("rollback", err, string(got))
	}
}

func TestReadChangeRejectsRedirectedChildOfCanonicalRoot(t *testing.T) {
	root, other := t.TempDir(), t.TempDir()
	target := filepath.Join(root, "build-game")
	if err := os.Symlink(other, target); err != nil {
		t.Skipf("directory symlinks are unavailable: %v", err)
	}
	if _, err := readChange(root, filepath.Join("build-game", "ra2.ini")); err == nil {
		t.Fatal("accepted a redirected build folder")
	}
}

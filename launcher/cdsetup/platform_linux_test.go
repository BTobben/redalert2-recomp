package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestLinuxUpdateBuilds64BitWithoutCDMedia(t *testing.T) {
	t.Setenv("PCRECOMP", "/legacy/toolkit")
	root := t.TempDir()
	log := filepath.Join(root, "setup.log")
	toolkit := filepath.Join(root, "bundled toolkit")
	if err := os.WriteFile(filepath.Join(root, "setup.sh"), []byte("printf '%s\\n' \"$@\" \"$PCRECOMP\""), 0644); err != nil {
		t.Fatal(err)
	}
	if err := buildCommand(root, log, toolkit, nil, "", true).Run(); err != nil {
		t.Fatal(err)
	}
	output, err := os.ReadFile(log)
	if err != nil {
		t.Fatal(err)
	}
	if want := "ra2\n--yes\n--linux64\n" + toolkit + "\n"; string(output) != want {
		t.Fatalf("build input: %q, want %q", output, want)
	}
}

func TestUpdateSavesSelectedDisplayOptionsAfterBuild(t *testing.T) {
	root := t.TempDir()
	game := filepath.Join(root, "game")
	if err := os.Mkdir(game, 0755); err != nil {
		t.Fatal(err)
	}
	setup := "mkdir -p build-linux64-game\n" +
		"touch build-linux64-game/ra2\n" +
		"echo '[present]' > build-linux64-game/ra2.ini\n"
	old := "[Video]\nScreenWidth=1024\nScreenHeight=768\n[Audio]\nVolume=70\n"
	settings := filepath.Join(game, "RA2.INI")
	for path, data := range map[string]string{settings: old, filepath.Join(root, "setup.sh"): setup} {
		if err := os.WriteFile(path, []byte(data), 0644); err != nil {
			t.Fatal(err)
		}
	}
	backup := filepath.Join(root, "recomp-backup-example")
	if err := os.Mkdir(backup, 0700); err != nil {
		t.Fatal(err)
	}
	release := make(chan struct{})
	a := &installer{root: root}
	a.beginBuild(root, nil, "", func() { close(release) }, true, func() (string, error) { return backup, nil }, hdRequest{HDMethod: "off"},
		&updateRequest{Resolution: "1280x800", Supersampling: "4", Scale: "smooth", Window: "0"})
	select {
	case <-release:
	case <-time.After(5 * time.Second):
		t.Fatal("update did not finish")
	}
	state := a.snapshotState()
	if state.Status != "done" || state.Backup != backup {
		t.Fatalf("update status %s, error %s, backup %s", state.Status, state.Error, state.Backup)
	}
	want := map[string]string{
		settings:                                 "ScreenWidth=1280\nScreenHeight=800",
		filepath.Join(backup, "game", "RA2.INI"): old,
		filepath.Join(root, "build-linux64-game", "ra2.ini"): "scale=smooth\nsupersampling=4\nfullscreen=0",
	}
	for path, match := range want {
		if data, err := os.ReadFile(path); err != nil || !strings.Contains(string(data), match) {
			t.Fatalf("%s: %q, %v", path, data, err)
		}
	}
}

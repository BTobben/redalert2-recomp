package main

import (
	"context"
	"os"
	"path/filepath"
	"testing"
)

func TestPlacementCopy(t *testing.T) {
	base := t.TempDir()
	downloads := filepath.Join(base, "Downloads")
	root := filepath.Join(downloads, "redalert2-recomp-main", "redalert2-recomp-main")
	files := map[string]string{"run_lift.py": "script", "game/game.exe": "guest", "game/save01.sav": "saved game", "mods/ra2/local/map.mpr": "map", "build-game/ra2.exe": "host", "build-game/ra2.ini": "options", "build-game/build.ninja": "old path", "build-game/CMakeFiles/absolute": "old path", "work/.cdsetup.lock": "locked"}
	for name, data := range files {
		file := filepath.Join(root, name)
		if err := os.MkdirAll(filepath.Dir(file), 0755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(file, []byte(data), 0644); err != nil {
			t.Fatal(err)
		}
	}
	canonicalRoot, err := filepath.EvalSymlinks(root)
	if err != nil {
		t.Fatal(err)
	}
	if found := discoverInstalls(root, downloads); len(found) != 1 || found[0] != canonicalRoot {
		t.Fatal(found)
	}
	if !below(downloads, root) || below(downloads, downloads) || below(downloads, downloads+"-old") {
		t.Fatal("folder boundary")
	}
	dest := filepath.Join(base, "Programs", "Red Alert 2 Recomp")
	if err := copyInstallation(context.Background(), root, dest); err != nil {
		t.Fatal(err)
	}
	for name, data := range files {
		target := filepath.Join(dest, name)
		if skipCopy(filepath.FromSlash(name)) {
			if _, err := os.Stat(target); !os.IsNotExist(err) {
				t.Fatal(target)
			}
			continue
		}
		for _, dir := range []string{root, dest} {
			b, err := os.ReadFile(filepath.Join(dir, name))
			if err != nil || string(b) != data {
				t.Fatal(name, err)
			}
		}
	}
	if err := copyInstallation(context.Background(), root, dest); err == nil {
		t.Fatal("overwrote existing installation")
	}
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	other := dest + "2"
	if err := copyInstallation(ctx, root, other); err == nil {
		t.Fatal("expected cancellation")
	}
	if _, err := os.Stat(other); !os.IsNotExist(err) {
		t.Fatal("partial copy published")
	}
}

// A stale dialog must never silently rebuild the selected source folder.
func TestUpdateRejectsUnavailablePlacementBeforeBuild(t *testing.T) {
	root := t.TempDir()
	if err := os.Mkdir(filepath.Join(root, "game"), 0755); err != nil {
		t.Fatal(err)
	}
	for _, file := range []string{"run_lift.py", "game/game.exe", "game/.recomp-cd.json"} {
		if err := os.WriteFile(filepath.Join(root, file), []byte("fixture"), 0644); err != nil {
			t.Fatal(err)
		}
	}
	a := &installer{root: root}
	for _, choice := range []buildPlacement{copyThenBuild, buildExisting, "unknown"} {
		_, _, err := a.update(updateRequest{Path: root, Placement: choice}, "api/update")
		if err == nil || a.state.Status == "running" {
			t.Fatalf("update accepted unavailable destination: %s", choice)
		}
		err = a.install(installRequest{Reuse: true, Placement: choice})
		if err == nil || a.state.Status == "running" {
			t.Fatalf("rebuild accepted unavailable destination: %s", choice)
		}
	}
	if _, err := os.Stat(filepath.Join(root, "work")); !os.IsNotExist(err) {
		t.Fatal("unexpected source build lock or work files", err)
	}
}

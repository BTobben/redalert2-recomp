package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestBundledToolkitReusedAcrossExtractedUpdaters(t *testing.T) {
	root, err := filepath.EvalSymlinks(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	oldRevision, newRevision := strings.Repeat("a", 40), strings.Repeat("b", 40)
	bundle := func(revision string) string {
		source := t.TempDir()
		for name, content := range map[string]string{
			bundledRevisionFile:           revision + "\n",
			"tools/lift/lift32.py":        "lifter",
			"runtime/native32/native32.c": "runtime",
		} {
			path := filepath.Join(source, name)
			if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(path, []byte(content), 0644); err != nil {
				t.Fatal(err)
			}
		}
		return source
	}
	olderUpdater := bundle(oldRevision)
	first, err := stageBundledToolkit(root, olderUpdater)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.RemoveAll(olderUpdater); err != nil {
		t.Fatal(err)
	}
	file := filepath.Join(first, "runtime", "native32", "native32.c")
	before, err := os.Stat(file)
	if err != nil {
		t.Fatal(err)
	}
	second, err := stageBundledToolkit(root, bundle(oldRevision))
	if err != nil || second != first {
		t.Fatalf("same revision from another folder must reuse %q, got %q (%v)", first, second, err)
	}
	after, err := os.Stat(file)
	if err != nil || !os.SameFile(before, after) || !before.ModTime().Equal(after.ModTime()) {
		t.Fatalf("cached source was changed: %v", err)
	}
	newer, err := stageBundledToolkit(root, bundle(newRevision))
	if err != nil || newer == first || !regularFile(filepath.Join(newer, "runtime", "native32", "native32.c")) {
		t.Fatalf("new revision must have its own toolkit, got %q (%v)", newer, err)
	}
}

func TestBuildTaskCounterKeepsSetupStage(t *testing.T) {
	var a installer
	a.record("[6/7] Red Alert 2: building build-game/ra2.exe")
	a.record("Build [37/91] Building C object recomp_0035.c.obj")
	if a.state.Step != 6 || a.state.Total != 7 || a.state.BuildTasks != "37/91" {
		t.Fatalf("unexpected setup progress: %+v", a.state)
	}
	a.record("[7/7] Making the shortcuts")
	if a.state.Step != 7 || a.state.BuildTasks != "" {
		t.Fatalf("stale build progress: %+v", a.state)
	}
}

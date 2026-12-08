package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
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
	if a.state.Step != 6 || a.state.Total != 7 || a.state.Progress == nil || a.state.Progress.Done != 37 || a.state.Progress.Total != 91 {
		t.Fatalf("unexpected setup progress: %+v", a.state)
	}
	a.record("[7/7] Making the shortcuts")
	if a.state.Step != 7 || a.state.Progress != nil {
		t.Fatalf("stale build progress: %+v", a.state)
	}
}

func TestMeasuredCompileProgress(t *testing.T) {
	var a installer
	a.record("[6/7] Compiling")
	a.record("Build progress 5/91 5700 1")
	p := a.snapshotState().Progress
	if p == nil || p.Done != 5 || p.Total != 91 || p.Percent != 5 || p.Seconds != 5700 || p.Jobs != 1 {
		t.Fatalf("unexpected measured progress: %+v", p)
	}
	a.record("Build progress 0/86 0 1")
	if a.state.Progress.Percent != 0 || a.state.Progress.Seconds != 0 {
		t.Fatal("retry retained its old estimate")
	}
	a.record("[7/7] Shortcuts")
	if a.state.Progress != nil {
		t.Fatal("unmeasured phase retained compiler progress")
	}
}

func TestOverdueBuildEstimateKeepsTheLastTaskCount(t *testing.T) {
	var a installer
	a.record("Build [5/91] Building C object recomp_0004.c.obj")
	a.record("Build progress 5/91 120 1")
	start := time.Now().Add(-10 * time.Minute)
	a.state.Progress.measuredAt = start
	if p := a.state.Progress.live(start.Add(time.Minute)); p.Seconds != 60 || p.WaitingSeconds != 0 {
		t.Fatalf("expected countdown while the estimate is current, got %+v", p)
	}
	a.record("Build [5/91] Building C object recomp_0004.c.obj")
	a.record("Build progress 5/91 120 1")
	if p := a.snapshotState().Progress; p.Seconds != 0 || p.WaitingSeconds < 600 || p.Done != 5 {
		t.Fatalf("repeated count restarted an expired estimate: %+v", p)
	}
	a.record("Build [6/91] Building C object recomp_0005.c.obj")
	a.record("Build progress 6/91 90 1")
	if p := a.snapshotState().Progress; p.Seconds <= 0 || p.WaitingSeconds != 0 || p.Done != 6 {
		t.Fatalf("new progress did not resume the estimate: %+v", p)
	}
	a.record("Build progress 0/91 90 1")
	a.state.Progress.measuredAt = start
	a.record("Compiling with 1 parallel job(s).")
	a.record("Build progress 0/91 90 1")
	if p := a.snapshotState().Progress; p.Seconds <= 0 || p.WaitingSeconds != 0 || p.Done != 0 {
		t.Fatalf("compiler retry with the same plan retained a stale estimate: %+v", p)
	}
}

func TestFunctionProgressUsesOnlyCurrentStageTime(t *testing.T) {
	var a installer
	a.record("[4/5] Red Alert 2: lifting to C")
	a.record("[*] split entries (the middle of the function before them): 453, 116s")
	if a.liftStarted.IsZero() || time.Since(a.liftStarted) > time.Second {
		t.Fatal("setup time was included in the translation rate")
	}
	a.liftStarted = time.Now().Add(-10 * time.Second)
	a.record("[*]   400/1000 (0 err)")
	p := a.snapshotState().Progress
	if p == nil || p.Kind != "lift" || p.Percent != 40 || p.Seconds < 14 || p.Seconds > 16 {
		t.Fatalf("unexpected translation progress: %+v", p)
	}
	a.record("[5/5] Red Alert 2: building")
	if a.state.Progress != nil || !a.liftStarted.IsZero() {
		t.Fatal("translation count leaked into compilation")
	}
}

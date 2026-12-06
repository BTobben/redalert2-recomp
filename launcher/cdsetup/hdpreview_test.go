package main

import (
	"bytes"
	"image"
	"image/color"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
)

func TestVisualPreviewReusesAndRepairsMenuExports(t *testing.T) {
	root := t.TempDir()
	game := filepath.Join(root, "game")
	if err := os.Mkdir(game, 0700); err != nil {
		t.Fatal(err)
	}
	const menu = 0x9dd7eda5
	if err := os.WriteFile(filepath.Join(game, "language.mix"), mockMIX(menu, minimalPCX()), 0600); err != nil {
		t.Fatal(err)
	}
	methods, err := (hdRequest{HDMethod: "off", HDMenu: true}).checked()
	if err != nil || !methods.HDMenu {
		t.Fatalf("standalone preview selection lost: %+v, %v", methods, err)
	}
	a := &installer{state: setupState{Target: root, StartedAt: 123, Status: "done"}}
	prepare := func(reuse bool) {
		a.prepareHD(root, methods)
		results := a.state.VisualPreviews
		if len(results) != 1 || results[0] != (previewResult{ID: "menu", Reused: reuse}) || a.state.HDOutput != "" {
			t.Fatalf("expected menu-only preview with reuse=%v, got %+v and HD output %q", reuse, results, a.state.HDOutput)
		}
	}
	prepare(false)
	prepare(true)
	file := filepath.Join(artworkPreviewDir(root, "menu"), "edges.png")
	original, err := os.ReadFile(file)
	if err != nil {
		t.Fatal(err)
	}
	corrupt := bytes.Clone(original)
	corrupt[len(corrupt)-1] ^= 0xff
	if err := os.WriteFile(file, corrupt, 0600); err != nil {
		t.Fatal(err)
	}
	prepare(false)
	repaired, err := os.ReadFile(file)
	if err != nil || !bytes.Equal(repaired, original) {
		t.Fatalf("preview was not repaired: %v", err)
	}
	for _, trial := range []struct {
		query string
		code  int
	}{
		{"set=menu&image=edges&job=123", http.StatusOK},
		{"set=menu&image=edges&job=122", http.StatusNotFound},
		{"set=dirt-road&image=cpu-2x&job=123", http.StatusNotFound},
		{"set=menu&image=../../game/language.mix&job=123", http.StatusNotFound},
	} {
		recorder := httptest.NewRecorder()
		a.serveVisualPreview(recorder, httptest.NewRequest(http.MethodGet, "/?"+trial.query, nil))
		if recorder.Code != trial.code || (trial.code == http.StatusOK && !bytes.Equal(recorder.Body.Bytes(), repaired)) {
			t.Errorf("%s returned %d, want %d", trial.query, recorder.Code, trial.code)
		}
	}
}

func TestMenuEdgeGuideKeepsOriginalRegistration(t *testing.T) {
	source := image.NewGray(image.Rect(8, 10, 16, 16))
	for y := range 6 {
		for x := 4; x < 8; x++ {
			source.SetGray(x+8, y+10, color.Gray{Y: 255})
		}
	}
	edges := menuEdgeGuide(source)
	if edges.Bounds().Size() != source.Bounds().Size() || edges.GrayAt(3, 2).Y == 0 || edges.GrayAt(2, 2).Y != 0 {
		t.Fatalf("edge guide lost the source line: %v, %v, %v", edges.Bounds(), edges.GrayAt(3, 2), edges.GrayAt(2, 2))
	}
}

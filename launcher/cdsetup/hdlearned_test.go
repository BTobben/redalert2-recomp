package main

import (
	"image"
	"image/color"
	"image/draw"
	"image/png"
	"os"
	"path/filepath"
	"testing"
)

func TestLearnedArtworkUsesLocalColorsAndPreservesAlpha(t *testing.T) {
	source := image.NewNRGBA(image.Rect(3, 5, 15, 17))
	ground := color.NRGBA{30, 50, 80, 255}
	stroke := color.NRGBA{200, 160, 140, 255}
	draw.Draw(source, source.Bounds(), image.NewUniform(ground), image.Point{}, draw.Src)
	for y := 8; y < 16; y++ {
		for x := y - 5; x < 15; x++ {
			source.SetNRGBA(x, y, stroke)
		}
	}
	hole := image.Pt(12, 12)
	source.SetNRGBA(hole.X, hole.Y, color.NRGBA{0, 0, 255, 0})

	result := scaleLearnedArtwork(source)
	if result.Bounds() != image.Rect(0, 0, 24, 24) {
		t.Fatal(result.Bounds())
	}
	adjusted := false
	for y := range result.Bounds().Dy() {
		for x := range result.Bounds().Dx() {
			dst := result.NRGBAAt(x, y)
			src := source.NRGBAAt(3+x/2, 5+y/2)
			if dst.A != src.A {
				t.Fatalf("changed coverage at (%d,%d)", x, y)
			}
			if dst.A == 0 {
				continue
			}
			if dst.B < ground.B || dst.B > stroke.B {
				t.Fatalf("unexpected color excursion at (%d,%d): %v", x, y, dst)
			}
			adjusted = adjusted || dst != src
		}
	}
	if !adjusted {
		t.Fatal("filter did not resolve any subpixel edges")
	}
}

func TestLearnedPackBuildsAndReusesCompatibleArtwork(t *testing.T) {
	root := t.TempDir()
	game := filepath.Join(root, "game")
	if err := os.Mkdir(game, 0700); err != nil {
		t.Fatal(err)
	}
	source := image.NewNRGBA(image.Rect(0, 0, 128, 96))
	draw.Draw(source, source.Bounds(), image.NewUniform(color.NRGBA{19, 51, 91, 255}), image.Point{}, draw.Src)
	for y := range 96 {
		for x := y; x < 128; x++ {
			source.SetNRGBA(x, y, color.NRGBA{223, 163, 63, 255})
		}
	}
	file, err := os.Create(filepath.Join(game, "menu.png"))
	if err != nil {
		t.Fatal(err)
	}
	if err := png.Encode(file, source); err != nil {
		t.Fatal(err)
	}
	if err := file.Close(); err != nil {
		t.Fatal(err)
	}
	progress := func(string) {}
	request := hdRequest{HDMethod: "learned"}
	cache, count, reused, _, err := prepareArtwork(root, request, progress)
	if err != nil || count != 1 || reused {
		t.Fatalf("first preparation: count=%d, reused=%v, error=%v", count, reused, err)
	}
	input, err := gameArtwork(root)
	if err != nil {
		t.Fatal(err)
	}
	if !artworkInstalled(cache, input.id, "learned") || artworkInstalled(cache, input.id, "cpu") {
		t.Fatal("filter must have an independently versioned cache")
	}
	for _, mode := range []string{"learned", "auto"} {
		if _, _, reused, _, err = prepareArtwork(root, hdRequest{HDMethod: mode}, progress); !reused || err != nil {
			t.Fatalf("mode %q did not reuse the prepared pack: %v", mode, err)
		}
	}
}

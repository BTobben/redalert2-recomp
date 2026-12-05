package main

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"
)

func TestScale2xArtworkKeepsSpriteAlpha(t *testing.T) {
	red := color.NRGBA{R: 220, A: 255}
	blue := color.NRGBA{B: 150, A: 255}
	transparent := color.NRGBA{}
	src := image.NewNRGBA(image.Rect(3, 5, 6, 8))
	src.SetNRGBA(4, 5, red)
	src.SetNRGBA(3, 6, red)
	src.SetNRGBA(4, 6, blue)

	out := scale2xArtwork(src)
	if got := out.Bounds(); got != image.Rect(0, 0, 6, 6) {
		t.Fatalf("scaled bounds = %v", got)
	}
	tests := []struct {
		x, y int
		want color.NRGBA
	}{
		{2, 2, red},         // a continuation of the red edge
		{3, 2, blue},        // retain the other side of the source pixel
		{3, 3, blue},        // two transparent neighbours cannot fill it
		{1, 1, transparent}, // two red neighbours cannot fill the hole
	}
	for _, tc := range tests {
		if got := out.NRGBAAt(tc.x, tc.y); got != tc.want {
			t.Errorf("pixel (%d,%d) = %v, want %v", tc.x, tc.y, got, tc.want)
		}
	}
	for y := 0; y < 6; y++ {
		for x := 0; x < 6; x++ {
			if got, want := out.NRGBAAt(x, y).A, src.NRGBAAt(3+x/2, 5+y/2).A; got != want {
				t.Errorf("alpha (%d,%d) = %d, want %d", x, y, got, want)
			}
		}
	}
}

func TestVulkanBlendKeepsHalfTheSourceAndRejectsBadOutput(t *testing.T) {
	dir := t.TempDir()
	src := image.NewNRGBA(image.Rect(0, 0, 2, 1))
	src.SetNRGBA(0, 0, color.NRGBA{R: 80, A: 255})
	src.SetNRGBA(1, 0, color.NRGBA{R: 120, A: 255})
	out := image.NewNRGBA(image.Rect(0, 0, 4, 2))
	for y := range 2 {
		for x := range 4 {
			out.SetNRGBA(x, y, color.NRGBA{R: 100, A: 255})
		}
	}
	write := func(name string, img image.Image) string {
		t.Helper()
		path := filepath.Join(dir, name)
		f, err := os.Create(path)
		if err != nil {
			t.Fatal(err)
		}
		if err := png.Encode(f, img); err != nil {
			t.Fatal(err)
		}
		if err := f.Close(); err != nil {
			t.Fatal(err)
		}
		return path
	}
	input, output := write("source.png", src), write("output.png", out)
	if err := validateGPUArtwork(input, output, true); err != nil {
		t.Fatal(err)
	}
	f, err := os.Open(output)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	got, err := png.Decode(f)
	if err != nil {
		t.Fatal(err)
	}
	for x, want := range []uint8{90, 95, 105, 110} {
		pixel := color.NRGBAModel.Convert(got.At(x, 0)).(color.NRGBA)
		if pixel.R != want || pixel.A != 255 {
			t.Errorf("pixel %d = %v, want red %d and opaque alpha", x, pixel, want)
		}
	}
	if err := validateGPUArtwork(input, write("bad.png", image.NewRGBA(out.Bounds())), true); err == nil {
		t.Fatal("black transparent output passed validation")
	}
}

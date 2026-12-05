package main

import (
	"image"
	"image/color"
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

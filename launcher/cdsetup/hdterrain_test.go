package main

import (
	"encoding/binary"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"
)

func TestTerrainPreviewJoinsAdjacentDiamonds(t *testing.T) {
	dir := t.TempDir()
	source, output := filepath.Join(dir, "game"), filepath.Join(dir, "out")
	if err := os.Mkdir(source, 0700); err != nil {
		t.Fatal(err)
	}
	data := make([]byte, 24+2*(tmpHeaderSize+tmpPixels))
	put := func(offset, value int) { binary.LittleEndian.PutUint32(data[offset:], uint32(value)) }
	put(0, 2)
	put(4, 1)
	put(8, tmpWidth)
	put(12, tmpHeight)
	for i := range 2 {
		offset := 24 + i*(tmpHeaderSize+tmpPixels)
		put(16+4*i, offset)
		put(offset, 30*i)
		put(offset+4, 15*i)
		end := offset + tmpHeaderSize + tmpPixels
		for pixel := offset + tmpHeaderSize; pixel < end; pixel++ {
			data[pixel] = byte(i + 1)
		}
	}
	palette := make([]byte, 768)
	palette[3], palette[6] = 8, 24
	_, tileID := artworkNameIDs("proad03.urb")
	_, paletteID := artworkNameIDs("isourb.pal")
	bundle := mockMIX(1, mockMIX(tileID, data))
	if err := os.WriteFile(filepath.Join(source, "RA2.MIX"), bundle, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(source, "urban.mix"), mockMIX(paletteID, palette), 0600); err != nil {
		t.Fatal(err)
	}
	if err := previewTerrain(dir, output, "Proad03.urb"); err != nil {
		t.Fatal(err)
	}
	read := func(suffix string) func(int, int) color.NRGBA {
		f, err := os.Open(filepath.Join(output, "proad03.urb-"+suffix+".png"))
		if err != nil {
			t.Fatal(err)
		}
		atlas, err := png.Decode(f)
		f.Close()
		if err != nil {
			t.Fatal(err)
		}
		return func(x, y int) color.NRGBA { return color.NRGBAModel.Convert(atlas.At(x, y)).(color.NRGBA) }
	}
	original, baseline, enhanced := read("source"), read("reference-2x"), read("cpu-2x")
	a, b := original(57, 15), original(58, 15)
	if a.A != 255 || b.A != 255 || a.R >= b.R {
		t.Fatalf("tiles failed to meet at the expected boundary: %v, %v", a, b)
	}
	before, after := baseline(115, 30), enhanced(115, 30)
	if before != a || after.A != a.A || after.R <= a.R || after.R >= b.R {
		t.Fatalf("boundary was not blended using its neighbor: %v → %v", before, after)
	}
	for y := range 90 {
		for x := range 180 {
			if baseline(x, y).A != enhanced(x, y).A {
				t.Fatalf("terrain coverage changed at (%d,%d)", x, y)
			}
		}
	}
	put(24+36, 1)
	if _, err := flatTerrainAtlas(data, palette); err == nil {
		t.Fatal("expected extra faces to be rejected")
	}
	put(16, 23)
	if _, err := flatTerrainAtlas(data, palette); err == nil {
		t.Fatal("expected out-of-range tile offset to be rejected")
	}
}

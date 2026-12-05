package main

import (
	"encoding/binary"
	"encoding/json"
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"
)

func TestArtworkValidationRejectsBlackGPUFrames(t *testing.T) {
	source := image.NewNRGBA(image.Rect(0, 0, 24, 24))
	for y := range 24 {
		for x := range 24 {
			source.SetNRGBA(x, y, color.NRGBA{R: uint8(110 + x), G: uint8(65 + y), B: 100, A: 255})
		}
	}
	if !artworkMatchesSource(source, scale2xArtwork(source)) {
		t.Fatal("a correct 2× render should pass")
	}
	black := image.NewRGBA(image.Rect(0, 0, 48, 48))
	for y := range 48 {
		for x := range 48 {
			black.SetRGBA(x, y, color.RGBA{A: 255})
		}
	}
	if artworkMatchesSource(source, black) {
		t.Fatal("a black 2× render should fail")
	}
}

func TestPrepareLocalGameArtworkAndReuse(t *testing.T) {
	root := t.TempDir()
	game := filepath.Join(root, "game")
	if err := os.Mkdir(game, 0700); err != nil {
		t.Fatal(err)
	}
	pcx := minimalPCX()
	mix := mockMIX(7, mockMIX(8, pcx))
	if err := os.WriteFile(filepath.Join(game, "ra2.mix"), mix, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(game, "sprite.shp"), minimalSHP(), 0600); err != nil {
		t.Fatal(err)
	}
	request := hdRequest{HDMethod: "cpu"}
	output, count, reused, fallback, err := prepareArtwork(root, request, func(string) {})
	if err != nil || count != 2 || reused || fallback {
		t.Fatalf("first run = %q, %d, reused=%v, fallback=%v, err=%v", output, count, reused, fallback, err)
	}
	bytes, err := os.ReadFile(filepath.Join(output, "manifest.json"))
	if err != nil {
		t.Fatal(err)
	}
	var manifest hdManifest
	if err := json.Unmarshal(bytes, &manifest); err != nil {
		t.Fatal(err)
	}
	if manifest.SourceID == "" || len(manifest.Assets) != 1 || len(manifest.Indexed) != 1 {
		t.Fatalf("manifest = %#v", manifest)
	}
	picture := filepath.Join(output, manifest.Assets[0].Image)
	f, err := os.Open(picture)
	if err != nil {
		t.Fatal(err)
	}
	img, err := png.Decode(f)
	f.Close()
	if err != nil {
		t.Fatal(err)
	}
	if img.Bounds() != image.Rect(0, 0, 4, 4) {
		t.Fatal(img.Bounds())
	}
	if _, _, reused, _, err := prepareArtwork(root, hdRequest{}, func(message string) {
		t.Fatalf("unexpected work after a valid cache: %q", message)
	}); err != nil || !reused {
		t.Fatalf("expected automatic reuse: reused=%v, err=%v", reused, err)
	}
	if err = os.Remove(smoothRasterName(picture)); err != nil {
		t.Fatal(err)
	}
	if _, count, reused, _, err := prepareArtwork(root, request, func(string) {}); err != nil || reused || count != 2 {
		t.Fatalf("expected Smooth layer repair: count=%d, reused=%v, err=%v", count, reused, err)
	}
	if err = os.Remove(picture); err != nil {
		t.Fatal(err)
	}
	if _, count, reused, _, err := prepareArtwork(root, request, func(string) {}); err != nil || reused || count != 2 {
		t.Fatalf("expected repair: count=%d, reused=%v, err=%v", count, reused, err)
	}
}

func TestPreparedIndexedSHP(t *testing.T) {
	out := bakeGameSHP(minimalSHP(), 1)
	if len(out) != 32 || string(out[:4]) != "R2E2" ||
		binary.LittleEndian.Uint32(out[4:]) != 1 || shpWord(out[20:]) != 2 || shpWord(out[22:]) != 2 {
		t.Fatalf("invalid prepared frame: %v", out)
	}
	if offset, count := binary.LittleEndian.Uint32(out[8:]), binary.LittleEndian.Uint32(out[12:]); offset != 24 || count != 1 || binary.LittleEndian.Uint32(out[16:]) != 0 {
		t.Fatalf("incorrect prepared frame location: %d (%d pixels)", offset, count)
	}
	if edge := binary.LittleEndian.Uint32(out[24:]); edge != 1<<31|1<<16|1 {
		t.Fatalf("expected the bottom-right silhouette corner, got %08x", edge)
	}
	for i, pixel := range out[28:32] {
		if pixel != 6 {
			t.Fatalf("subpixel %d lost its original palette index: %d", i, pixel)
		}
	}
}

func TestSpriteRecordsGroupColorChangesFirst(t *testing.T) {
	original := []byte{4, 4, 4, 4, 4, 4}
	scaled := scaleIndexedFrame(original, 3, 2)
	scaled[4] = 5
	out, colorCount := appendPreparedEdges(nil, original, scaled, 3, 2)
	if colorCount != 1 || len(out) != 4*8 {
		t.Fatalf("got %d color records of %d total", colorCount, len(out)/8)
	}
	first, second := binary.LittleEndian.Uint32(out), binary.LittleEndian.Uint32(out[8:])
	if first != 2<<28|2 || second != 1<<28 || out[4] != 5 {
		t.Fatalf("invalid record order or subpixels: %x", out)
	}
}

func TestSmoothRasterUsesRGB565UnderTransparentSamples(t *testing.T) {
	base := image.NewNRGBA(image.Rect(0, 0, 1, 1))
	base.SetNRGBA(0, 0, color.NRGBA{250, 133, 57, 255})
	hd := image.NewNRGBA(image.Rect(0, 0, 2, 2))
	hd.SetNRGBA(0, 0, color.NRGBA{128, 200, 30, 255})
	hd.SetNRGBA(1, 1, color.NRGBA{228, 90, 60, 255})
	want := color.NRGBA{216, 139, 51, 255}
	if got := smoothRaster(base, hd).NRGBAAt(0, 0); got != want {
		t.Fatalf("smooth result: %v, want %v", got, want)
	}
}

func minimalSHP() []byte {
	out := make([]byte, 36)
	for offset, value := range map[int]uint16{2: 3, 4: 3, 6: 1, 8: 1, 10: 1, 12: 2, 14: 2} {
		binary.LittleEndian.PutUint16(out[offset:], value)
	}
	out[16] = 1
	binary.LittleEndian.PutUint32(out[28:], 32)
	copy(out[32:], []byte{0, 4, 5, 6})
	return out
}

func minimalPCX() []byte {
	out := make([]byte, 128+4+769)
	copy(out, []byte{10, 5, 1, 8})
	out[8], out[10], out[65], out[66] = 1, 1, 1, 2
	copy(out[128:], []byte{0, 1, 1, 0, 12})
	out[136] = 255
	return out
}

func mockMIX(id uint32, payload []byte) []byte {
	out := make([]byte, 18)
	binary.LittleEndian.PutUint16(out, 1)
	binary.LittleEndian.PutUint32(out[2:], uint32(len(payload)))
	binary.LittleEndian.PutUint32(out[6:], id)
	binary.LittleEndian.PutUint32(out[14:], uint32(len(payload)))
	return append(out, payload...)
}

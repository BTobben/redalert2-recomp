package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"image"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strconv"
)

const previewRecipe = "artwork-preview/v2"
const menuPreviewSource = "radar-menu.pcx"
const maxPreviewPNG = 24 << 20 // An opaque 2× menu image fits comfortably.

type previewSpec struct {
	id       string
	template string
	variants []string
}

var artworkPreviews = []previewSpec{
	{"urban-road", "proad03.urb", []string{"source", "reference-2x", "cpu-2x", "learned-2x"}},
	{"dirt-road", "droads01.tem", []string{"source", "reference-2x", "cpu-2x", "learned-2x"}},
	{"menu", "", []string{"source", "cpu-2x", "learned-2x", "edges"}},
}

type previewResult struct {
	ID     string `json:"id"`
	Reused bool   `json:"reused,omitempty"`
	Failed bool   `json:"failed,omitempty"`
}

type previewManifest struct {
	Input string            `json:"input"`
	Files map[string]string `json:"files"`
}

func artworkPreviewDir(root, id string) string {
	return filepath.Join(root, hdCacheDir, "visual-previews", id)
}

func prepareVisualPreview(root string, spec previewSpec) (reused bool, err error) {
	dir := artworkPreviewDir(root, spec.id)
	hash := sha256.New()
	fmt.Fprintln(hash, previewRecipe, spec.id)
	var render func() ([]previewImage, error)
	if spec.template != "" {
		data, palette, err := terrainSource(root, spec.template)
		if err != nil {
			return false, err
		}
		hash.Write(data)
		hash.Write(palette) // The palette always has 256 RGB entries.
		render = func() ([]previewImage, error) {
			atlas, err := flatTerrainAtlas(data, palette)
			if err != nil {
				return nil, err
			}
			return terrainImages(atlas), nil
		}
	} else {
		const name = menuPreviewSource
		files, err := findOriginalArtwork(root, "", name)
		if err != nil {
			return false, err
		}
		data := files[name]
		hash.Write(data)
		render = func() ([]previewImage, error) {
			var header [128]byte
			if len(data) < len(header) {
				return nil, fmt.Errorf("truncated %s", name)
			}
			copy(header[:], data)
			pcx := decodeGamePCX(io.NewSectionReader(bytes.NewReader(data), 0, int64(len(data))), header)
			if pcx == nil || pcx.Bounds().Dx() > 1600 || pcx.Bounds().Dy() > 1200 {
				return nil, fmt.Errorf("unsupported menu image in %s", name)
			}
			return []previewImage{
				{"source", pcx},
				{"cpu-2x", scaleArtwork(pcx, true)},
				{"learned-2x", scaleLearnedArtwork(pcx)},
				{"edges", menuEdgeGuide(pcx)},
			}, nil
		}
	}

	path := filepath.Join(dir, "manifest.json")
	input := fmt.Sprintf("%x", hash.Sum(nil))
	data, _ := os.ReadFile(path)
	var manifest previewManifest
	if json.Unmarshal(data, &manifest) == nil && manifest.Input == input && previewFilesMatch(dir, spec, manifest.Files) {
		return true, nil
	}

	images, err := render()
	if err != nil {
		return false, err
	}
	if err := writePreviewImages(dir, "", images); err != nil {
		return false, err
	}
	manifest = previewManifest{Input: input, Files: make(map[string]string, len(images))}
	for _, file := range images {
		digest, err := previewFileDigest(filepath.Join(dir, file.name+".png"))
		if err != nil {
			return false, err
		}
		manifest.Files[file.name] = digest
	}
	data, err = json.Marshal(manifest)
	if err != nil {
		return false, err
	}
	return false, replaceFile(path, data, 0600)
}

func previewFilesMatch(dir string, spec previewSpec, expected map[string]string) bool {
	if len(expected) != len(spec.variants) {
		return false
	}
	for _, name := range spec.variants {
		digest, err := previewFileDigest(filepath.Join(dir, name+".png"))
		if err != nil || digest != expected[name] {
			return false
		}
	}
	return true
}

func previewFileDigest(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	hash := sha256.New()
	size, err := io.Copy(hash, io.LimitReader(f, maxPreviewPNG+1))
	if err != nil {
		return "", err
	}
	if size == 0 || size > maxPreviewPNG {
		return "", fmt.Errorf("invalid preview file size")
	}
	return fmt.Sprintf("%x", hash.Sum(nil)), nil
}

// A luminance Sobel map gives local image editors an edge guide at the
// source resolution, including the original logo and layout.
func menuEdgeGuide(src image.Image) *image.Gray {
	r := src.Bounds()
	out := image.NewGray(image.Rect(0, 0, r.Dx(), r.Dy()))
	gray := make([]int, len(out.Pix))
	for y := range r.Dy() {
		for x := range r.Dx() {
			red, green, blue, _ := src.At(r.Min.X+x, r.Min.Y+y).RGBA()
			gray[y*out.Stride+x] = int((77*red + 150*green + 29*blue) >> 16)
		}
	}
	for y := 1; y < r.Dy()-1; y++ {
		for x := 1; x < r.Dx()-1; x++ {
			p, s := y*out.Stride+x, out.Stride
			gx := gray[p-s+1] + 2*gray[p+1] + gray[p+s+1] - gray[p-s-1] - 2*gray[p-1] - gray[p+s-1]
			gy := gray[p+s-1] + 2*gray[p+s] + gray[p+s+1] - gray[p-s-1] - 2*gray[p-s] - gray[p-s+1]
			out.Pix[p] = uint8(min(255, max(0, (max(gx, -gx)+max(gy, -gy))/3-12)))
		}
	}
	return out
}

func (a *installer) prepareVisualPreviews(root string, q hdRequest, progress func(string)) {
	var results []previewResult
	for _, spec := range artworkPreviews {
		if (spec.template != "" && !q.HDTerrain) || (spec.template == "" && !q.HDMenu) {
			continue
		}
		progress("Beeldproef voorbereiden")
		reused, err := prepareVisualPreview(root, spec)
		results = append(results, previewResult{ID: spec.id, Reused: reused, Failed: err != nil})
		if err != nil {
			a.record(fmt.Sprintf("%s: %v", spec.id, err))
		}
	}
	a.mu.Lock()
	a.state.VisualPreviews = results
	a.mu.Unlock()
}

func (a *installer) serveVisualPreview(w http.ResponseWriter, r *http.Request) {
	id, variant := r.URL.Query().Get("set"), r.URL.Query().Get("image")
	a.mu.Lock()
	root := a.state.Target
	available := a.state.Status == "done" && r.URL.Query().Get("job") == strconv.FormatInt(a.state.StartedAt, 10) &&
		slices.ContainsFunc(a.state.VisualPreviews, func(p previewResult) bool {
			return p.ID == id && !p.Failed
		})
	a.mu.Unlock()
	for _, spec := range artworkPreviews {
		if !available || id != spec.id || !slices.Contains(spec.variants, variant) {
			continue
		}
		f, err := os.Open(filepath.Join(artworkPreviewDir(root, spec.id), variant+".png"))
		if err != nil {
			break
		}
		defer f.Close()
		if info, err := f.Stat(); err == nil && info.Mode().IsRegular() && info.Size() <= maxPreviewPNG {
			w.Header().Set("Content-Type", "image/png")
			http.ServeContent(w, r, variant+".png", info.ModTime(), f)
			return
		}
		break
	}
	http.NotFound(w, r)
}

package main

import (
	"archive/zip"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/draw"
	"image/png"
	"io"
	"io/fs"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"sort"
	"strings"
	"time"
)

const (
	hdScale         = 2
	hdModel         = "realesr-animevideov3"
	hdVersion       = "v0.2.5.0"
	hdCacheDir      = "hd-textures"
	hdGPURecipe     = hdVersion + "/" + hdModel + "/2x/isolated-source-alpha/v2"
	hdBlendRecipe   = hdGPURecipe + "/source-blend50/v1"
	hdArchiveMax    = 64 << 20
	hdCPURecipe     = "scale2x/v1/source-alpha"
	hdGameRecipe    = "edge2x/v1/source-alpha"
	hdLearnedRecipe = "learned-edge2x/v1/source-alpha"
)

type hdAsset struct {
	Name         string `json:"name"`
	Image        string `json:"image"`
	Width        int    `json:"logicalWidth"`
	Height       int    `json:"logicalHeight"`
	SourceSample uint64 `json:"sourceSample,omitempty"`
}

type hdManifest struct {
	Indexed       []hdIndexedAsset `json:"indexed,omitempty"`
	Version       int              `json:"version"`
	Scale         int              `json:"scale"`
	Model         string           `json:"model"`
	Assets        []hdAsset        `json:"assets"`
	SourceID      string           `json:"sourceId,omitempty"`
	IndexedRecipe string           `json:"indexedRecipe,omitempty"`
	RasterRecipe  string           `json:"rasterRecipe,omitempty"`
	GPUFallbacks  int              `json:"gpuFallbacks,omitempty"`
}

type hdRequest struct {
	HDSource  string `json:"hdSource"`
	HDMethod  string `json:"hdMethod"`
	HDTerrain bool   `json:"hdTerrain"`
	HDMenu    bool   `json:"hdMenu"`
}

func (q hdRequest) checked() (hdRequest, error) {
	switch q.HDMethod {
	case "off":
		q.HDSource = ""
		return q, nil
	case "", "auto", "cpu", "learned", "vulkan":
	default:
		return hdRequest{}, errors.New("Kies een geldige methode voor het HD-artwork.")
	}
	source, err := hdSourceDir(q.HDSource)
	q.HDSource = source
	return q, err
}

func hdSourceDir(path string) (string, error) {
	if strings.TrimSpace(path) == "" {
		return "", nil
	}
	if !filepath.IsAbs(path) {
		return "", errors.New("Kies het volledige pad naar je PNG-map.")
	}
	real, err := filepath.EvalSymlinks(path)
	if err != nil {
		return "", errors.New("De PNG-map kon niet worden geopend.")
	}
	info, err := os.Stat(real)
	if err != nil || !info.IsDir() {
		return "", errors.New("Kies een map met eigen PNG-bestanden.")
	}
	return real, nil
}

func pngSize(path string) (image.Config, error) {
	f, err := os.Open(path)
	if err != nil {
		return image.Config{}, err
	}
	defer f.Close()
	return png.DecodeConfig(f)
}

func verifiedArchive(path, digest string) ([]byte, bool) {
	info, err := os.Stat(path)
	if err != nil || info.Size() > hdArchiveMax {
		return nil, false
	}
	data, err := os.ReadFile(path)
	return data, err == nil && fmt.Sprintf("%x", sha256.Sum256(data)) == digest
}

func hdEngine(ctx context.Context, cache, stage string) (string, error) {
	platform, digest, exe := "", "", "realesrgan-ncnn-vulkan"
	switch runtime.GOOS {
	case "linux":
		platform, digest = "ubuntu", "e5aa6eb131234b87c0c51f82b89390f5e3e642b7b70f2b9bbe95b6a285a40c96"
	case "windows":
		platform, digest = "windows", "abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d"
		exe += ".exe"
	}
	if platform == "" || runtime.GOARCH != "amd64" {
		return "", errors.New("Deze Real-ESRGAN-build vereist 64-bits Linux of Windows op x86.")
	}
	release := "realesrgan-ncnn-vulkan-20220424-" + platform
	archive := filepath.Join(cache, release+".zip")
	data, ok := verifiedArchive(archive, digest)
	if !ok {
		url := "https://github.com/xinntao/Real-ESRGAN/releases/download/" + hdVersion + "/" + release + ".zip"
		req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
		if err != nil {
			return "", err
		}
		resp, err := (&http.Client{Timeout: 2 * time.Minute}).Do(req)
		if err != nil {
			return "", fmt.Errorf("Real-ESRGAN downloaden: %w", err)
		}
		defer resp.Body.Close()
		if resp.StatusCode != http.StatusOK {
			return "", fmt.Errorf("Real-ESRGAN downloaden: HTTP %d", resp.StatusCode)
		}
		data, err = io.ReadAll(io.LimitReader(resp.Body, hdArchiveMax+1))
		if err != nil {
			return "", err
		}
		if len(data) > hdArchiveMax || fmt.Sprintf("%x", sha256.Sum256(data)) != digest {
			return "", errors.New("De download van Real-ESRGAN wijkt af van de verwachte versie.")
		}
		if err := replaceFile(archive, data, 0600); err != nil {
			return "", err
		}
	}
	reader, err := zip.NewReader(bytes.NewReader(data), int64(len(data)))
	if err != nil {
		return "", err
	}
	files := []string{exe, "models/" + hdModel + "-x2.bin", "models/" + hdModel + "-x2.param"}
	if platform == "windows" {
		files = append(files, "vcomp140.dll")
	}
	if err := os.Mkdir(filepath.Join(stage, "models"), 0700); err != nil {
		return "", err
	}
	for _, name := range files {
		content, err := fs.ReadFile(reader, name)
		if err != nil {
			return "", err
		}
		if err := os.WriteFile(filepath.Join(stage, filepath.FromSlash(name)), content, 0700); err != nil {
			return "", err
		}
	}
	return filepath.Join(stage, exe), nil
}

func validateGPUArtwork(input, output string, blend bool) error {
	file, err := os.Open(input)
	if err != nil {
		return err
	}
	src, err := png.Decode(file)
	file.Close()
	if err != nil {
		return err
	}
	file, err = os.Open(output)
	if err != nil {
		return err
	}
	upscaled, err := png.Decode(file)
	file.Close()
	if err != nil {
		return err
	}
	if !artworkMatchesSource(src, upscaled) {
		return errors.New("GPU-uitvoer wijkt sterk af van de originele afbeelding")
	}
	if !blend && artworkOpaque(src) {
		return nil
	}
	bounds := upscaled.Bounds()
	dst := image.NewNRGBA(bounds)
	sourceOrigin := src.Bounds().Min
	for y := 0; y < bounds.Dy(); y++ {
		for x := 0; x < bounds.Dx(); x++ {
			_, _, _, alpha := src.At(sourceOrigin.X+x/hdScale, sourceOrigin.Y+y/hdScale).RGBA()
			c := color.NRGBAModel.Convert(upscaled.At(bounds.Min.X+x, bounds.Min.Y+y)).(color.NRGBA)
			c.A = uint8(alpha >> 8)
			if blend {
				c = blendRasterPixel(src, x, y, c)
			}
			dst.SetNRGBA(bounds.Min.X+x, bounds.Min.Y+y, c)
		}
	}
	var encoded bytes.Buffer
	if err := png.Encode(&encoded, dst); err != nil {
		return err
	}
	return replaceFile(output, encoded.Bytes(), 0600)
}

func artworkOpaque(src image.Image) bool {
	opaque, ok := src.(interface{ Opaque() bool })
	return ok && opaque.Opaque()
}

// Preserve the source's texture and colour while retaining half the model's
// new edge detail. The 3:1 weights sample at quarter-pixel offsets.
func blendRasterPixel(src image.Image, x, y int, enhanced color.NRGBA) color.NRGBA {
	r := src.Bounds()
	sx, sy := r.Min.X+x/2, r.Min.Y+y/2
	nx := min(r.Max.X-1, max(r.Min.X, sx+2*(x%2)-1))
	ny := min(r.Max.Y-1, max(r.Min.Y, sy+2*(y%2)-1))
	a := color.NRGBAModel.Convert(src.At(sx, sy)).(color.NRGBA)
	b := color.NRGBAModel.Convert(src.At(nx, sy)).(color.NRGBA)
	c := color.NRGBAModel.Convert(src.At(sx, ny)).(color.NRGBA)
	d := color.NRGBAModel.Convert(src.At(nx, ny)).(color.NRGBA)
	mix := func(a, b, c, d, enhanced uint8) uint8 {
		source := (9*int(a) + 3*int(b) + 3*int(c) + int(d) + 8) / 16
		return uint8((source + int(enhanced) + 1) / 2)
	}
	return color.NRGBA{R: mix(a.R, b.R, c.R, d.R, enhanced.R),
		G: mix(a.G, b.G, c.G, d.G, enhanced.G), B: mix(a.B, b.B, c.B, d.B, enhanced.B), A: enhanced.A}
}

// Correct dimensions alone miss black output and bands of corrupted colors.
// Check a grid of corresponding pixels with room for sharpening and denoising.
func artworkMatchesSource(source, output image.Image) bool {
	src, dst := source.Bounds(), output.Bounds()
	if dst.Dx() != src.Dx()*hdScale || dst.Dy() != src.Dy()*hdScale {
		return false
	}
	rows, columns := min(24, src.Dy()), min(24, src.Dx())
	samples, changed := 0, 0
	for row := range rows {
		y := (2*row + 1) * src.Dy() / (2 * rows)
		for column := range columns {
			x := (2*column + 1) * src.Dx() / (2 * columns)
			original := color.NRGBAModel.Convert(source.At(src.Min.X+x, src.Min.Y+y)).(color.NRGBA)
			if original.A < 128 {
				continue
			}
			var red, green, blue int
			for dy := range hdScale {
				for dx := range hdScale {
					r, g, b, _ := output.At(dst.Min.X+x*hdScale+dx, dst.Min.Y+y*hdScale+dy).RGBA()
					red += int(r >> 8)
					green += int(g >> 8)
					blue += int(b >> 8)
				}
			}
			const n = hdScale * hdScale
			delta := [3]int{int(original.R) - red/n, int(original.G) - green/n, int(original.B) - blue/n}
			if max(delta[0], -delta[0], delta[1], -delta[1], delta[2], -delta[2]) > 48 {
				changed++
			}
			samples++
		}
	}
	return changed*5 <= samples
}

// Scale2x uses the neighbouring pixels to extend edges. Keep each subpixel
// inside the original alpha silhouette so sprite frames retain their shape.
// Reference: https://www.scale2x.it/algorithm
func scale2xArtwork(original image.Image) *image.NRGBA {
	return scaleArtwork(original, false)
}

func scaleArtwork(original image.Image, smoothEdges bool) *image.NRGBA {
	bounds := original.Bounds()
	src, ok := original.(*image.NRGBA)
	if !ok {
		src = image.NewNRGBA(bounds)
		draw.Draw(src, bounds, original, bounds.Min, draw.Src)
	}
	w, h := bounds.Dx(), bounds.Dy()
	out := image.NewNRGBA(image.Rect(0, 0, w*2, h*2))
	for y := bounds.Min.Y; y < bounds.Max.Y; y++ {
		top, bottom := max(bounds.Min.Y, y-1), min(bounds.Max.Y-1, y+1)
		for x := bounds.Min.X; x < bounds.Max.X; x++ {
			center := src.NRGBAAt(x, y)
			north, south := src.NRGBAAt(x, top), src.NRGBAAt(x, bottom)
			west, east := src.NRGBAAt(max(bounds.Min.X, x-1), y), src.NRGBAAt(min(bounds.Max.X-1, x+1), y)
			pixels := [4]color.NRGBA{center, center, center, center}
			if north != south && west != east {
				if north == west && north.A == center.A {
					pixels[0] = north
				}
				if north == east && north.A == center.A {
					pixels[1] = north
				}
				if south == west && south.A == center.A {
					pixels[2] = south
				}
				if south == east && south.A == center.A {
					pixels[3] = south
				}
			}
			if smoothEdges && center.A != 0 && (north != south || west != east) {
				corners := [4][2]color.NRGBA{{north, west}, {north, east}, {south, west}, {south, east}}
				for i, edge := range corners {
					a, b := edge[0], edge[1]
					if a.A != center.A || b.A != center.A {
						continue
					}
					similarity := colorDistance(a, b)
					contrast := min(colorDistance(a, center), colorDistance(b, center))
					if contrast >= 24 && similarity*3 < contrast {
						// Blend only a confirmed corner. This leaves shallow
						// gradients and transparent borders at their source values.
						pixels[i] = color.NRGBA{
							R: uint8((2*int(center.R) + int(a.R) + int(b.R) + 2) / 4),
							G: uint8((2*int(center.G) + int(a.G) + int(b.G) + 2) / 4),
							B: uint8((2*int(center.B) + int(a.B) + int(b.B) + 2) / 4),
							A: center.A,
						}
					}
				}
			}
			for i, pixel := range pixels {
				out.SetNRGBA((x-bounds.Min.X)*2+i%2, (y-bounds.Min.Y)*2+i/2, pixel)
			}
		}
	}
	return out
}

func colorDistance(a, b color.NRGBA) int {
	abs := func(v int) int { return max(v, -v) }
	return abs(int(a.R)-int(b.R)) + 2*abs(int(a.G)-int(b.G)) + abs(int(a.B)-int(b.B))
}

func renderHDWithCPU(data []byte, output string, smoothEdges, learned bool) error {
	src, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return err
	}
	f, err := os.Create(output)
	if err != nil {
		return err
	}
	encoder := png.Encoder{CompressionLevel: png.BestSpeed}
	if learned {
		err = encoder.Encode(f, scaleLearnedArtwork(src))
	} else {
		err = encoder.Encode(f, scaleArtwork(src, smoothEdges))
	}
	return errors.Join(err, f.Close())
}

type hdVulkanError struct{ error }

func renderHDWithVulkan(cache, stage, in, out string, pending map[string]hdAsset, blend bool, progress func(string)) (int, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Hour)
	defer cancel()
	progress("Real-ESRGAN voorbereiden")
	engine, err := hdEngine(ctx, cache, stage)
	if err != nil {
		return 0, hdVulkanError{err}
	}
	keys := make([]string, 0, len(pending))
	for key := range pending {
		keys = append(keys, key)
	}
	sort.Strings(keys)
	fallbacks, failures := 0, 0
	for i, key := range keys {
		input, output := filepath.Join(in, key), filepath.Join(out, key)
		if i%4 == 0 {
			progress(fmt.Sprintf("HD-afbeeldingen maken (%d/%d)", i+1, len(keys)))
		}
		if failures < 3 && ctx.Err() == nil {
			if err := renderVulkanAsset(ctx, engine, stage, input, output, blend); err == nil {
				failures = 0
				continue
			} else {
				progress(fmt.Sprintf("%s: %v", pending[key].Name, err))
			}
			failures++
		}
		fallbacks++
		data, err := os.ReadFile(input)
		if err != nil {
			return 0, err
		}
		if err := renderHDWithCPU(data, output, blend, false); err != nil {
			return 0, fmt.Errorf("%s: %w", pending[key].Name, err)
		}
	}
	if fallbacks > 0 {
		progress(fmt.Sprintf("HD-afbeeldingen op de CPU hersteld (%d)", fallbacks))
	}
	return fallbacks, nil
}

func renderVulkanAsset(ctx context.Context, engine, stage, input, output string, blend bool) error {
	ctx, cancel := context.WithTimeout(ctx, 90*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, engine, "-i", input, "-o", output, "-n", hdModel, "-s", "2",
		"-t", "64", "-j", "1:1:1", "-f", "png")
	cmd.Dir = stage
	configureHDEngine(cmd)
	stderr := new(bytes.Buffer)
	cmd.Stderr = stderr
	if err := cmd.Run(); err != nil {
		return fmt.Errorf("Real-ESRGAN: %w (%s)", err, strings.TrimSpace(stderr.String()))
	}
	// The engine can exit successfully after an asynchronous Vulkan error.
	if strings.Contains(stderr.String(), "failed") {
		return errors.New("Real-ESRGAN meldde een Vulkan-fout")
	}
	return validateGPUArtwork(input, output, blend)
}

func generateArtworkPack(cache string, q hdRequest, sourceID string, indexed []hdIndexedAsset, progress func(string)) (int, int, error) {
	source := q.HDSource
	if relative, err := filepath.Rel(cache, source); err == nil &&
		(relative == "." || (relative != ".." && !strings.HasPrefix(relative, ".."+string(filepath.Separator)))) {
		return 0, 0, errors.New("Kies je bronmap met PNG’s buiten de map hd-textures.")
	}
	objects := filepath.Join(cache, "images")
	if err := os.MkdirAll(objects, 0700); err != nil {
		return 0, 0, err
	}
	stage, err := os.MkdirTemp(cache, ".prepare-*")
	if err != nil {
		return 0, 0, err
	}
	defer os.RemoveAll(stage)
	in, out := filepath.Join(stage, "in"), filepath.Join(stage, "out")
	if err := os.Mkdir(out, 0700); err != nil {
		return 0, 0, err
	}
	model, cpuRecipe := "scale2x", hdCPURecipe
	if sourceID != "" {
		model, cpuRecipe = "edge2x", hdGameRecipe
	}
	if q.HDMethod == "learned" {
		model = hdLearnedRecipe
	}
	if q.HDMethod == "vulkan" {
		model = hdModel
		if err := os.Mkdir(in, 0700); err != nil {
			return 0, 0, err
		}
	}
	manifest := hdManifest{Version: 1, Scale: hdScale, Model: model, SourceID: sourceID, Indexed: indexed}
	if sourceID != "" {
		manifest.IndexedRecipe = hdIndexedRecipe
		manifest.RasterRecipe = hdRasterRecipe
	}
	pending := make(map[string]hdAsset)
	gpu := make(map[string]hdAsset)
	rasterSources := make(map[string]string)
	err = filepath.WalkDir(source, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if entry.IsDir() && path == cache {
			return filepath.SkipDir
		}
		if !entry.Type().IsRegular() || !strings.EqualFold(filepath.Ext(path), ".png") {
			return nil
		}
		name, err := filepath.Rel(source, path)
		if err != nil {
			return err
		}
		data, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		size, err := png.DecodeConfig(bytes.NewReader(data))
		if err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
		useGPU := q.HDMethod == "vulkan"
		useLearned := q.HDMethod == "learned" && size.Width >= 128 && size.Height >= 96
		recipe := cpuRecipe
		var sample uint64
		if sourceID != "" || useLearned {
			src, err := png.Decode(bytes.NewReader(data))
			if err != nil {
				return fmt.Errorf("%s: %w", name, err)
			}
			if sourceID != "" {
				sample = artworkSample(src)
				// Small UI artwork stays on the indexed or CPU path.
				useGPU = useGPU && size.Width >= 128 && size.Height >= 96 && artworkOpaque(src)
			}
			useLearned = useLearned && artworkOpaque(src)
		}
		if useGPU {
			recipe = hdGPURecipe
			if sourceID != "" {
				recipe = hdBlendRecipe
			}
		} else if useLearned {
			recipe = hdLearnedRecipe
		}
		hasher := sha256.New()
		io.WriteString(hasher, recipe+"\x00")
		hasher.Write(data)
		key := hex.EncodeToString(hasher.Sum(nil)) + ".png"
		asset := hdAsset{Name: filepath.ToSlash(name), Image: "images/" + key, Width: size.Width, Height: size.Height, SourceSample: sample}
		if sourceID != "" {
			rasterSources[key] = path
		}
		manifest.Assets = append(manifest.Assets, asset)
		if _, ok := pending[key]; ok {
			return nil
		}
		cached, err := pngSize(filepath.Join(objects, key))
		if err == nil && cached.Width == size.Width*hdScale && cached.Height == size.Height*hdScale {
			return nil
		}
		pending[key] = asset
		if useGPU {
			gpu[key] = asset
			return os.WriteFile(filepath.Join(in, key), data, 0600)
		}
		if len(pending) == 1 {
			progress("HD-afbeeldingen maken op de CPU")
		}
		if err := renderHDWithCPU(data, filepath.Join(out, key), sourceID != "", useLearned); err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
		return nil
	})
	if err != nil {
		return 0, 0, err
	}
	if len(manifest.Assets)+len(indexed) == 0 {
		return 0, 0, errors.New("De gekozen map bevat geen PNG-bestanden.")
	}
	if len(pending) > 0 {
		if len(gpu) > 0 {
			fallbacks, err := renderHDWithVulkan(cache, stage, in, out, gpu, sourceID != "", progress)
			if err != nil {
				return 0, 0, err
			}
			manifest.GPUFallbacks = fallbacks
		}
		for key := range pending {
			if err := os.Rename(filepath.Join(out, key), filepath.Join(objects, key)); err != nil {
				return 0, 0, err
			}
		}
	}
	if sourceID != "" {
		if err := prepareRasterLayers(objects, rasterSources); err != nil {
			return 0, 0, err
		}
		if err := writeRuntimeArtworkIndex(cache, manifest); err != nil {
			return 0, 0, err
		}
	}
	data, err := json.MarshalIndent(manifest, "", "  ")
	if err != nil {
		return 0, 0, err
	}
	return len(manifest.Assets) + len(indexed), manifest.GPUFallbacks, replaceFile(filepath.Join(cache, "manifest.json"), data, 0600)
}

func prepareHDFromCLI(path, method string) error {
	request, err := (hdRequest{HDMethod: method}).checked()
	if err != nil || request.HDMethod == "off" {
		return err
	}
	root, err := filepath.Abs(path)
	if err != nil {
		return err
	}
	if info, err := os.Stat(filepath.Join(root, "game")); err != nil {
		return err
	} else if !info.IsDir() {
		return errors.New("De lokale map met spelbestanden ontbreekt.")
	}
	release, err := reserveBuild(root)
	if err != nil {
		return err
	}
	defer release()
	output, count, reused, _, err := prepareArtwork(root, request, func(message string) { fmt.Println(message) })
	if err != nil {
		return err
	}
	switch {
	case reused:
		fmt.Printf("Bestaand HD-pakket gebruikt: %s\n", output)
	case output != "":
		fmt.Printf("HD-afbeeldingen beschikbaar (%d): %s\n", count, output)
	default:
		fmt.Println("Geen spelbestanden voor HD-artwork gevonden.")
	}
	return nil
}

func (a *installer) prepareHD(root string, q hdRequest) {
	progress := func(caption string) {
		a.mu.Lock()
		a.state.Caption = caption
		a.state.Step, a.state.Total, a.state.Progress, a.state.BuildTasks = 0, 0, nil, ""
		a.mu.Unlock()
		a.record(caption)
	}
	a.prepareVisualPreviews(root, q, progress)
	if q.HDMethod == "off" {
		return
	}
	output, count, reused, fellBack, err := prepareArtwork(root, q, progress)
	a.mu.Lock()
	defer a.mu.Unlock()
	if err != nil {
		a.state.HDError = err.Error()
		return
	}
	if output == "" {
		return
	}
	a.state.HDFallback = fellBack
	a.state.HDOutput = output
	a.state.HDReused = reused
	if reused {
		a.state.Log = append(a.state.Log, "Bestaand HD-pakket gebruikt")
	} else {
		a.state.Log = append(a.state.Log, fmt.Sprintf("HD-afbeeldingen beschikbaar (%d)", count))
	}
}

func prepareArtwork(root string, q hdRequest, progress func(string)) (output string, count int, reused, fellBack bool, err error) {
	cache := filepath.Join(root, hdCacheDir)
	var sourceID string
	var indexed indexedArtwork
	if q.HDSource == "" {
		input, err := gameArtwork(root)
		if errors.Is(err, os.ErrNotExist) || (err == nil && input.id == "") {
			return "", 0, false, false, nil
		}
		if err != nil {
			return "", 0, false, false, err
		}
		cache, sourceID = gameArtworkCache(root), input.id
		if artworkInstalled(cache, sourceID, q.HDMethod) {
			return cache, 0, true, false, nil
		}
		progress("Afbeeldingen zoeken in de lokale spelbestanden")
		dir, err := os.MkdirTemp("", "recomp-game-artwork-")
		if err != nil {
			return "", 0, false, false, err
		}
		defer os.RemoveAll(dir)
		indexed.cache = cache
		if err := stageGameArtwork(input, dir, &indexed); err != nil {
			return "", 0, false, false, err
		}
		entries, err := os.ReadDir(dir)
		if err != nil {
			return "", 0, false, false, err
		}
		if len(entries)+len(indexed.assets) == 0 {
			return "", 0, false, false, errors.New("Geen ondersteunde afbeeldingen gevonden in de lokale spelbestanden.")
		}
		q.HDSource = dir
		if len(entries) == 0 {
			q.HDMethod = "cpu"
		}
	}
	if q.HDMethod == "" || q.HDMethod == "auto" {
		q.HDMethod = preferredHDMethod()
		if q.HDMethod == "cpu" && sourceID != "" {
			q.HDMethod = "learned"
		}
	}
	var gpuFallbacks int
	count, gpuFallbacks, err = generateArtworkPack(cache, q, sourceID, indexed.assets, progress)
	fellBack = gpuFallbacks > 0
	var gpuErr hdVulkanError
	if errors.As(err, &gpuErr) {
		fellBack = true
		progress(gpuErr.Error())
		progress("Real-ESRGAN niet beschikbaar. Verder met CPU.")
		q.HDMethod = "cpu"
		count, _, err = generateArtworkPack(cache, q, sourceID, indexed.assets, progress)
	}
	return cache, count, false, fellBack, err
}

func (a *installer) startHDAssets(w http.ResponseWriter, r *http.Request) {
	var q artworkRequest
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&q); err != nil {
		reject(w, 400, "De PNG-map kon niet worden gelezen.")
		return
	}
	err := a.startArtwork(q)
	replyAction(w, http.StatusAccepted, a.snapshotState(), err)
}

type artworkRequest struct {
	Path string
	hdRequest
}

func (a *installer) startArtwork(q artworkRequest) error {
	hd, err := q.hdRequest.checked()
	if err != nil {
		return setupError{400, err.Error()}
	}
	if hd.HDMethod == "off" && !hd.HDTerrain && !hd.HDMenu {
		return setupError{400, "Kies HD-artwork of een beeldproef."}
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.closing || a.picking || a.state.Status == "running" {
		return setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	root := a.root
	if q.Path != "" {
		root, err = selectedRoot(q.Path)
		if err != nil {
			return setupError{400, err.Error()}
		}
	}
	if !regularFile(hostPath(root)) {
		return setupError{409, "Rond eerst de installatie af."}
	}
	release, err := reserveBuild(root)
	if err != nil {
		return setupError{409, err.Error()}
	}
	a.state.Target, a.state.Update = root, q.Path != ""
	a.state.HDOnly, a.state.HDOutput, a.state.HDError, a.state.HDFallback, a.state.HDReused = true, "", "", false, false
	a.state.VisualPreviews = nil
	a.state.Log, a.state.Error = []string{}, ""
	a.state.Step, a.state.Total, a.state.Progress, a.state.BuildTasks = 0, 0, nil, ""
	a.state.StartedAt, a.state.Caption = time.Now().Unix(), "HD-artwork voorbereiden"
	if hd.HDMethod == "off" {
		a.state.Caption = "Beeldproef voorbereiden"
	}
	a.state.Status = "running"
	go func() {
		a.prepareHD(root, hd)
		a.mu.Lock()
		defer a.mu.Unlock()
		release()
		a.state.Status, a.state.Ready = "done", a.canPlay()
	}()
	return nil
}

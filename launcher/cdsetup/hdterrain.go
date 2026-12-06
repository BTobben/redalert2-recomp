package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"strings"
)

const (
	tmpWidth         = 60
	tmpHeight        = 30
	tmpHeaderSize    = 52
	tmpPixels        = tmpWidth * tmpHeight / 2
	maxPreviewSource = 2 << 20
)

var terrainTemplate = regexp.MustCompile(`^[a-z0-9_-]{1,14}$`)

var terrainArchives = map[string]string{
	"tem": "temperat.mix", "sno": "snow.mix", "urb": "urban.mix",
	"ubn": "urbann.mix", "des": "desert.mix", "lun": "lunar.mix",
}

// Known nested archives are tried first. Fallback scanning supports loose
// archive layouts while avoiding probes into unrelated movies and sound.
func originalArtworkArchives(theater string) map[uint32]bool {
	archives := map[uint32]bool{0x7b512b17: true} // Contains the menu's radar artwork.
	for _, name := range []string{"local.mix", "cache.mix", "language.mix", "generic.mix",
		"isogen.mix", "isotemp.mix", "isosnow.mix", "isourb.mix", "isoubn.mix", "isodes.mix", "isolun.mix", theater} {
		if name != "" {
			classic, crc := artworkNameIDs(name)
			archives[classic], archives[crc] = true, true
		}
	}
	return archives
}

func previewTerrain(source, output, name string) error {
	name = strings.ToLower(name)
	if source == "" || output == "" {
		return fmt.Errorf("provide a game directory and a terrain output directory")
	}
	data, palette, err := terrainSource(source, name)
	if err != nil {
		return err
	}
	atlas, err := flatTerrainAtlas(data, palette)
	if err != nil {
		return fmt.Errorf("%s: %w", name, err)
	}
	if err := writePreviewImages(output, name+"-", terrainImages(atlas)); err != nil {
		return err
	}
	fmt.Printf("%s: %d × %d → %d × %d, %s\n", name, atlas.Rect.Dx(), atlas.Rect.Dy(),
		2*atlas.Rect.Dx(), 2*atlas.Rect.Dy(), output)
	return nil
}

func terrainSource(source, name string) (data, palette []byte, err error) {
	stem, extension, _ := strings.Cut(name, ".")
	archive, supported := terrainArchives[extension]
	if !supported || !terrainTemplate.MatchString(stem) {
		return nil, nil, fmt.Errorf("choose a template such as proad03.urb")
	}
	paletteName := "iso" + extension + ".pal"
	files, err := findOriginalArtwork(source, archive, name, paletteName)
	if err != nil {
		return nil, nil, err
	}
	return files[name], files[paletteName], nil
}

type previewImage struct {
	name string
	image.Image
}

func terrainImages(atlas *image.NRGBA) []previewImage {
	return []previewImage{
		{"source", atlas},
		{"reference-2x", scaleTerrainAtlas(atlas, false)},
		{"cpu-2x", scaleTerrainAtlas(atlas, true)},
		{"learned-2x", scaleLearnedArtwork(atlas)},
	}
}

func writePreviewImages(output, prefix string, images []previewImage) error {
	if err := os.MkdirAll(output, 0700); err != nil {
		return err
	}
	for _, file := range images {
		var data bytes.Buffer
		if err := png.Encode(&data, file.Image); err != nil {
			return err
		}
		if err := replaceFile(filepath.Join(output, prefix+file.name+".png"), data.Bytes(), 0600); err != nil {
			return err
		}
	}
	return nil
}

func findOriginalArtwork(source, extraArchive string, names ...string) (map[string][]byte, error) {
	ids := make(map[uint32]string, 2*len(names))
	wanted := make(map[string]bool, len(names))
	for _, name := range names {
		classic, crc := artworkNameIDs(name)
		ids[classic], ids[crc] = name, name
		wanted[name] = true
		if name == menuPreviewSource {
			// This is the 632×600 RA2 radar illustration, not Title.PCX,
			// which supplies the empty menu panel in this edition.
			ids[0x9dd7eda5] = name
		}
	}
	nested := originalArtworkArchives(extraArchive)
	for _, dir := range []string{source, filepath.Join(source, "game")} {
		files := make(map[string][]byte, len(names))
		entries, err := os.ReadDir(dir)
		if err != nil {
			if os.IsNotExist(err) {
				continue
			}
			return nil, err
		}
		for _, entry := range entries {
			name := strings.ToLower(entry.Name())
			if !wanted[name] {
				continue
			}
			path := filepath.Join(dir, entry.Name())
			info, err := os.Stat(path)
			if err != nil {
				return nil, err
			}
			if !info.Mode().IsRegular() || info.Size() > maxPreviewSource {
				return nil, fmt.Errorf("invalid artwork file %s", path)
			}
			files[name], err = os.ReadFile(path)
			if err != nil {
				return nil, err
			}
		}
		for _, guess := range []bool{false, true} {
			for _, entry := range entries {
				if len(files) == len(names) {
					return files, nil
				}
				// Theater art can also be present as a standalone MIX on disk.
				switch strings.ToLower(entry.Name()) {
				case "ra2.mix", "language.mix", "cache.mix", "local.mix", extraArchive:
				default:
					continue
				}
				f, err := os.Open(filepath.Join(dir, entry.Name()))
				if err != nil {
					return nil, err
				}
				info, err := f.Stat()
				if err == nil && info.Mode().IsRegular() {
					err = findOriginalArtworkInMIX(io.NewSectionReader(f, 0, info.Size()), ids, files, nested, len(names), 0, guess)
				}
				f.Close()
				if err != nil {
					return nil, err
				}
			}
		}
		if len(files) == len(names) {
			return files, nil
		}
	}
	return nil, fmt.Errorf("could not find the original artwork (%s) in %s or its game archives", strings.Join(names, ", "), source)
}

func findOriginalArtworkInMIX(reader *io.SectionReader, ids map[uint32]string, files map[string][]byte, nested map[uint32]bool, count, depth int, guess bool) error {
	entries, ok := mixIndex(reader)
	if !ok {
		return nil
	}
	for _, entry := range entries {
		if len(files) == count {
			break
		}
		content := io.NewSectionReader(reader, entry.offset, entry.size)
		if name, ok := ids[entry.id]; ok && entry.size <= maxPreviewSource {
			if _, found := files[name]; !found {
				data, err := io.ReadAll(content)
				if err != nil {
					return err
				}
				files[name] = data
			}
		} else if depth < 4 && entry.size >= 256 && (guess || nested[entry.id]) {
			if err := findOriginalArtworkInMIX(content, ids, files, nested, count, depth+1, guess); err != nil {
				return err
			}
		}
	}
	return nil
}

// TMP diamond rows grow from 4 pixels to 60 and narrow again. Coordinates
// in the frame headers locate every diamond in the shared template.
func flatTerrainAtlas(data, palette []byte) (*image.NRGBA, error) {
	if len(palette) != 768 {
		return nil, fmt.Errorf("expected a 256-entry terrain palette")
	}
	var colours [256]color.NRGBA
	for i := range colours {
		r, g, b := palette[i*3], palette[i*3+1], palette[i*3+2]
		if max(r, g, b) > 63 {
			return nil, fmt.Errorf("expected a 6-bit terrain palette")
		}
		colours[i] = color.NRGBA{R: r<<2 | r>>4, G: g<<2 | g>>4, B: b<<2 | b>>4, A: 255}
	}
	if len(data) < 16 {
		return nil, fmt.Errorf("truncated TMP header")
	}
	word := func(b []byte) int { return int(int32(binary.LittleEndian.Uint32(b))) }
	cols, rows := word(data), word(data[4:])
	if cols < 1 || cols > 32 || rows < 1 || rows > 32 || cols*rows > 64 ||
		word(data[8:]) != tmpWidth || word(data[12:]) != tmpHeight || len(data) < 16+4*cols*rows {
		return nil, fmt.Errorf("unsupported TMP dimensions")
	}
	type tile struct {
		point  image.Point
		pixels []byte
	}
	var tiles []tile
	var bounds image.Rectangle
	ends := 16 + 4*cols*rows
	for i := range cols * rows {
		offset := word(data[16+i*4:])
		if offset == 0 {
			continue
		}
		if offset < ends || offset > len(data)-tmpHeaderSize-tmpPixels {
			return nil, fmt.Errorf("invalid TMP cell offset")
		}
		frame := data[offset:]
		if word(frame[36:])&1 != 0 {
			return nil, fmt.Errorf("raised terrain with extra faces is outside this preview")
		}
		x, y := word(frame), word(frame[4:])
		if x < -2048 || x > 2048 || y < -2048 || y > 2048 {
			return nil, fmt.Errorf("invalid TMP cell position")
		}
		tiles = append(tiles, tile{image.Pt(x, y), frame[tmpHeaderSize : tmpHeaderSize+tmpPixels]})
		bounds = bounds.Union(image.Rect(x, y, x+tmpWidth, y+tmpHeight))
	}
	if len(tiles) == 0 || bounds.Dx() > 1024 || bounds.Dy() > 1024 {
		return nil, fmt.Errorf("empty or oversized terrain template")
	}
	atlas := image.NewNRGBA(bounds.Sub(bounds.Min))
	for _, cell := range tiles {
		origin := cell.point.Sub(bounds.Min)
		left, pixels := (tmpWidth-4)/2, cell.pixels
		for row := range tmpHeight - 1 {
			width := tmpWidth - 2*left
			for x, index := range pixels[:width] {
				atlas.SetNRGBA(origin.X+left+x, origin.Y+row, colours[index])
			}
			pixels = pixels[width:]
			if row < tmpHeight/2-1 {
				left -= 2
			} else {
				left += 2
			}
		}
	}
	return atlas, nil
}

// Reconstruct intermediate colors across the assembled template once on the
// CPU. The output keeps the same coverage as nearest-neighbor and preserves
// sharp color transitions within the range of the four adjacent samples.
func scaleTerrainAtlas(src *image.NRGBA, smooth bool) *image.NRGBA {
	bounds := src.Rect
	out := image.NewNRGBA(image.Rect(0, 0, 2*bounds.Dx(), 2*bounds.Dy()))
	for y := range out.Rect.Dy() {
		for x := range out.Rect.Dx() {
			cx, cy := x/2, y/2
			center := src.NRGBAAt(cx, cy)
			if !smooth || center.A == 0 {
				out.SetNRGBA(x, y, center)
				continue
			}
			dx, dy := 2*(x%2)-1, 2*(y%2)-1
			sample := func(x, y int) color.NRGBA {
				p := src.NRGBAAt(x, y)
				if p.A == 0 {
					return center
				}
				return p
			}
			h, v, d := sample(cx+dx, cy), sample(cx, cy+dy), sample(cx+dx, cy+dy)
			// Where the orthogonal samples form a diagonal together, give
			// both more weight so the diagonal carries across this corner.
			centerWeight, sideWeight, diagonalWeight := 13, 1, 1
			contrast := min(colorDistance(center, h), colorDistance(center, v))
			if contrast >= 32 && colorDistance(h, v)*3 < contrast {
				centerWeight, sideWeight, diagonalWeight = 9, 5, 0
			}
			channel := func(c, h, v, d uint8) uint8 {
				total := centerWeight + 2*sideWeight + diagonalWeight
				return uint8((centerWeight*int(c) + sideWeight*(int(h)+int(v)) +
					diagonalWeight*int(d) + total/2) / total)
			}
			out.SetNRGBA(x, y, color.NRGBA{
				R: channel(center.R, h.R, v.R, d.R),
				G: channel(center.G, h.G, v.G, d.G),
				B: channel(center.B, h.B, v.B, d.B), A: center.A,
			})
		}
	}
	return out
}

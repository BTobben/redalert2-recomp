package main

import (
	"crypto/sha256"
	"encoding/binary"
	"fmt"
	"hash/fnv"
	"io"
	"os"
	"path/filepath"
)

type hdIndexedAsset struct {
	Name      string `json:"name"`
	Image     string `json:"image"`
	Bytes     int64  `json:"bytes"`
	SourceKey uint64 `json:"sourceKey"`
}

type indexedArtwork struct {
	cache  string
	assets []hdIndexedAsset
}

const hdIndexedRecipe = "indexed-shp-2x/v4/prepared-edges"

func (pack *indexedArtwork) add(reader *io.SectionReader, name string) (bool, error) {
	var header [8]byte
	if _, err := reader.ReadAt(header[:], 0); err != nil {
		return false, nil
	}
	const limit = 16 << 20
	width, height, count := shpWord(header[2:]), shpWord(header[4:]), shpWord(header[6:])
	if shpWord(header[:]) != 0 || width < 1 || height < 1 || width > 2048 || height > 2048 ||
		count < 1 || count > 4096 || int64(8+24*count) >= reader.Size() || reader.Size() > limit {
		return false, nil
	}
	data, err := io.ReadAll(reader)
	if err != nil {
		return false, err
	}
	hash := sha256.New()
	io.WriteString(hash, hdIndexedRecipe+"\x00")
	hash.Write(data)
	imageName := fmt.Sprintf("indexed/%x.r2e", hash.Sum(nil))
	identity := fnv.New64a()
	identity.Write(data[:8+24*count])
	key := identity.Sum64()
	destination := filepath.Join(pack.cache, filepath.FromSlash(imageName))
	info, err := os.Stat(destination)
	if err == nil && info.Mode().IsRegular() {
		pack.assets = append(pack.assets, hdIndexedAsset{name, imageName, info.Size(), key})
		return true, nil
	}
	scaled := bakeGameSHP(data, count)
	if scaled == nil {
		return false, nil
	}
	if err := os.MkdirAll(filepath.Dir(destination), 0700); err != nil {
		return true, err
	}
	if err := replaceFile(destination, scaled, 0600); err != nil {
		return true, err
	}
	pack.assets = append(pack.assets, hdIndexedAsset{name, imageName, int64(len(scaled)), key})
	return true, nil
}

func shpWord(data []byte) int { return int(binary.LittleEndian.Uint16(data)) }

// R2E2 stores a directory of frame offsets, sizes and counts, followed by
// 8-byte records. The low 28 bits identify an original pixel, the
// top four bits mark its silhouette corners, and the next four bytes hold
// its 2× palette indices. The colour-changing records come first.
// Contour-only pixels are used only when drawing the HD layer above 1×.
func bakeGameSHP(data []byte, count int) []byte {
	headerBytes := 8 + 24*count
	out := make([]byte, 8+16*count)
	copy(out, "R2E2")
	binary.LittleEndian.PutUint32(out[4:], uint32(count))
	sawPixels := false
	for i := range count {
		frame := data[8+24*i : 32+24*i]
		x, y := shpWord(frame), shpWord(frame[2:])
		w, h := shpWord(frame[4:]), shpWord(frame[6:])
		offset := int(binary.LittleEndian.Uint32(frame[20:]))
		if w > 2048 || h > 2048 || offset < 0 || x+w > 4096 || y+h > 4096 ||
			frame[8] > 3 || (offset != 0 && (offset < headerBytes || offset >= len(data))) {
			return nil
		}
		if offset == 0 || w == 0 || h == 0 {
			continue
		}
		pixels, ok := readSHPFrame(data[offset:], w, h, frame[8])
		if !ok {
			return nil
		}
		scaled := scaleIndexedFrame(pixels, w, h)
		at, start := 8+16*i, len(out)
		var colors int
		out, colors = appendPreparedEdges(out, pixels, scaled, w, h)
		if len(out) > 64<<20 {
			return nil
		}
		binary.LittleEndian.PutUint32(out[at:], uint32(start))
		binary.LittleEndian.PutUint32(out[at+4:], uint32((len(out)-start)/8))
		binary.LittleEndian.PutUint32(out[at+8:], uint32(colors))
		binary.LittleEndian.PutUint16(out[at+12:], uint16(w))
		binary.LittleEndian.PutUint16(out[at+14:], uint16(h))
		sawPixels = true
	}
	if !sawPixels {
		return nil
	}
	return out
}

func appendPreparedEdges(out, original, scaled []byte, w, h int) ([]byte, int) {
	start := len(out)
	var cornersOnly []byte
	for y := range h {
		for x := range w {
			base := original[y*w+x]
			if base == 0 {
				continue
			}
			top := y*w*4 + x*2
			subpixels := [4]byte{scaled[top], scaled[top+1], scaled[top+2*w], scaled[top+2*w+1]}
			corners := silhouetteCorners(original, w, h, x, y)
			changed := false
			for _, index := range subpixels {
				changed = changed || index != 0 && index != base
			}
			position := corners<<28 | uint32(y)<<16 | uint32(x)
			if changed {
				out = binary.LittleEndian.AppendUint32(out, position)
				out = append(out, subpixels[:]...)
			} else if corners != 0 {
				cornersOnly = binary.LittleEndian.AppendUint32(cornersOnly, position)
				cornersOnly = append(cornersOnly, subpixels[:]...)
			}
		}
	}
	colors := (len(out) - start) / 8
	return append(out, cornersOnly...), colors
}

func silhouetteCorners(pixels []byte, w, h, x, y int) uint32 {
	if pixels[y*w+x] < 2 {
		return 0
	}
	var mask uint32
	for i, direction := range [4][2]int{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}} {
		dx, dy := direction[0], direction[1]
		if x-dx < 0 || x-dx >= w || y-dy < 0 || y-dy >= h ||
			pixels[y*w+x-dx] < 2 || pixels[(y-dy)*w+x] < 2 {
			continue
		}
		across, down := x+dx >= 0 && x+dx < w, y+dy >= 0 && y+dy < h
		if across && pixels[y*w+x+dx] != 0 || down && pixels[(y+dy)*w+x] != 0 ||
			across && down && pixels[(y+dy)*w+x+dx] != 0 {
			continue
		}
		mask |= 1 << i
	}
	return mask
}

func readSHPFrame(data []byte, width, height int, compression byte) ([]byte, bool) {
	size := width * height
	if compression < 2 {
		if len(data) < size {
			return nil, false
		}
		return data[:size], true
	}
	pixels := make([]byte, size)
	for y := range height {
		if len(data) < 2 {
			return nil, false
		}
		length := shpWord(data)
		if length < 2 || length > len(data) {
			return nil, false
		}
		line, row := data[2:length], pixels[y*width:(y+1)*width]
		data = data[length:]
		if compression == 2 {
			if len(line) != width {
				return nil, false
			}
			copy(row, line)
			continue
		}
		written := 0
		for i := 0; i < len(line); i++ {
			if written >= width {
				return nil, false
			}
			if line[i] != 0 {
				row[written] = line[i]
				written++
				continue
			}
			i++
			if i >= len(line) || line[i] == 0 {
				return nil, false
			}
			written += int(line[i])
		}
		if written > width {
			return nil, false
		}
	}
	return pixels, true
}

func scaleIndexedFrame(source []byte, width, height int) []byte {
	pixels := make([]byte, width*height*4)
	at := func(x, y int) byte {
		return source[min(max(y, 0), height-1)*width+min(max(x, 0), width-1)]
	}
	// Remap indices carry the player's color. Keep their coverage separate
	// from the fixed palette, as well as index zero and the reserved shadow.
	class := func(index byte) byte {
		switch {
		case index < 2:
			return index
		case index >= 16 && index < 32:
			return 2
		default:
			return 3
		}
	}
	corners := [4][2]int{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}
	for y := range height {
		for x := range width {
			center := at(x, y)
			top, left, right, bottom := at(x, y-1), at(x-1, y), at(x+1, y), at(x, y+1)
			output := [4]byte{center, center, center, center}
			kind := class(center)
			if kind >= 2 && top != bottom && left != right {
				for i, edge := range [4][2]byte{{top, left}, {top, right}, {bottom, left}, {bottom, right}} {
					dx, dy := corners[i][0], corners[i][1]
					diagonal := at(x+dx, y+dy)
					a, b := edge[0], edge[1]
					switch {
					case a == b && class(a) == kind:
						output[i] = a
					case b == center && a != center && class(a) == kind &&
						x+2*dx >= 0 && x+2*dx < width && y+dy >= 0 && y+dy < height &&
						diagonal == a && at(x+2*dx, y+dy) == a && at(x+dx, y-dy) == center:
						output[i] = a
					case a == center && b != center && class(b) == kind &&
						y+2*dy >= 0 && y+2*dy < height && x+dx >= 0 && x+dx < width &&
						diagonal == b && at(x+dx, y+2*dy) == b && at(x-dx, y+dy) == center:
						output[i] = b
					}
				}
			}
			destination := y*width*4 + x*2
			copy(pixels[destination:], output[:2])
			copy(pixels[destination+width*2:], output[2:])
		}
	}
	return pixels
}

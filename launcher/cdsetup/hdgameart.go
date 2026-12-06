package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"io"
	"math/big"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"

	"golang.org/x/crypto/blowfish"
)

const gameArtworkRecipe = "ra2-mix-pcx-shp-v4"

var gameArchive = regexp.MustCompile(`^(ra2|language|multi|wdt|expand[0-9]+|ecache[0-9]+)\.mix$`)

type gameArtworkInput struct {
	dir   string
	names []string
	id    string
}

func gameArtwork(root string) (gameArtworkInput, error) {
	input := gameArtworkInput{dir: filepath.Join(root, "game")}
	entries, err := os.ReadDir(input.dir)
	if err != nil {
		return input, err
	}
	hash := sha256.New()
	fmt.Fprintln(hash, gameArtworkRecipe)
	for _, entry := range entries {
		name := strings.ToLower(entry.Name())
		if !gameArchive.MatchString(name) && !strings.HasSuffix(name, ".pcx") && !strings.HasSuffix(name, ".png") && !strings.HasSuffix(name, ".shp") {
			continue
		}
		info, err := os.Stat(filepath.Join(input.dir, entry.Name()))
		if err != nil || !info.Mode().IsRegular() {
			continue
		}
		input.names = append(input.names, entry.Name())
		fmt.Fprintf(hash, "%q:%d:%d\n", entry.Name(), info.Size(), info.ModTime().UnixNano())
	}
	if len(input.names) == 0 {
		return input, nil
	}
	input.id = fmt.Sprintf("%x", hash.Sum(nil))
	return input, nil
}

func gameArtworkCache(root string) string {
	return filepath.Join(root, hdCacheDir, "game-artwork")
}

func artworkInstalled(cache, source, method string) bool {
	if !regularFile(filepath.Join(cache, "runtime.idx")) {
		return false
	}
	data, err := os.ReadFile(filepath.Join(cache, "manifest.json"))
	if err != nil {
		return false
	}
	var manifest hdManifest
	if json.Unmarshal(data, &manifest) != nil || manifest.Version != 1 || manifest.Scale != hdScale ||
		manifest.IndexedRecipe != hdIndexedRecipe || manifest.RasterRecipe != hdRasterRecipe ||
		manifest.SourceID != source || len(manifest.Assets)+len(manifest.Indexed) == 0 {
		return false
	}
	if len(manifest.Assets) == 0 {
		method = "cpu"
	}
	switch method {
	case "cpu":
		if manifest.Model != "edge2x" {
			return false
		}
	case "learned":
		if manifest.Model != hdLearnedRecipe {
			return false
		}
	case "vulkan":
		if manifest.Model != hdModel {
			return false
		}
	default:
		if manifest.Model != "edge2x" && manifest.Model != hdModel && manifest.Model != hdLearnedRecipe {
			return false
		}
	}
	for _, asset := range manifest.Assets {
		imageName := filepath.FromSlash(asset.Image)
		if !strings.HasPrefix(asset.Image, "images/") || !filepath.IsLocal(imageName) {
			return false
		}
		size, err := pngSize(filepath.Join(cache, imageName))
		if err != nil || size.Width != asset.Width*hdScale || size.Height != asset.Height*hdScale {
			return false
		}
		smooth, err := pngSize(filepath.Join(cache, smoothRasterName(imageName)))
		if err != nil || smooth.Width != asset.Width || smooth.Height != asset.Height {
			return false
		}
	}
	for _, asset := range manifest.Indexed {
		name := filepath.FromSlash(asset.Image)
		if !strings.HasPrefix(asset.Image, "indexed/") || !strings.HasSuffix(asset.Image, ".r2e") || !filepath.IsLocal(name) {
			return false
		}
		file, err := os.Stat(filepath.Join(cache, name))
		if err != nil || !file.Mode().IsRegular() || file.Size() != asset.Bytes || asset.Bytes <= 8 {
			return false
		}
	}
	return true
}

func stageGameArtwork(input gameArtworkInput, stage string, indexed *indexedArtwork) error {
	for _, name := range input.names {
		path := filepath.Join(input.dir, name)
		file, err := os.Open(path)
		if err != nil {
			return err
		}
		info, err := file.Stat()
		if err == nil {
			contents := io.NewSectionReader(file, 0, info.Size())
			if gameArchive.MatchString(strings.ToLower(name)) {
				_, err = stageMixArtwork(contents, stage, name, 0, indexed)
			} else if strings.EqualFold(filepath.Ext(name), ".shp") {
				_, err = indexed.add(contents, "loose/"+name)
			} else {
				err = stageArtworkImage(contents, filepath.Join(stage, "loose", name+".png"))
			}
		}
		file.Close()
		if err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
	}
	return nil
}

// MIX offsets are relative to the end of the index. The RA2 variant optionally
// encodes its index, using the public key distributed for this file format.
type mixEntry struct {
	id           uint32
	offset, size int64
}

func mixIndex(r *io.SectionReader) ([]mixEntry, bool) {
	var first [10]byte
	if _, err := r.ReadAt(first[:], 0); err != nil {
		return nil, false
	}
	var start int64
	var checksum int64
	var decode func([]byte)
	if binary.LittleEndian.Uint16(first[:2]) == 0 {
		flags := binary.LittleEndian.Uint16(first[2:4])
		if flags > 3 {
			return nil, false
		}
		start = 4
		if flags&1 != 0 {
			checksum = 20 // SHA-1 trailer
		}
		if flags&2 != 0 {
			const storedKeySize = 80
			var key [storedKeySize]byte
			if _, err := r.ReadAt(key[:], start); err != nil {
				return nil, false
			}
			start += storedKeySize
			fish := mixCipher(key)
			decode = func(b []byte) {
				for i := 0; i < len(b); i += blowfish.BlockSize {
					fish.Decrypt(b[i:i+blowfish.BlockSize], b[i:i+blowfish.BlockSize])
				}
			}
		}
	}

	var header [8]byte
	if _, err := r.ReadAt(header[:], start); err != nil {
		return nil, false
	}
	if decode != nil {
		decode(header[:])
	}
	count := int(binary.LittleEndian.Uint16(header[:2]))
	payload := int64(binary.LittleEndian.Uint32(header[2:6]))
	indexBytes := 6 + 12*count
	if decode != nil {
		indexBytes = (indexBytes + 7) &^ 7
	}
	dataStart := start + int64(indexBytes)
	if count == 0 || dataStart+payload+checksum != r.Size() {
		return nil, false
	}
	index := make([]byte, indexBytes)
	if _, err := r.ReadAt(index, start); err != nil {
		return nil, false
	}
	if decode != nil {
		decode(index)
	}
	entries := make([]mixEntry, 0, count)
	for at := 6; at < 6+12*count; at += 12 {
		id := binary.LittleEndian.Uint32(index[at:])
		offset := int64(binary.LittleEndian.Uint32(index[at+4:]))
		size := int64(binary.LittleEndian.Uint32(index[at+8:]))
		if offset+size > payload {
			return nil, false
		}
		entries = append(entries, mixEntry{id, dataStart + offset, size})
	}
	return entries, true
}

func mixCipher(blocks [80]byte) *blowfish.Cipher {
	const publicDER = "AihRvNoIbTn85FZRYNZRcT+i6KpU+maCsEqr3Q5q+LDB5tH7Tz2qQ38V"
	der, _ := base64.StdEncoding.DecodeString(publicDER)
	modulus := new(big.Int).SetBytes(der[2:])
	var key [78]byte
	for block := range 2 {
		part := blocks[block*40 : (block+1)*40]
		slices.Reverse(part)
		n := new(big.Int).SetBytes(part)
		plain := n.Exp(n, big.NewInt(65537), modulus).Bytes()
		slices.Reverse(plain)
		copy(key[block*39:(block+1)*39], plain)
	}
	cipher, _ := blowfish.NewCipher(key[:56])
	return cipher
}

func stageMixArtwork(reader *io.SectionReader, stage, name string, depth int, indexed *indexedArtwork) (bool, error) {
	entries, ok := mixIndex(reader)
	if !ok {
		return false, nil
	}
	for _, entry := range entries {
		if entry.size < 8 {
			continue
		}
		content := io.NewSectionReader(reader, entry.offset, entry.size)
		entryName := fmt.Sprintf("%08x", entry.id)
		if depth < 4 {
			nested, err := stageMixArtwork(content, stage, filepath.Join(name, entryName), depth+1, indexed)
			if err != nil {
				return true, err
			}
			if nested {
				continue
			}
		}
		isSHP, err := indexed.add(content, filepath.ToSlash(filepath.Join(name, entryName+".shp")))
		if err != nil {
			return true, err
		}
		if isSHP {
			continue
		}
		if err := stageArtworkImage(content, filepath.Join(stage, name, entryName+".png")); err != nil {
			return true, err
		}
	}
	return true, nil
}

func stageArtworkImage(file *io.SectionReader, target string) error {
	const maxImageBytes = 8 << 20
	var signature [128]byte
	if file.Size() < 8 || file.Size() > maxImageBytes {
		return nil
	}
	if _, err := file.ReadAt(signature[:min(128, int(file.Size()))], 0); err != nil {
		return err
	}
	const pngSignature = "\x89PNG\r\n\x1a\n"
	if bytes.HasPrefix(signature[:], []byte(pngSignature)) {
		return writeArtworkPNG(target, file)
	}
	drawn := decodeGamePCX(file, signature)
	if drawn == nil {
		return nil
	}
	data := new(bytes.Buffer)
	encoder := png.Encoder{CompressionLevel: png.BestSpeed}
	if err := encoder.Encode(data, drawn); err != nil {
		return err
	}
	return writeArtworkPNG(target, data)
}

func writeArtworkPNG(target string, data io.Reader) error {
	if err := os.MkdirAll(filepath.Dir(target), 0700); err != nil {
		return err
	}
	out, err := os.Create(target)
	if err != nil {
		return err
	}
	_, err = io.Copy(out, data)
	return errors.Join(err, out.Close())
}

func decodeGamePCX(file *io.SectionReader, header [128]byte) image.Image {
	if header[0] != 10 || header[1] != 5 || header[2] != 1 || header[3] != 8 {
		return nil
	}
	width := 1 + int(binary.LittleEndian.Uint16(header[8:])) - int(binary.LittleEndian.Uint16(header[4:]))
	height := 1 + int(binary.LittleEndian.Uint16(header[10:])) - int(binary.LittleEndian.Uint16(header[6:]))
	stride := int(binary.LittleEndian.Uint16(header[66:]))
	planes := int(header[65])
	if width < 1 || height < 1 || width > 4096 || height > 4096 ||
		stride < width || stride > 4096 || (planes != 1 && planes != 3) {
		return nil
	}
	data, err := io.ReadAll(io.NewSectionReader(file, 128, file.Size()-128))
	if err != nil {
		return nil
	}
	var palette color.Palette
	if planes == 1 {
		if len(data) < 769 || data[len(data)-769] != 12 {
			return nil
		}
		rgb := data[len(data)-768:]
		data = data[:len(data)-769]
		palette = make(color.Palette, 256)
		for i := range palette {
			palette[i] = color.RGBA{R: rgb[3*i], G: rgb[3*i+1], B: rgb[3*i+2], A: 255}
		}
	}
	row := make([]byte, stride*planes)
	var indexed *image.Paletted
	var rgb *image.RGBA
	bounds := image.Rect(0, 0, width, height)
	if planes == 1 {
		indexed = image.NewPaletted(bounds, palette)
	} else {
		rgb = image.NewRGBA(bounds)
	}
	for y := range height {
		for x := 0; x < len(row); {
			if len(data) == 0 {
				return nil
			}
			value, count := data[0], 1
			data = data[1:]
			if value&0xc0 == 0xc0 {
				if len(data) == 0 {
					return nil
				}
				count, value = int(value&0x3f), data[0]
				data = data[1:]
			}
			if count == 0 || count > len(row)-x {
				return nil
			}
			for range count {
				row[x] = value
				x++
			}
		}
		if indexed != nil {
			copy(indexed.Pix[y*width:], row[:width])
		} else {
			for x := range width {
				rgb.SetRGBA(x, y, color.RGBA{R: row[x], G: row[x+stride], B: row[x+2*stride], A: 255})
			}
		}
	}
	if indexed != nil {
		return indexed
	}
	return rgb
}

package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"hash/crc32"
	"image"
	"image/color"
	"image/png"
	"os"
	"path"
	"path/filepath"
	"strconv"
	"strings"
)

// A sample of the original RGB565 pixels disambiguates archive IDs and
// protects the game's loose overrides from a replacement for the stock file.
func artworkSample(source image.Image) uint64 {
	r := source.Bounds()
	size := uint64(r.Dx()) * uint64(r.Dy())
	const samples = 64
	sum := uint64(14695981039346656037)
	for i := uint64(0); i < samples; i++ {
		offset := i * (size - 1) / (samples - 1)
		red, green, blue, _ := source.At(r.Min.X+int(offset%uint64(r.Dx())), r.Min.Y+int(offset/uint64(r.Dx()))).RGBA()
		p := uint16((red>>11)<<11 | (green>>10)<<5 | blue>>11)
		sum = (sum ^ uint64(p)) * 1099511628211
	}
	return sum
}

func artworkNameIDs(name string) (uint32, uint32) {
	data := []byte(strings.ToUpper(name))
	length := len(data)
	pad := (4 - length%4) % 4
	data = append(data, make([]byte, pad)...)
	var classic uint32
	for i := 0; i < len(data); i += 4 {
		classic = (classic<<1 | classic>>31) + binary.LittleEndian.Uint32(data[i:])
	}
	if pad != 0 {
		data[length] = byte(length % 4)
		for p := length + 1; p < len(data); p++ {
			data[p] = data[length&^3]
		}
	}
	return classic, crc32.ChecksumIEEE(data)
}

func writeRuntimeArtworkIndex(cache string, manifest hdManifest) error {
	var index bytes.Buffer
	index.WriteString("R2HD 1\n")
	for _, asset := range manifest.Assets {
		name := strings.TrimSuffix(path.Base(asset.Name), ".png")
		if strings.HasPrefix(asset.Name, "loose/") {
			classic, crc := artworkNameIDs(name)
			for _, id := range []uint32{classic, crc} {
				fmt.Fprintf(&index, "P %08x %016x %d %d %s\n", id, asset.SourceSample, asset.Width, asset.Height, path.Base(asset.Image))
			}
		} else if id, err := strconv.ParseUint(name, 16, 32); err == nil && len(name) == 8 {
			fmt.Fprintf(&index, "P %08x %016x %d %d %s\n", id, asset.SourceSample, asset.Width, asset.Height, path.Base(asset.Image))
		}
	}
	for _, asset := range manifest.Indexed {
		fmt.Fprintf(&index, "S %016x %s\n", asset.SourceKey, path.Base(asset.Image))
	}
	return replaceFile(filepath.Join(cache, "runtime.idx"), index.Bytes(), 0600)
}

const hdRasterRecipe = "pcx-smooth-565/v1"

func smoothRasterName(path string) string {
	return strings.TrimSuffix(path, ".png") + ".smooth.png"
}

func prepareRasterLayers(objects string, sources map[string]string) error {
	for key, path := range sources {
		original, err := pngSize(path)
		if err != nil {
			return err
		}
		output := filepath.Join(objects, smoothRasterName(key))
		if size, err := pngSize(output); err == nil && size.Width == original.Width && size.Height == original.Height {
			continue
		}
		read := func(name string) (image.Image, error) {
			f, err := os.Open(name)
			if err != nil {
				return nil, err
			}
			defer f.Close()
			return png.Decode(f)
		}
		source, err := read(path)
		if err != nil {
			return err
		}
		enhanced, err := read(filepath.Join(objects, key))
		if err != nil {
			return err
		}
		if enhanced.Bounds().Dx() != 2*original.Width || enhanced.Bounds().Dy() != 2*original.Height {
			return fmt.Errorf("invalid enhanced image size: %s", key)
		}
		var encoded bytes.Buffer
		encoder := png.Encoder{CompressionLevel: png.BestSpeed}
		if err := encoder.Encode(&encoded, smoothRaster(source, enhanced)); err != nil {
			return err
		}
		if err := replaceFile(output, encoded.Bytes(), 0600); err != nil {
			return err
		}
	}
	return nil
}

// Match the renderer's RGB565 fallback for transparent upscaled samples.
func smoothRaster(source, enhanced image.Image) *image.NRGBA {
	r, hd := source.Bounds(), enhanced.Bounds()
	out := image.NewNRGBA(image.Rect(0, 0, r.Dx(), r.Dy()))
	for y := range r.Dy() {
		for x := range r.Dx() {
			red, green, blue, _ := source.At(r.Min.X+x, r.Min.Y+y).RGBA()
			red, green, blue = red>>11, green>>10, blue>>11
			base := color.NRGBA{R: uint8(red<<3 | red>>2), G: uint8(green<<2 | green>>4), B: uint8(blue<<3 | blue>>2), A: 255}
			var rSum, gSum, bSum uint16
			for i := range 4 {
				pixel := color.NRGBAModel.Convert(enhanced.At(hd.Min.X+2*x+i%2, hd.Min.Y+2*y+i/2)).(color.NRGBA)
				if pixel.A == 0 {
					pixel = base
				}
				rSum += uint16(pixel.R)
				gSum += uint16(pixel.G)
				bSum += uint16(pixel.B)
			}
			out.SetNRGBA(x, y, color.NRGBA{R: uint8(rSum / 4), G: uint8(gSum / 4), B: uint8(bSum / 4), A: 255})
		}
	}
	return out
}

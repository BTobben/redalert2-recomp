package main

import (
	"image"
	"image/color"
	"image/draw"
)

const artworkWeightUnit = 4096

func artworkFilterBucket(patch *[25]color.NRGBA) int {
	luma := func(i int) int {
		pixel := patch[i]
		return (77*int(pixel.R) + 150*int(pixel.G) + 29*int(pixel.B)) >> 8
	}
	gx := luma(8) + 2*luma(13) + luma(18) - luma(6) - 2*luma(11) - luma(16)
	gy := luma(16) + 2*luma(17) + luma(18) - luma(6) - 2*luma(7) - luma(8)
	x, y := max(gx, -gx), max(gy, -gy)
	strength := x + y
	if strength < 24 {
		return 0
	}
	var angle, band int
	switch {
	case x >= 2*y:
		angle = 0
	case y >= 2*x:
		angle = 1
	case (gx < 0) == (gy < 0):
		angle = 2
	default:
		angle = 3
	}
	switch {
	case strength >= 320:
		band = 3
	case strength >= 144:
		band = 2
	case strength >= 64:
		band = 1
	}
	return 1 + angle*4 + band
}

// The filter predicts four subpixels from a 5×5 neighborhood. It uses the
// source pixel's alpha and clamps RGB to its 3×3 neighborhood to limit halos.
func scaleLearnedArtwork(original image.Image) *image.NRGBA {
	bounds := original.Bounds()
	source, ok := original.(*image.NRGBA)
	if !ok {
		source = image.NewNRGBA(bounds)
		draw.Draw(source, bounds, original, bounds.Min, draw.Src)
	}
	out := image.NewNRGBA(image.Rect(0, 0, bounds.Dx()*2, bounds.Dy()*2))
	for y := bounds.Min.Y; y < bounds.Max.Y; y++ {
		for x := bounds.Min.X; x < bounds.Max.X; x++ {
			center := source.NRGBAAt(x, y)
			if center.A == 0 {
				continue
			}
			var patch [25]color.NRGBA
			low, high := center, center
			for j := range 5 {
				sy := min(bounds.Max.Y-1, max(bounds.Min.Y, y+j-2))
				for i := range 5 {
					sx := min(bounds.Max.X-1, max(bounds.Min.X, x+i-2))
					pixel := source.NRGBAAt(sx, sy)
					if pixel.A != center.A {
						pixel = center
					}
					patch[j*5+i] = pixel
					if i > 0 && i < 4 && j > 0 && j < 4 {
						low.R, low.G, low.B = min(low.R, pixel.R), min(low.G, pixel.G), min(low.B, pixel.B)
						high.R, high.G, high.B = max(high.R, pixel.R), max(high.G, pixel.G), max(high.B, pixel.B)
					}
				}
			}
			weights := &artworkFilterWeights[artworkFilterBucket(&patch)]
			dx, dy := 2*(x-bounds.Min.X), 2*(y-bounds.Min.Y)
			for i, filter := range weights {
				r, g, b := int(center.R)*artworkWeightUnit, int(center.G)*artworkWeightUnit, int(center.B)*artworkWeightUnit
				for p, weight := range filter {
					pixel, w := patch[p], int(weight)
					r += w * (int(pixel.R) - int(center.R))
					g += w * (int(pixel.G) - int(center.G))
					b += w * (int(pixel.B) - int(center.B))
				}
				channel := func(n int, low, high uint8) uint8 {
					n = max(int(low)*artworkWeightUnit, min(int(high)*artworkWeightUnit, n))
					return uint8((n + artworkWeightUnit/2) / artworkWeightUnit)
				}
				out.SetNRGBA(dx+i%2, dy+i/2, color.NRGBA{
					R: channel(r, low.R, high.R), G: channel(g, low.G, high.G), B: channel(b, low.B, high.B), A: center.A,
				})
			}
		}
	}
	return out
}

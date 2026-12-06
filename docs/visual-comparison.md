# Red Alert 2 visual comparison

These screenshots were captured in base Red Alert 2 1.006 running in the Linux Recomp build. Both columns use the same build and Smooth presentation filter. The left column uses the game’s source artwork and standard voxel rendering. The right column enables the locally prepared HD artwork, enhanced text rendering and 3× HD vehicles. The retail Windows launcher rejected the available disc images in the test environment.

## Main menu

The radar menu mirrors the earlier gallery’s title-screen composition. This capture shows the Red Alert 2 title. The earlier image shows Yuri’s Revenge. Both new captures use the same 4:3 presentation.

| Source artwork in Recomp | HD artwork in Recomp |
|---|---|
| ![Red Alert 2 radar menu with source artwork](screenshots/comparison/menu-source-art.webp) | ![Red Alert 2 radar menu with prebuilt HD artwork](screenshots/comparison/menu-hd-art.webp) |

## Allied base on Isle of War

Both captures load the same skirmish save. The camera, 800 × 600 game resolution and 100% battlefield zoom match. The radar and the vehicles can advance between frames. The original gallery also shows an Allied skirmish base, on a different map.

| Source artwork and standard vehicles | HD artwork and 3× HD vehicles |
|---|---|
| ![Allied base on Isle of War using source artwork](screenshots/comparison/isle-of-war-source-art.webp) | ![Same Allied base with prebuilt HD artwork and 3× HD vehicles](screenshots/comparison/isle-of-war-hd-art.webp) |

At 1280 × 720, the same saved base shows more of the coast and surrounding terrain. This capture illustrates the difference in view at a wider resolution.

![The same Allied base in Recomp at 1280 × 720](screenshots/comparison/isle-of-war-widescreen.webp)

## Allied campaign

Both captures show Liberty Island at the start of base Red Alert 2’s first
Allied mission. This revisits the campaign view from the earlier gallery
using the base game’s starting mission.

| Source artwork in Recomp | HD artwork in Recomp |
|---|---|
| ![Liberty Island with source artwork](screenshots/comparison/allied-campaign-source-art.webp) | ![The same opening with locally prepared HD artwork](screenshots/comparison/allied-campaign-hd-art.webp) |

## Local terrain experiment

The installer and updater offer terrain and menu comparisons under
**Advanced settings → Prepare HD artwork → Artwork previews**.
The terrain tool handles flat TMP templates.
It reads the original tile and its theater palette from a local game folder
or from the `game` folder of a Recomp installation. It assembles the
isometric diamonds before filtering, so the filter can see adjacent cells.
The exports are the source, a nearest-neighbor 2× reference and two
CPU-filtered 2× images. They keep the same terrain coverage and need no GPU,
model download or bundled game assets.

```sh
go -C launcher/cdsetup run . -preview-terrain proad03.urb \
  -terrain-source "/path/to/Red Alert 2" -terrain-output "/path/to/preview"
```

In the setup executable, pass the same flags directly. `droads01.tem` is a
temperate example. The exporter reports an error for templates with extra
cliff or bridge faces, which need a separate depth-aware draw pass.

On the urban intersection, the CPU filter retained more asphalt grain than
bilinear scaling. A two-thread FSRCNN test rounded the edges of road markings
slightly further and took about 17–18 ms per template on the test PC, after
warm-up. The complete CPU export took 56–59 ms per template, including opening
the archives and writing three PNGs. The 50% source blend with Real-ESRGAN 2×
produced the most continuous marking edges in the urban sample and also removed
some grain. These measurements cover the offline atlas experiment.
The comparison uses the [FSRCNN checkpoint](https://github.com/Saafke/FSRCNN_Tensorflow)
and [Real-ESRGAN NCNN Vulkan](https://github.com/xinntao/Real-ESRGAN).

### Compact learned filter

The installer can ship a small set of generic filters and apply them to the
player's files. This implementation fits filters for four 2× subpixel
positions based on the orientation and strength of nearby edges. Its 3,400
bytes of fixed-point coefficients come from synthetic lines, curves and
textures. The training inputs are entirely synthetic. [RAISR paper](https://arxiv.org/abs/1606.01299)

On 120 independent synthetic scenes, intensity RMSE was 8.90 for nearest
neighbor, 7.52 for bilinear and 4.72 for the learned filter. On the local
180 × 90 urban intersection it took about 10 ms on one CPU thread, or about
0.4 seconds for the 632 × 600 radar illustration. These timings cover the
filter alone. Actual game-art comparisons remain visual because their
high-resolution originals are unavailable. The filter keeps alpha coverage
and limits each output color to the local input range.

Maintainers can regenerate the Go coefficients with NumPy using
`python tools/train_artwork_filter.py --output launcher/cdsetup/hdlearned_weights.go`.
Update the learned artwork and preview recipe identifiers when retraining
changes the coefficients.

A Linux trace at `0x0052C746` in the Red Alert 2 1.006 tile draw routine
confirmed that the 900 indexed ground pixels match cells in the local MIX
archives. The next renderer experiment should key prepared patches on these
pixels and test camera movement, fog, lighting and object overlap on a loaded
map. Loading these exports remains an open renderer task. The standard setup
and updater prepare the existing raster and SHP layers.

The menu preview exports a local radar illustration and a Sobel edge guide
for an external image editor.

An offline benchmark used the author's ShiftLUT S0 and S1 tables in NumPy.
The published super-resolution setup runs at 4×. The comparison averages
that result down to 2× and restores the original terrain mask. On two
templates the reference-style NumPy implementation took 1.2–2.4 seconds
per image. It retained sharply delineated lines and emphasized asphalt
dithering. This measures the test implementation on this PC. Installer
preparation uses the local CPU filter, which has a smaller runtime and
more restrained output on these samples. [ShiftLUT evaluation and tables](https://github.com/Sailor-t/ShiftLUT)

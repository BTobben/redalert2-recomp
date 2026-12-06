"""Fit the setup's 2× edge filters from procedural high-resolution patches."""

import argparse
from pathlib import Path

import numpy as np
from numpy.lib.stride_tricks import sliding_window_view

WEIGHT_UNIT = 4096
BUCKETS = 17
PHASES = 4
RADIUS = 2
PATCH_SIZE = 25
CENTER = 12


def samples(seed, count):
    """Generate independent scenes and their simulated low-resolution scans."""
    rng = np.random.default_rng(seed)
    size = 40
    yy, xx = np.mgrid[:2 * size, :2 * size] / 2 + 0.25
    for i in range(count):
        image = rng.uniform(24, 232) + (xx - 20) * rng.uniform(-0.9, 0.9)
        image += (yy - 20) * rng.uniform(-0.9, 0.9)
        for layer in range(rng.integers(3, 10)):
            angle = rng.uniform(0, 2 * np.pi)
            dx, dy = xx - rng.uniform(2, 38), yy - rng.uniform(2, 38)
            normal = dx * np.cos(angle) + dy * np.sin(angle)
            tangent = dy * np.cos(angle) - dx * np.sin(angle)
            shape = (i + layer) % 4
            if shape == 0:
                # Large edge with an arbitrary orientation.
                distance = normal
            elif shape == 1:
                # Strokes can be thinner than a source pixel.
                distance = rng.uniform(0.25, 2.4) - np.abs(normal)
                distance = np.minimum(distance, rng.uniform(6, 20) - np.abs(tangent))
            elif shape == 2:
                distance = np.minimum(rng.uniform(3, 14) - np.abs(normal),
                                      rng.uniform(3, 14) - np.abs(tangent))
            else:
                distance = rng.uniform(1, 10) - np.hypot(dx, dy)
            coverage = np.clip(0.5 + distance / rng.uniform(0.35, 0.95), 0, 1)
            color = rng.uniform(5, 250) + normal * rng.uniform(-0.65, 0.65)
            image = image * (1 - coverage) + color * coverage
        image += 4 * np.sin((xx * rng.uniform(0.7, 1.8) + yy * rng.uniform(0.8, 2.0)))
        image += rng.normal(0, 1.4, image.shape)
        high = np.clip(image, 0, 255)
        low = high.reshape(size, 2, size, 2).mean(axis=(1, 3))
        low = np.uint8(np.clip(np.rint(low / 4) * 4, 0, 255)).astype(np.int32)
        yield low, high


def buckets(patch):
    """Match the integer Sobel-based classification in hdlearned.go."""
    gx = patch[..., 8] + 2 * patch[..., 13] + patch[..., 18]
    gx -= patch[..., 6] + 2 * patch[..., 11] + patch[..., 16]
    gy = patch[..., 16] + 2 * patch[..., 17] + patch[..., 18]
    gy -= patch[..., 6] + 2 * patch[..., 7] + patch[..., 8]
    x, y = np.abs(gx), np.abs(gy)
    strength = x + y
    angle = np.where(x >= 2*y, 0, np.where(y >= 2*x, 1, np.where((gx < 0) == (gy < 0), 2, 3)))
    band = np.searchsorted([64, 144, 320], strength, side="right")
    return np.where(strength < 24, 0, 1 + angle*4 + band)


def pairs(seed, count):
    for low, high in samples(seed, count):
        n = len(low) - 2*RADIUS
        patches = sliding_window_view(low, (5, 5)).reshape(-1, PATCH_SIZE)
        original = patches[:, CENTER]
        subpixels = high[2*RADIUS:-2*RADIUS, 2*RADIUS:-2*RADIUS]
        subpixels = subpixels.reshape(n, 2, n, 2).transpose(0, 2, 1, 3).reshape(-1, PHASES)
        yield patches, original, subpixels


def train():
    gram = np.zeros((BUCKETS, PATCH_SIZE, PATCH_SIZE))
    right = np.zeros((BUCKETS, PATCH_SIZE, PHASES))
    totals = np.zeros(BUCKETS)
    for patches, original, targets in pairs(90106, 500):
        labels = buckets(patches)
        delta = (patches - original[:, None]).astype(np.float64) / 255
        wanted = (targets - original[:, None]) / 255
        for index in range(BUCKETS):
            mask = labels == index
            rows = delta[mask]
            gram[index] += rows.T @ rows
            right[index] += rows.T @ wanted[mask]
            totals[index] += len(rows)
    filters = np.empty((BUCKETS, PHASES, PATCH_SIZE))
    for index in range(BUCKETS):
        penalty = 0.0007 * totals[index] * np.eye(PATCH_SIZE)
        filters[index] = np.linalg.solve(gram[index] + penalty, right[index]).T
    return np.rint(filters * WEIGHT_UNIT).astype(np.int16)


def measure(filters):
    squared = np.zeros(3)
    observations = 0
    for patches, center, targets in pairs(628517, 120):
        labels = buckets(patches)
        delta = patches - center[:, None]
        total = WEIGHT_UNIT * center[:, None] + np.einsum("ni,nki->nk", delta, filters[labels])
        learned = (total + WEIGHT_UNIT // 2) // WEIGHT_UNIT
        neighbors = patches[:, [6, 7, 8, 11, 12, 13, 16, 17, 18]]
        learned = np.clip(learned, neighbors.min(axis=1)[:, None], neighbors.max(axis=1)[:, None])
        hvd = patches[:, [[11, 7, 6], [13, 7, 8], [11, 17, 16], [13, 17, 18]]]
        bilinear = (9*center[:, None] + hvd @ [3, 3, 1] + 8) // 16
        squared += [np.square(p - targets).sum() for p in (center[:, None], bilinear, learned)]
        observations += targets.size
    for name, error in zip(("Nearest", "Bilinear", "Learned"), squared):
        print(f"{name}: RMSE {np.sqrt(error / observations):.3f} on independent procedural scenes")


def write_go(output, filters):
    rows = ["// Code generated by tools/train_artwork_filter.py; DO NOT EDIT.",
            "", "package main", "", "var artworkFilterWeights = [17][4][25]int16{"]
    for bucket in filters:
        rows.append("\t{")
        for phase in bucket:
            rows.append("\t\t{" + ", ".join(map(str, phase)) + "},")
        rows.append("\t},")
    rows.append("}")
    output.write_text("\n".join(rows) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    filters = train()
    measure(filters.astype(np.int32))
    write_go(args.output, filters)


if __name__ == "__main__":
    main()

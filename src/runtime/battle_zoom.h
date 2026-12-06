/* Shared crop geometry and inverse pointer projection for the desktop presenters. */
#pragma once

typedef struct { int x, y, w, h; } battle_crop;

static inline int battle_clip(int value, int lo, int hi) {
    return value < lo ? lo : value > hi ? hi : value;
}

static inline int battle_map_pixel(int pixel, int from, int to) {
    return (2 * pixel + 1) * to / (2 * from);
}

static inline battle_crop battle_zoom_crop(int world_w, int world_h, int view_w, int view_h,
                                          double percent, double ax, double ay, double fx, double fy) {
    int w = battle_clip((int)(view_w * 100.0 / percent + 0.5), 1, world_w);
    int h = battle_clip((int)(view_h * 100.0 / percent + 0.5), 1, world_h);
    return (battle_crop){battle_clip((int)(ax - fx * w + 0.5), 0, world_w - w),
                         battle_clip((int)(ay - fy * h + 0.5), 0, world_h - h), w, h};
}

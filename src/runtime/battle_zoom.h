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


/* Red Alert 2 1.006 command objects and stable Keyboard.ini names. */
enum {
    ZOOM_COMMAND_VECTOR = 0x00832358, ZOOM_COMMAND_ADD = 0x0051E360,
    ZOOM_KEY_MAP = 0x00832380, ZOOM_KEY_ADD = 0x0051E3B0,
    ZOOM_INTERFACE_VTABLE = 0x007A3D0C,
    ZOOM_COMMAND_SLOTS = 9, ZOOM_COMMAND_NAME = 1, ZOOM_COMMAND_TITLE = 2,
    ZOOM_COMMAND_DESCRIPTION = 4, ZOOM_COMMAND_EXECUTE = 8,
    ZOOM_DEFAULT_IN = 0xBB, ZOOM_DEFAULT_OUT = 0xBD,
};
#define ZOOM_IN_NAME "RecompZoomIn"
#define ZOOM_OUT_NAME "RecompZoomOut"
#define ZOOM_IN_TITLE "Zoom In"
#define ZOOM_OUT_TITLE "Zoom Out"
#define ZOOM_IN_DESCRIPTION "Zoom in on the battlefield at the mouse pointer."
#define ZOOM_OUT_DESCRIPTION "Zoom out of the battlefield at the mouse pointer."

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

enum { BATTLE_SIDEBAR_W = 168, BATTLE_BAR_H = 32, BATTLE_RADAR_H = 158, BATTLE_AUTO_UI_HEIGHT = 1080 };

typedef struct { int height; const char *label; } battle_ui_option;
static const battle_ui_option battle_ui_options[] = {
    {0, "UI Scale: Auto"}, {-1, "UI Scale: Native"}, {1440, "UI Scale: 1440p"},
    {1080, "UI Scale: 1080p"}, {900, "UI Scale: 900p"}, {720, "UI Scale: 720p"},
};
enum { RA2_UI_SCALE_CHOICES = sizeof battle_ui_options / sizeof battle_ui_options[0] };

static inline int battle_ui_option_index(int reference) {
    for (int i = 0; i < RA2_UI_SCALE_CHOICES; ++i)
        if (battle_ui_options[i].height == reference) return i;
    return -1;
}

static inline int battle_ui_height(int height, int reference) {
    if (reference < 0) return height;
    int desired = reference ? reference : BATTLE_AUTO_UI_HEIGHT;
    return desired < height ? desired : height;
}

typedef struct {
    battle_crop world, view;
    int sidebar_h, bar_source_w, bar_cap_w;
} battle_hud;

/* Original game pixels, output pixels after enlarging the HUD, and the
 * source strip for the command bar. The cap at its right follows the edge. */
static inline battle_hud battle_hud_layout(int w, int h, int logical_h) {
    int sidebar_w = (BATTLE_SIDEBAR_W * h + logical_h / 2) / logical_h;
    int bar_h = (BATTLE_BAR_H * h + logical_h / 2) / logical_h;
    if (w - sidebar_w <= BATTLE_BAR_H || h <= bar_h) {
        logical_h = h;
        sidebar_w = BATTLE_SIDEBAR_W;
        bar_h = BATTLE_BAR_H;
    }
    battle_crop world = {0, 0, w - BATTLE_SIDEBAR_W, h - BATTLE_BAR_H};
    battle_crop view = {0, 0, w - sidebar_w, h - bar_h};
    int strip = battle_clip(view.w * BATTLE_BAR_H / bar_h, BATTLE_BAR_H + 1, world.w);
    int cap = battle_clip(view.w * BATTLE_BAR_H / strip, 1, view.w - 1);
    return (battle_hud){world, view, logical_h, strip, cap};
}

static inline void battle_hud_to_game(battle_hud hud, battle_crop crop, int *x, int *y) {
    int view_w = hud.view.w, view_h = hud.view.h;
    if (*x >= view_w) {
        *x = hud.world.w + battle_map_pixel(*x - view_w, BATTLE_SIDEBAR_W + hud.world.w - view_w, BATTLE_SIDEBAR_W);
        *y = battle_map_pixel(*y, hud.world.h + BATTLE_BAR_H, hud.sidebar_h);
    } else if (*y >= view_h) {
        int end = view_w - hud.bar_cap_w;
        if (*x < end) *x = battle_map_pixel(*x, end, hud.bar_source_w - BATTLE_BAR_H);
        else *x = hud.world.w - BATTLE_BAR_H + battle_map_pixel(*x - end, hud.bar_cap_w, BATTLE_BAR_H);
        *y = hud.world.h + battle_map_pixel(*y - view_h, hud.world.h + BATTLE_BAR_H - view_h, BATTLE_BAR_H);
    } else {
        *x = crop.x + battle_map_pixel(*x, view_w, crop.w);
        *y = crop.y + battle_map_pixel(*y, view_h, crop.h);
    }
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

/* The F10 menu's game resolutions, for both hosts (present.c, src/linux/menu.c).
 *
 * The game's own resolution: the INI's [Video] for the next start, and the
 * options in memory (GameOptionsClass, the fields its "Resolution = %d X %d"
 * log line prints) so the next game opens at it and the game's own save on
 * exit does not put the old one back. The memory is only written while it
 * holds a plausible resolution. Needs recomp_target.h first. */
#pragma once
#include <stdio.h>
#include <string.h>

#ifdef RA2_TARGET_GAMEMD
#define RA2_OPT_W_VA (0x00A8EB60u + 0x24)
#else
#define RA2_OPT_W_VA (0x00A40B18u + 0x20)   /* Red Alert 2 */
#endif
#define RA2_OPT_H_VA (RA2_OPT_W_VA + 4)

/* 4:3, 16:9, 16:10, 3:2 and ultrawide presets within the 4096x2160 frame. */
static const int k_res[][2] = { { 800, 600 }, { 1024, 768 }, { 1200, 800 }, { 1280, 720 },
                                { 1280, 800 }, { 1366, 768 }, { 1440, 900 }, { 1440, 960 },
                                { 1600, 900 }, { 1620, 1080 }, { 1680, 1050 }, { 1720, 720 },
                                { 1920, 1080 }, { 1920, 1200 }, { 1920, 1280 }, { 2256, 1504 },
                                { 2560, 1080 }, { 2560, 1440 }, { 2560, 1600 }, { 2736, 1824 },
                                { 3440, 1440 }, { 3840, 1600 }, { 3840, 2160 } };
/* The battlefield uses the engine's own logical viewport. Its input, radar,
 * scrolling and HUD therefore all follow the same scale. Retain the aspect
 * ratio and at least the original 640x480 battlefield when the base mode permits. */
static inline unsigned battlefield_size(unsigned w, unsigned h, unsigned percent) {
    if (w < 640 || h < 480 || w > 4096 || h > 2160 || percent <= 100)
        return w << 16 | h;
    unsigned height = (h * 100 + percent / 2) / percent;
    unsigned min_h = (640 * h + w - 1) / w;
    if (height < min_h) height = min_h;
    if (height < 480) height = 480;
    unsigned width = (w * height / h) & ~1u;
    return width << 16 | (height & ~1u);
}
#define NRES ((int)(sizeof k_res / sizeof k_res[0]))

enum { RES_CURRENT, RES_AUTOMATIC, RES_NATIVE, RES_SUPERSAMPLE, RES_PRESET_START };

static inline int display_resolution_index(int w, int h, int mode) {
    if (mode) return mode;
    for (int i = 0; i < NRES; ++i)
        if (w == k_res[i][0] && h == k_res[i][1]) return i + RES_PRESET_START;
    return RES_CURRENT;
}

/* The maximum surface supported by the desktop presenters. Scale both axes
 * together so the detected monitor's aspect ratio is retained. */
static inline int display_render_size(int dw, int dh, int multiplier, int *w, int *h) {
    if (dw < 640 || dh < 480 || dw > 65535 || dh > 65535) return 0;
    int width = dw * multiplier, height = dh * multiplier;
    if (width > 4096) { height = (int)((long long)height * 4096 / width); width = 4096; }
    if (height > 2160) { width = (int)((long long)width * 2160 / height); height = 2160; }
    if (width < 640 || height < 480) return 0;
    *w = width & ~1;
    *h = height & ~1;
    return 1;
}

static inline int res_plausible(int w, int h) { return w >= 320 && w <= 8192 && h >= 200 && h <= 8192; }

/* Prefer a readable battlefield and leave the final upscale to the presenter.
 * A 1440p or 4K monitor can use a whole 2x upscale. On small-memory or dual-core
 * machines cap the internal height at 720 to limit software rendering cost. */
static inline int recommended_resolution(int dw, int dh, int modest, int *w, int *h) {
    if (dw < 640 || dh < 480 || dw > 65535 || dh > 65535) return 0;
    int height = dh >= 1440 ? dh / 2 : dh > 900 ? dh * 2 / 3 : dh;
    int cap = modest ? 720 : 1080;
    if (height > cap) height = cap;
    int width = (int)((long long)dw * height / dh);
    if (width > 2048) { width = 2048; height = (int)((long long)dh * width / dw); }
    if (width < 640) width = 640;
    if (height < 480) height = 480;
    *w = width - width % 8;
    *h = height - height % 2;
    return 1;
}

/* Keep following the monitor until the game itself saves a different size. */
static inline int resolution_preference(const char *last, int w, int h) {
    if (!last[0]) return ((!w && !h) || (w == 640 && h == 480)) ? RES_AUTOMATIC : RES_CURRENT;
    if (!strcmp(last, "auto")) return RES_AUTOMATIC;
    if (!strcmp(last, "native")) return RES_NATIVE;
    if (!strcmp(last, "supersample")) return RES_SUPERSAMPLE;
    int old_w, old_h, mode = RES_AUTOMATIC;
    if (!strncmp(last, "native:", 7)) { mode = RES_NATIVE; last += 7; }
    else if (!strncmp(last, "supersample:", 12)) { mode = RES_SUPERSAMPLE; last += 12; }
    return sscanf(last, "%dx%d", &old_w, &old_h) == 2 && old_w == w && old_h == h ? mode : RES_CURRENT;
}

static inline void format_resolution_preference(char *out, size_t size, int w, int h, int mode) {
    if (mode == RES_CURRENT) snprintf(out, size, "manual");
    else snprintf(out, size, "%s%dx%d",
                  mode == RES_NATIVE ? "native:" : mode == RES_SUPERSAMPLE ? "supersample:" : "", w, h);
}

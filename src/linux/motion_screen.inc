#include "../runtime/battle_zoom.h"
#include "../runtime/supersampling.h"

/* Included in the Linux copy of screen.c. SDL and the OpenGL context stay
 * on the thread that owns the window. Only one thread runs the guest entry. */
extern int ra2_mach_try_enter(void);

enum { MOTION_HISTORY = 5 };
typedef struct {
    SDL_Texture *scene;
    ra2_motion_field field;
    uint64_t stamp, span;
} motion_endpoint;

static int motion_rate, hd_zoom;
static SDL_atomic_t overlay_drawable;

extern int menu_zoom(void);
extern int menu_samples(void);

typedef struct {
    SDL_Rect world, view, source;
    battle_hud hud;
} zoom_view;

/* The display thread owns the animation, and updates the input snapshot
 * under the guest lock. A crop never changes an emulated display mode. */
static zoom_view zoom_shown, zoom_input;
static int zoom_raw_x, zoom_raw_y, zoom_game_x, zoom_game_y, zoom_pointer_valid;
static SDL_atomic_t zoom_anchor;

static int zoom_inside(SDL_Rect area, int x, int y) {
    return x >= area.x && y >= area.y && x < area.x + area.w && y < area.y + area.h;
}

static SDL_Rect zoom_crop(SDL_Rect world, SDL_Rect view, double percent,
                          double ax, double ay, double fx, double fy) {
    battle_crop crop = battle_zoom_crop(world.w, world.h, view.w, view.h, percent, ax, ay, fx, fy);
    return (SDL_Rect){crop.x, crop.y, crop.w, crop.h};
}

static void zoom_update(int active, int w, int h) {
    static int target, old_w, old_h;
    static double from, percent, ax, ay, fx, fy;
    static uint64_t started;
    zoom_view shown = zoom_shown;
    if (!active || w <= BATTLE_SIDEBAR_W + BATTLE_BAR_H || h <= BATTLE_BAR_H) {
        zoom_shown = (zoom_view){0};
        SDL_AtomicSet(&zoom_anchor,0);
        return;
    }

    battle_hud hud = battle_hud_layout(w, h, ra2_ui_sidebar_layout(h));
    SDL_Rect world = {0, 0, hud.world.w, hud.world.h};
    SDL_Rect view = {0, 0, hud.view.w, hud.view.h};

    uint64_t now = SDL_GetPerformanceCounter();
    int next = menu_zoom();
    if (!target || old_w != w || old_h != h) {
        percent = from = target = next;
        old_w = w; old_h = h;
        started = now;
        fx = fy = 0.5;
        ax = world.w * fx; ay = world.h * fy;
    }
    if (target != next) {
        SDL_Rect previous = SDL_RectEquals(&shown.world,&world) && SDL_RectEquals(&shown.view,&view)
            ? shown.source : zoom_crop(world, view, percent, ax, ay, fx, fy);
        unsigned point = (unsigned)SDL_AtomicSet(&zoom_anchor,0);
        int x = (int)(point >> 16) - 1, y = (int)(point & 65535) - 1;
        if (zoom_inside(view,x,y)) {
            fx = (x + 0.5) / view.w;
            fy = (y + 0.5) / view.h;
        } else fx = fy = 0.5;
        ax = previous.x + fx * previous.w;
        ay = previous.y + fy * previous.h;
        from = percent; target = next; started = now;
        if (getenv("RA2_ZOOM_TRACE"))
            fprintf(stderr, "[zoom] target %d, pointer %d,%d, anchor %.3f,%.3f, view %dx%d\n",
                    target, x, y, ax, ay, view.w, view.h);
    } else {
        double t = (double)(now - started) * (1000.0 / 120) / SDL_GetPerformanceFrequency();
        percent = t >= 1.0 ? target : from + (target - from) * t * t * (3 - 2 * t);
    }
    zoom_shown = (zoom_view){world, view, zoom_crop(world, view, percent, ax, ay, fx, fy), hud};
}

static int zoom_transformed(zoom_view layout) {
    return layout.hud.sidebar_h && (!SDL_RectEquals(&layout.world, &layout.source) ||
                                 !SDL_RectEquals(&layout.world, &layout.view));
}

/* The radar projects the centre of the tactical rectangle in screen pixels.
 * Use the same crop snapshot as clicks, including its cursor-anchored offset. */
void ra2_radar_viewport(int *center_x, int *center_y, int *width, int *height) {
    zoom_view layout = zoom_input;
    if (!zoom_transformed(layout) || !ra2_battle_view_visible()) return;
    SDL_Rect crop = layout.source;
    *center_x += crop.x + crop.w / 2 - *width / 2;
    *center_y += crop.y + crop.h / 2 - *height / 2;
    *width = crop.w;
    *height = crop.h;
}

static void zoom_to_game(int *x, int *y) {
    zoom_raw_x = *x;
    zoom_raw_y = *y;
    zoom_view layout = zoom_input;
    if (zoom_transformed(layout) && ra2_battle_view_visible()) {
        SDL_Rect source = layout.source;
        battle_hud_to_game(layout.hud, (battle_crop){source.x, source.y, source.w, source.h}, x, y);
    }
    zoom_game_x = *x;
    zoom_game_y = *y;
    zoom_pointer_valid = 1;
}

static void zoom_from_game(int *x, int *y) {
    zoom_view layout = zoom_input;
    if (!zoom_transformed(layout) || !ra2_battle_view_visible()) return;
    SDL_Rect world = layout.world, view = layout.view, source = layout.source;
    if (*x >= world.w) {
        *x = view.w + battle_map_pixel(*x - world.w, 168, world.w + 168 - view.w);
        *y = SDL_clamp(battle_map_pixel(*y, layout.hud.sidebar_h, world.h + 32), 0, world.h + 31);
    } else if (*y >= world.h) {
        int strip = layout.hud.bar_source_w, end = view.w - layout.hud.bar_cap_w;
        *x = *x >= world.w - 32 ? end + battle_map_pixel(*x - world.w + 32, 32, view.w - end)
                               : SDL_clamp(battle_map_pixel(*x, strip - 32, end), 0, end - 1);
        *y = view.h + battle_map_pixel(*y - world.h, 32, world.h + 32 - view.h);
    } else {
        *x = SDL_clamp(battle_map_pixel(*x - source.x, source.w, view.w), 0, view.w - 1);
        *y = SDL_clamp(battle_map_pixel(*y - source.y, source.h, view.h), 0, view.h - 1);
    }
}

static unsigned pointer_anchor(void) {
    if (!zoom_shown.hud.sidebar_h || !g_win || g_released) return 0;
    int x,y;
    if (g_rel) {
        hle_input_position(&x,&y);
        zoom_from_game(&x,&y);
    } else {
        SDL_GetMouseState(&x,&y);
        SDL_Rect picture = to_points(g_dst);
        if (!zoom_inside(picture,x,y)) return 0;
        to_picture(x,y,&x,&y);
    }
    if (!zoom_inside(zoom_shown.view,x,y)) return 0;
    return (unsigned)(x + 1) << 16 | (unsigned)(y + 1);
}

void ra2_screen_zoom_anchor(void) { SDL_AtomicSet(&zoom_anchor,(int)pointer_anchor()); }

static int zoom_wheel_at_pointer(int delta) {
    unsigned anchor = delta ? pointer_anchor() : 0;
    if (!anchor || !ra2_menu_wheel_zoom(delta)) return 0;
    SDL_AtomicSet(&zoom_anchor,(int)anchor);
    return 1;
}

/* Only the engine's edge-scroll check uses the unzoomed pointer position.
 * The tactical hit-test, drag box and build placement use map pixels. */
void ra2_edge_scroll_pointer(int *x, int *y) {
    if (!zoom_transformed(zoom_input) || !zoom_pointer_valid || *x != zoom_game_x || *y != zoom_game_y ||
        !ra2_battle_view_visible()) return;
    *x = zoom_raw_x;
    *y = zoom_raw_y;
}

static void zoom_sync_pointer(void) {
    if (SDL_RectEquals(&zoom_input.world, &zoom_shown.world) &&
        SDL_RectEquals(&zoom_input.view, &zoom_shown.view) &&
        SDL_RectEquals(&zoom_input.source, &zoom_shown.source)) return;
    zoom_input = zoom_shown;
    zoom_pointer_valid = 0;
    if (!g_win || g_rel || g_released || g_menu_depth ||
        !(SDL_GetWindowFlags(g_win) & SDL_WINDOW_INPUT_FOCUS)) return;
    int x, y, old_x, old_y;
    SDL_GetMouseState(&x, &y);
    to_game(x, y, &x, &y);
    hle_input_position(&old_x, &old_y);
    if (x != old_x || y != old_y) {
        /* A new projection moves the guest cursor, not the physical mouse.
         * Do not turn that correction into a DirectInput camera pan. */
        hle_input_cursor(x,y);
        hle_input_mouse(WM_MOUSEMOVE,x,y);
    }
}

static SDL_Rect zoom_world_destination(SDL_Rect picture, int w, int h) {
    return (SDL_Rect){picture.x, picture.y, zoom_shown.view.w * picture.w / w,
                      zoom_shown.view.h * picture.h / h};
}

static void zoom_copy(SDL_Texture *texture, SDL_Rect source, SDL_Rect dest, int w, int h) {
    int tw, th;
    if (SDL_QueryTexture(texture, NULL, NULL, &tw, &th) != 0) return;
    int x0 = source.x * tw / w, x1 = (source.x + source.w) * tw / w;
    int y0 = source.y * th / h, y1 = (source.y + source.h) * th / h;
    SDL_Rect pixels = {x0, y0, x1 - x0, y1 - y0};
    SDL_RenderCopy(g_ren, texture, &pixels, &dest);
}

static void zoom_draw_world(SDL_Texture *texture, SDL_Rect dest, int w, int h) {
    zoom_copy(texture, zoom_shown.source, dest, w, h);
}

static int sample_battlefield(SDL_Texture *texture, SDL_Rect dest, int w, int h, int samples) {
    if (samples < 2 || dest.w <= 0 || dest.h <= 0) return 0;
    SDL_Rect src = zoom_shown.source;
    SDL_Vertex vertices[4] = {
        {.tex_coord = {(float)src.x / w, (float)src.y / h}},
        {.tex_coord = {(float)(src.x + src.w) / w, (float)src.y / h}},
        {.tex_coord = {(float)(src.x + src.w) / w, (float)(src.y + src.h) / h}},
        {.tex_coord = {(float)src.x / w, (float)(src.y + src.h) / h}},
    };
    const int triangles[] = {0, 1, 2, 0, 2, 3};
    SDL_BlendMode blend = SDL_BLENDMODE_NONE;
    SDL_ScaleMode filter = SDL_ScaleModeNearest;
    SDL_GetTextureBlendMode(texture, &blend);
    SDL_GetTextureScaleMode(texture, &filter);
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest);
    int ok = 1;
    for (int i = 0; i < samples && ok; ++i) {
        float sx, sy;
        render_sample_offset(samples, i, &sx, &sy);
        float left = dest.x - sx, top = dest.y - sy;
        vertices[0].position = (SDL_FPoint){left, top};
        vertices[1].position = (SDL_FPoint){left + dest.w, top};
        vertices[2].position = (SDL_FPoint){left + dest.w, top + dest.h};
        vertices[3].position = (SDL_FPoint){left, top + dest.h};
        /* Blend in the next sample with equal weight to all previous ones. */
        Uint8 alpha = (Uint8)((255 + (i + 1) / 2) / (i + 1));
        for (int v = 0; v < 4; ++v) vertices[v].color = (SDL_Color){255, 255, 255, alpha};
        ok = SDL_RenderGeometry(g_ren, texture, vertices, 4, triangles, 6) == 0;
    }
    SDL_SetTextureScaleMode(texture, filter);
    SDL_SetTextureBlendMode(texture, blend);
    return ok;
}

static void copy_battle_hud(SDL_Texture *scene, SDL_Rect picture, SDL_Rect world, int w, int h) {
    zoom_view active = zoom_shown;
    if (active.hud.sidebar_h && active.hud.sidebar_h != h) {
        SDL_Rect view = zoom_world_destination(picture, w, h);
        int right = view.x + view.w, bottom = view.y + view.h;
        int bar_h = picture.y + picture.h - bottom;
        int bar_w = active.hud.bar_source_w, cap = active.hud.bar_cap_w * picture.w / w;
        zoom_copy(scene, (SDL_Rect){world.w, 0, 168, active.hud.sidebar_h},
                  (SDL_Rect){right, picture.y, picture.w - view.w, picture.h}, w, h);
        zoom_copy(scene, (SDL_Rect){0, world.h, bar_w - 32, 32},
                  (SDL_Rect){picture.x, bottom, view.w - cap, bar_h}, w, h);
        zoom_copy(scene, (SDL_Rect){world.w - 32, world.h, 32, 32},
                  (SDL_Rect){right - cap, bottom, cap, bar_h}, w, h);
        return;
    }
    int x = world.w * picture.w / w, y = world.h * picture.h / h;
    SDL_Rect dst_side = {picture.x + x, picture.y, picture.w - x, picture.h};
    SDL_Rect dst_bar = {picture.x, picture.y + y, x, picture.h - y};
    /* Keep sampling aligned with the full, unzoomed image. Scaling two
     * separately rounded crops would shift edges and text by a pixel. */
    SDL_RenderSetClipRect(g_ren, &dst_side);
    SDL_RenderCopy(g_ren, scene, NULL, &picture);
    SDL_RenderSetClipRect(g_ren, &dst_bar);
    SDL_RenderCopy(g_ren, scene, NULL, &picture);
    SDL_RenderSetClipRect(g_ren, NULL);
}

static void zoom_draw_scene(SDL_Texture *texture, SDL_Rect picture, int w, int h) {
    if (picture.w < w || picture.h < h) SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
    if (!zoom_transformed(zoom_shown)) {
        SDL_RenderCopy(g_ren, texture, NULL, &picture);
        return;
    }
    zoom_draw_world(texture, zoom_world_destination(picture, w, h), w, h);
    copy_battle_hud(texture, picture, zoom_shown.world, w, h);
}

static void ra2_screen_sample_drawable(void) {
    int w, h;
    if (g_ren && SDL_GetRendererOutputSize(g_ren, &w, &h) == 0 && w > 0 && h > 0 && w < 65536 && h < 65536)
        SDL_AtomicSet(&overlay_drawable, (int)((uint32_t)w << 16 | (unsigned)h));
}

int ra2_screen_overlay_sampling(int w, int h) {
    uint32_t size = (uint32_t)SDL_AtomicGet(&overlay_drawable);
    if (!size) return 0;
    int out_w = (int)(size >> 16), out_h = (int)(size & 0xFFFF);
    if (out_w <= w || out_h <= h) {
        /* Preserve the prepared subpixels for magnification on modest
         * battle surfaces. Keep large native modes on their cheaper path. */
        if (hd_zoom && w <= 1920 && h <= 1080 && menu_zoom() >= 150 && ra2_battle_view_visible())
            return 3;
        return 1;
    }
    if (out_w <= w * 2 || out_h <= h * 2) return 3;
    return 0;
}

int ra2_screen_virtual_key(int scancode) { return vk_of((SDL_Scancode)scancode); }

extern int ra2_keyboard_hotkey_caption(int *, int *, int *, int *, char *, size_t);
static void ra2_draw_keyboard_labels(void) {
    static TTF_Font *font;
    static int font_px;
    if (g_src_w <= 0 || g_src_h <= 0 || g_dst.w <= 0 || g_dst.h <= 0) return;
    int left, top, right, bottom;
    char text[96];
    if (!ra2_keyboard_hotkey_caption(&left,&top,&right,&bottom,text,sizeof text)) return;
    SDL_Rect rect = {g_dst.x + left * g_dst.w / g_src_w, g_dst.y + top * g_dst.h / g_src_h,
                     (right - left) * g_dst.w / g_src_w, (bottom - top) * g_dst.h / g_src_h};
    if (rect.w <= 0 || rect.h <= 0) return;
    int px = SDL_max(9, rect.h / 2);
    if (!font || px != font_px) {
        const char *path = hle_font_file("Arial", 1, 0);
        if (!path || (!TTF_WasInit() && TTF_Init() != 0)) return;
        if (font) TTF_CloseFont(font);
        font = TTF_OpenFont(path, px);
        font_px = px;
    }
    if (!font) return;
    SDL_Surface *surface = TTF_RenderUTF8_Blended(font, text, (SDL_Color){255,235,65,255});
    if (!surface) return;
    SDL_Texture *label = SDL_CreateTextureFromSurface(g_ren, surface);
    int w = SDL_min(surface->w, rect.w - 8), h = surface->h;
    SDL_FreeSurface(surface);
    if (label && w > 0) {
        SDL_Rect dest = {rect.x + 5, rect.y + (rect.h - h) / 2, w, h};
        SDL_RenderCopy(g_ren, label, NULL, &dest);
    }
    SDL_DestroyTexture(label);
}

static pthread_mutex_t capture_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    uint16_t *pixels;
    size_t capacity;
    unsigned seq, tick;
    int w, h, scale, valid, pending, battlefield;
    SDL_Rect damage, art_bounds;
    uint64_t stamp;
} capture;

static struct {
    unsigned tick;
    int w, h, have_frame, compatible, previous_battle, pending, battlefield;
    uint16_t *old, *now;
    size_t pixel_count;
    uint32_t *overlay, *previous_overlay;
    size_t overlay_capacity, previous_overlay_capacity;
    int overlay_pair, overlay_history;
    SDL_Rect world, damage, overlay_change, art_bounds;
    uint64_t stamp, interval, mean_interval, display_time, bar_stamp;
    motion_endpoint endpoints[MOTION_HISTORY];
    int history, next;
    int ov_scale;
    SDL_Texture *base[2], *overlay_pages[2];
    int base_front, base_delta, uploaded;
    int ov_front, ov_delta, ov_uploaded;
    unsigned scroll_frames;
    size_t scroll_pixels, scroll_full_pixels;
    int scene_w, scene_h, scene_src_w, scene_src_h, scene_out_w, scene_out_h, scene_hd_zoom;
} motion;

int ra2_screen_motion_start(int limit) {
    if (limit == 0 || !g_ren || !SDL_RenderTargetSupported(g_ren)) return 0;
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(g_ren, &info) != 0 || !(info.flags & SDL_RENDERER_ACCELERATED)) return 0;
    if (limit < 0 && SDL_RenderSetVSync(g_ren, 1) != 0) return 0;
    if (limit > 0 && SDL_RenderSetVSync(g_ren, 0) != 0) return 0;
    const char *detail = getenv("RA2_HD_ZOOM");
    hd_zoom = detail && strcmp(detail, "1") == 0;
    ra2_screen_sample_drawable();
    motion_rate = limit;
    return 1;
}

int ra2_screen_motion_active(void) { return motion_rate != 0; }

static void motion_drop_base(void) {
    for (int i = 0; i < 2; ++i) {
        if (motion.base[i]) SDL_DestroyTexture(motion.base[i]);
        motion.base[i] = NULL;
    }
    motion.base_front = motion.base_delta = motion.uploaded = 0;
}

static SDL_Texture *motion_base(void) {
    return motion.base_delta ? motion.base[motion.base_front] : g_tex;
}

static void motion_drop_overlay(void) {
    for (int i = 0; i < 2; ++i) {
        if (motion.overlay_pages[i]) SDL_DestroyTexture(motion.overlay_pages[i]);
        motion.overlay_pages[i] = NULL;
    }
    motion.ov_front = motion.ov_delta = motion.ov_uploaded = motion.overlay_pair = 0;
}

static SDL_Texture *motion_hd_texture(void) {
    return motion.ov_delta ? motion.overlay_pages[motion.ov_front] : g_ov_tex;
}

static void motion_clear_history(void) {
    for (int i = 0; i < MOTION_HISTORY; ++i) {
        motion_endpoint *frame = &motion.endpoints[i];
        if (frame->scene) SDL_DestroyTexture(frame->scene);
        frame->scene = NULL;
        frame->field.valid = 0;
    }
    motion.history = motion.next = 0;
    motion.mean_interval = motion.display_time = 0;
}

static void motion_reset(void) {
    motion_drop_base();
    motion_drop_overlay();
    motion_clear_history();
    pthread_mutex_lock(&capture_lock);
    capture.valid = capture.pending = 0;
    pthread_mutex_unlock(&capture_lock);
    motion.have_frame = motion.pending = motion.previous_battle = 0;
    motion.overlay_history = 0;
    motion.bar_stamp = 0;
    /* The stock menu path owns these same SDL textures. Its last texture is
     * unrelated to the battle, so force a full upload at the next transition. */
    g_shown_seq = ~0u;
}

static void motion_device_rebuild(void) {
    motion_drop_base();
    motion_drop_overlay();
    SDL_DestroyTexture(g_tex);
    SDL_DestroyTexture(g_ov_tex);
    SDL_DestroyTexture(g_small);
    SDL_DestroyTexture(g_pre);
    motion_clear_history();
    g_tex = g_ov_tex = g_small = g_pre = NULL;
    motion.pending = motion.have_frame;
    motion.compatible = 0;
    g_shown_seq = ~0u;
}

static int motion_frames(int w, int h) {
    size_t pixels = (size_t)w * h;
    if (pixels <= motion.pixel_count) return 1;
    uint16_t *old = malloc(pixels * sizeof(*old));
    uint16_t *now = malloc(pixels * sizeof(*now));
    if (!old || !now) { free(old); free(now); return 0; }
    free(motion.old);
    free(motion.now);
    motion.old = old;
    motion.now = now;
    motion.pixel_count = pixels;
    return 1;
}

/* The guest already owns the emulated machine here. Publish without waiting
 * for the video thread. It can keep drawing older endpoints while we copy
 * the source image and compose its HD overlay. */
void ra2_screen_motion_capture(unsigned tick) {
    uint64_t stamp = SDL_GetPerformanceCounter();
    if (stamp - capture.stamp < SDL_GetPerformanceFrequency() / 120) return;
    const uint8_t *px;
    const uint32_t *pal;
    int w, h, pitch, bpp;
    unsigned seq;
    if (!hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pal, &seq) ||
        bpp != 16 || w < 320 || h < 240 || w > 6144 || h > 4096) return;
    if (pthread_mutex_trylock(&capture_lock) != 0) return;
    if (capture.valid && seq == capture.seq && w == capture.w && h == capture.h) goto done;
    size_t pixels = (size_t)w * h;
    if (pixels > capture.capacity) {
        uint16_t *data = realloc(capture.pixels, pixels * sizeof(*data));
        if (!data) goto done;
        capture.pixels = data;
        capture.capacity = pixels;
    }
    if (hle_screen_frame_hook) hle_screen_frame_hook(px, w, h, pitch, bpp);
    for (int y = 0; y < h; ++y)
        memcpy(capture.pixels + (size_t)y * w, px + (size_t)y * pitch, (size_t)w * 2);
    int scale = 0;
    SDL_Rect patch = {0};
    if (hle_screen_overlay_hook) {
        int sampling = ra2_screen_overlay_sampling(w, h);
        size_t count = pixels * (sampling == 1 ? 1 : sampling == 3 ? 4 : 9);
        if (count > g_ov_n) {
            uint32_t *data = calloc(count, sizeof(*data));
            if (data) {
                free(g_ov);
                g_ov = data;
                g_ov_n = count;
            }
        }
        if (count <= g_ov_n)
            scale = hle_screen_overlay_hook(px, pitch, w, h, g_ov, &patch.x, &patch.y, &patch.w, &patch.h);
    }
    if (!scale || !capture.valid || capture.w != w || capture.h != h || capture.scale != scale) {
        capture.damage = (SDL_Rect){0, 0, scale * w, scale * h};
    } else if (capture.pending) SDL_UnionRect(&capture.damage, &patch, &capture.damage);
    else capture.damage = patch;
    capture.stamp = stamp;
    capture.tick = tick;
    capture.seq = seq;
    capture.w = w;
    capture.h = h;
    capture.battlefield = ra2_battle_view_visible();
    capture.art_bounds = patch;
    capture.scale = scale;
    capture.valid = capture.pending = 1;
done:
    pthread_mutex_unlock(&capture_lock);
}

/* The display takes a published frame without touching the guest machine.
 * Ownership of raw pixel storage rotates; the overlay copies only the union
 * of dirty rectangles since the last frame actually taken. */
static void motion_receive(void) {
    if (pthread_mutex_trylock(&capture_lock) != 0) return;
    if (!capture.pending) goto done;
    int w = capture.w, h = capture.h, scale = capture.scale;
    if (!motion_frames(w, h)) goto done;
    uint64_t elapsed = capture.stamp - motion.stamp;
    uint64_t hz = SDL_GetPerformanceFrequency();
    motion.compatible = motion.have_frame && w == motion.w && h == motion.h &&
                        capture.tick >= motion.tick && capture.tick - motion.tick <= 8 &&
                        elapsed >= hz / 200 && elapsed <= hz / 12;
    motion.interval = motion.compatible ? elapsed : 0;
    motion.stamp = capture.stamp;
    motion.tick = capture.tick;
    motion.damage = capture.damage;
    motion.art_bounds = capture.art_bounds;
    size_t capacity = capture.capacity;
    uint16_t *release = motion.old;
    motion.old = motion.now;
    motion.now = capture.pixels;
    capture.pixels = release;
    capture.capacity = motion.pixel_count;
    if (capacity < motion.pixel_count) motion.pixel_count = capacity;
    int overlay_history = motion.overlay_history;
    motion.overlay_history = motion.overlay_pair = 0;
    if (scale) {
        int ow = scale * w, oh = scale * h;
        size_t count = (size_t)ow * oh;
        SDL_Rect full = {0, 0, ow, oh};
        int same_size = motion.have_frame && scale == motion.ov_scale && w == motion.w && h == motion.h;
        if (!same_size) motion.damage = full;
        SDL_Rect copy = motion.damage;
        int large = count > 2048u * 1080u;
        if (large && count > motion.previous_overlay_capacity) {
            uint32_t *data = realloc(motion.previous_overlay, count * sizeof(*data));
            if (data) motion.previous_overlay = data, motion.previous_overlay_capacity = count;
            else large = 0;
        }
        if (large) {
            if (overlay_history && same_size) SDL_UnionRect(&copy, &motion.overlay_change, &copy);
            else copy = full;
            uint32_t *old = motion.overlay;
            size_t old_capacity = motion.overlay_capacity;
            motion.overlay = motion.previous_overlay;
            motion.overlay_capacity = motion.previous_overlay_capacity;
            motion.previous_overlay = old;
            motion.previous_overlay_capacity = old_capacity;
            motion.overlay_pair = motion.compatible && same_size && old_capacity >= count;
            motion.overlay_history = same_size && old_capacity >= count;
        }
        if (count > motion.overlay_capacity) {
            uint32_t *data = realloc(motion.overlay, count * sizeof(*data));
            if (data) motion.overlay = data, motion.overlay_capacity = count;
            else scale = 0;
        }
        if (scale) {
            /* The rotating destination is two captures old. It only needs
             * the rectangles changed by these two publications. */
            if (copy.w == ow) memcpy(motion.overlay + (size_t)copy.y * ow, g_ov + (size_t)copy.y * ow,
                                      (size_t)copy.w * copy.h * 4);
            else for (int y = copy.y; y < copy.y + copy.h; ++y) {
                size_t at = (size_t)y * ow + copy.x;
                memcpy(motion.overlay + at, g_ov + at, (size_t)copy.w * 4);
            }
            motion.overlay_change = motion.damage;
        }
    }
    motion.ov_scale = scale;
    motion.w = w;
    motion.h = h;
    motion.battlefield = capture.battlefield;
    motion.world = (SDL_Rect){0, 0, w - 168, h - 32};
    motion.have_frame = motion.pending = 1;
    capture.pending = 0;
done:
    pthread_mutex_unlock(&capture_lock);
}

/* Rebuild a texture from exactly matching pixels on the GPU and changed
 * rectangles from the current guest image. The mode also preserves clear
 * alpha pixels, which must replace their old values rather than blend. */
static int motion_copy_patches(SDL_Texture *previous, SDL_Texture *patch, SDL_Texture *target,
                               const ra2_scroll_damage *damage, const void *data, SDL_Rect world, int w, int h, int bytes) {
    if (!target || SDL_SetRenderTarget(g_ren, target) < 0) return 0;
    SDL_SetTextureBlendMode(previous, SDL_BLENDMODE_NONE);
    SDL_SetTextureBlendMode(patch, SDL_BLENDMODE_NONE);
    SDL_SetTextureScaleMode(previous, SDL_ScaleModeNearest);
    SDL_SetTextureScaleMode(patch, SDL_ScaleModeNearest);
    SDL_Rect sidebar = {world.w, 0, w - world.w, h};
    SDL_Rect bar = {0, world.h, world.w, h - world.h};
    int ok = SDL_RenderCopy(g_ren, previous, &damage->from, &damage->to) == 0 &&
             SDL_RenderCopy(g_ren, previous, &sidebar, &sidebar) == 0 &&
             SDL_RenderCopy(g_ren, previous, &bar, &bar) == 0;
    if (ok && previous == patch) ok = SDL_RenderFlush(g_ren) == 0;
    const uint8_t *pixels = data;
    for (int i = 0; i < damage->count && ok; ++i) {
        const SDL_Rect *r = &damage->patches[i];
        ok = SDL_UpdateTexture(patch, r, pixels + ((size_t)r->y * w + r->x) * bytes, w * bytes) == 0;
    }
    for (int i = 0; i < damage->count && ok; ++i)
        ok = SDL_RenderCopy(g_ren, patch, &damage->patches[i], &damage->patches[i]) == 0;
    SDL_SetRenderTarget(g_ren, NULL);
    return ok;
}

static int motion_scroll_base(int w, int h, const ra2_scroll_damage *damage) {
    if (!motion.uploaded || !damage->count) return 0;
    int back = 1 - motion.base_front;
    if (!motion.base[back])
        motion.base[back] = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (!motion_copy_patches(motion_base(), g_tex, motion.base[back], damage, motion.now, motion.world, w, h, 2)) return 0;
    motion.base_front = back;
    motion.base_delta = 1;
    motion.scroll_frames++;
    motion.scroll_pixels += damage->pixels;
    motion.scroll_full_pixels += (size_t)w * h;
    return 1;
}

static int motion_scroll_overlay(int w, int h, int scale, ra2_motion_vector camera) {
    if (!motion.overlay_pair || !motion.ov_uploaded) return 0;
    if (!motion.ov_delta && !camera.x && !camera.y) return 0;
    SDL_Rect world = {0, 0, motion.world.w * scale, motion.world.h * scale};
    camera.x *= scale;
    camera.y *= scale;
    ra2_scroll_damage damage;
    if (!ra2_motion_overlay_damage(&damage, motion.previous_overlay, motion.overlay,
                                  w, h, world, camera)) return 0;
    if (!damage.count && !camera.x && !camera.y) return 1;
    int back = 1 - motion.ov_front;
    if (!motion.overlay_pages[back])
        motion.overlay_pages[back] = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888,
                                                      SDL_TEXTUREACCESS_TARGET, w, h);
    if (!motion_copy_patches(motion_hd_texture(), g_ov_tex, motion.overlay_pages[back],
                             &damage, motion.overlay, world, w, h, 4)) return 0;
    motion.ov_front = back;
    motion.ov_delta = 1;
    return 1;
}

static int motion_upload(const ra2_scroll_damage *damage, ra2_motion_vector camera) {
    int w = motion.w, h = motion.h, scale = motion.ov_scale;
    if (!g_tex || g_tex_w != w || g_tex_h != h || g_tex_fmt != SDL_PIXELFORMAT_RGB565) {
        motion_drop_base();
        if (g_tex) SDL_DestroyTexture(g_tex);
        g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, w, h);
        g_tex_w = w, g_tex_h = h, g_tex_fmt = SDL_PIXELFORMAT_RGB565;
    }
    if (!g_tex) return 0;
    if (!motion_scroll_base(w, h, damage)) {
        motion.base_delta = 0;
        if (SDL_UpdateTexture(g_tex, NULL, motion.now, w * 2) != 0) {
            motion.uploaded = 0;
            motion.ov_uploaded = 0;
            return 0;
        }
    }
    motion.uploaded = 1;
    if (scale) {
        int ow = scale * w, oh = scale * h;
        SDL_Rect rect = motion.damage;
        if (!g_ov_tex || g_ov_tw != ow || g_ov_th != oh) {
            motion_drop_overlay();
            if (g_ov_tex) SDL_DestroyTexture(g_ov_tex);
            g_ov_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, ow, oh);
            g_ov_tw = ow, g_ov_th = oh;
            rect = (SDL_Rect){0, 0, ow, oh};
        }
        int was_uploaded = motion.ov_uploaded;
        motion.ov_uploaded = g_ov_tex != NULL && motion_scroll_overlay(ow, oh, scale, camera);
        if (!motion.ov_uploaded) {
            /* Delta pages own the full image; their streaming texture was
             * used only for patches and can be stale outside this damage. */
            if (!was_uploaded || motion.ov_delta) rect = (SDL_Rect){0, 0, ow, oh};
            motion.ov_delta = 0;
            if (g_ov_tex) {
                motion.ov_uploaded = 1;
                if (rect.w > 0 && rect.h > 0)
                    motion.ov_uploaded = SDL_UpdateTexture(g_ov_tex, &rect,
                        motion.overlay + (size_t)rect.y * ow + rect.x, ow * 4) == 0;
            }
        }
        if (!motion.ov_uploaded) motion.ov_scale = 0;
        else SDL_SetTextureBlendMode(motion_hd_texture(), SDL_BLENDMODE_BLEND);
    } else {
        motion.ov_uploaded = motion.ov_delta = 0;
    }
    return 1;
}

/* Prepare one endpoint on a rotating GPU target. Keeping completed pictures
 * lets each display refresh use time between actual captures, even when the
 * most recent simulation or texture upload arrived late. */
static int motion_publish(SDL_Rect image, SDL_ScaleMode filter) {
    int w = motion.w, h = motion.h, scale = motion.ov_scale;
    int detail = hd_zoom && scale >= 2 && motion.battlefield && w <= 1920 && h <= 1080 && menu_zoom() >= 150;
    int sw = detail ? 2 * w : scale ? SDL_min(scale * w, SDL_max(w, image.w)) : w;
    int sh = detail ? 2 * h : scale ? SDL_min(scale * h, SDL_max(h, image.h)) : h;
    int resized = w != motion.scene_src_w || h != motion.scene_src_h ||
                  image.w != motion.scene_out_w || image.h != motion.scene_out_h;
    if (resized) motion_clear_history();
    if (resized || sw > motion.scene_w || sh > motion.scene_h || detail != motion.scene_hd_zoom) {
        motion.scene_w = sw;
        motion.scene_h = sh;
        motion.scene_src_w = w;
        motion.scene_src_h = h;
        motion.scene_out_w = image.w;
        motion.scene_out_h = image.h;
        motion.scene_hd_zoom = detail;
    }
    sw = motion.scene_w;
    sh = motion.scene_h;
    motion_endpoint *frame = &motion.endpoints[motion.next];
    frame->field.valid = frame->field.moving = 0;
    ra2_scroll_damage damage = {0};
    if (motion.compatible && !g_menu_depth)
        ra2_motion_match(&frame->field, motion.old, motion.now, w, h, motion.world, &damage);
    if (!motion_upload(&damage, frame->field.valid ? frame->field.camera : (ra2_motion_vector){0})) return 0;
    int old_w, old_h;
    if (frame->scene && SDL_QueryTexture(frame->scene,NULL,NULL,&old_w,&old_h) == 0 &&
        (old_w != sw || old_h != sh)) {
        SDL_DestroyTexture(frame->scene);
        frame->scene = NULL;
    }
    if (!frame->scene) frame->scene = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGB888,
                                                         SDL_TEXTUREACCESS_TARGET, sw, sh);
    if (!frame->scene || SDL_SetRenderTarget(g_ren, frame->scene) != 0) {
        motion_clear_history();
        return 1;
    }
    SDL_Texture *base = motion_base();
    SDL_SetTextureScaleMode(base, filter);
    SDL_RenderCopy(g_ren, base, NULL, NULL);
    if (motion.ov_scale && g_ov_tex && !SDL_RectEmpty(&motion.art_bounds)) {
        SDL_Texture *overlay = motion_hd_texture();
        int ow = motion.ov_scale * w, oh = motion.ov_scale * h;
        SDL_Rect art = motion.art_bounds;
        /* The overlay hook returns a rectangle containing every current
         * opaque pixel. Clip the blend, keeping the full texture's sampling
         * origin and a border for linear filtering. */
        int left = SDL_max(0, art.x - 1) * sw / ow;
        int top = SDL_max(0, art.y - 1) * sh / oh;
        int right = (SDL_min(ow, art.x + art.w + 1) * sw + ow - 1) / ow;
        int bottom = (SDL_min(oh, art.y + art.h + 1) * sh + oh - 1) / oh;
        SDL_Rect clip = {left, top, right - left, bottom - top};
        int partial = clip.w < sw || clip.h < sh;
        if (partial) SDL_RenderSetClipRect(g_ren, &clip);
        SDL_SetTextureScaleMode(overlay, filter);
        SDL_RenderCopy(g_ren, overlay, NULL, NULL);
        if (partial) SDL_RenderSetClipRect(g_ren, NULL);
    }
    SDL_SetRenderTarget(g_ren, NULL);
    frame->stamp = motion.stamp;
    frame->span = motion.history && motion.compatible ? motion.interval : 0;
    if (frame->span) {
        uint64_t old = motion.mean_interval;
        motion.mean_interval = old ? (7 * old + frame->span) / 8 : frame->span;
    }
    motion.next = (motion.next + 1) % MOTION_HISTORY;
    if (motion.history < MOTION_HISTORY) ++motion.history;
    return 1;
}

static motion_endpoint *motion_at_time(uint64_t stamp, double *phase) {
    *phase = 1.0;
    int latest = (motion.next + MOTION_HISTORY - 1) % MOTION_HISTORY;
    if (!motion.history) return NULL;
    if (!motion.mean_interval || g_menu_depth) return &motion.endpoints[latest];
    uint64_t hz = SDL_GetPerformanceFrequency();
    uint64_t delay = SDL_clamp(motion.mean_interval * 3 / 2, hz / 45, hz / 18);
    uint64_t target = stamp > delay ? stamp - delay : 0;
    if (target < motion.display_time) target = motion.display_time;
    motion.display_time = target;
    for (int back = motion.history - 1; back >= 0; --back) {
        motion_endpoint *frame = &motion.endpoints[(latest + MOTION_HISTORY - back) % MOTION_HISTORY];
        if (target > frame->stamp) continue;
        if (frame->span && target >= frame->stamp - frame->span)
            *phase = 1.0 - (double)(frame->stamp - target) / frame->span;
        return frame;
    }
    return &motion.endpoints[latest];
}

static int motion_present(uint64_t stamp, int *estimated, int *new_frame) {
    if (!motion.have_frame) return 0;
    int w = motion.w, h = motion.h, out_w, out_h;
    SDL_GetRendererOutputSize(g_ren, &out_w, &out_h);
    if (out_w < 1 || out_h < 1) return 0;
    SDL_Rect picture = {0, 0, out_w, out_h};
    if ((int64_t)out_w * h > (int64_t)out_h * w) picture.w = (int)((int64_t)out_h * w / h);
    else picture.h = (int)((int64_t)out_w * h / w);
    if (g_mode == 4) {
        int k = out_w / w < out_h / h ? out_w / w : out_h / h;
        if (k > 0) picture.w = k * w, picture.h = k * h;
    }
    picture.x = (out_w - picture.w) / 2;
    picture.y = (out_h - picture.h) / 2;
    hle_screen_gl_picture(w, h, picture.x, picture.y, picture.w, picture.h);
    zoom_update(motion.battlefield, w, h);
    SDL_ScaleMode filter = g_mode == 1 || picture.w < w || picture.h < h
        ? SDL_ScaleModeLinear : SDL_ScaleModeNearest;
    if (motion.pending) {
        if (!motion_publish(picture, filter)) return 0;
        motion.pending = 0;
        *new_frame = 1;
    }
    SDL_Texture *base = motion_base();
    if (g_bars && (picture.w < out_w || picture.h < out_h) &&
        (!g_small || motion.bar_stamp != motion.stamp)) {
        if (!g_small) g_small = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_TARGET, 24, 15);
        if (g_small) {
            SDL_SetTextureScaleMode(base, SDL_ScaleModeLinear);
            SDL_SetRenderTarget(g_ren, g_small);
            SDL_RenderCopy(g_ren, base, NULL, NULL);
            SDL_SetRenderTarget(g_ren, NULL);
            motion.bar_stamp = motion.stamp;
        }
    }
    if (picture.w < out_w || picture.h < out_h || g_menu_depth) {
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
        SDL_RenderClear(g_ren);
        if (g_bars && g_small && (picture.w < out_w || picture.h < out_h)) {
            SDL_SetTextureScaleMode(g_small, SDL_ScaleModeLinear);
            SDL_SetTextureColorMod(g_small, 90, 90, 90);
            SDL_RenderCopy(g_ren, g_small, NULL, NULL);
        }
    }
    double phase;
    motion_endpoint *frame = motion_at_time(stamp, &phase);
    if (frame) {
        SDL_Texture *scene = frame->scene;
        ra2_motion_field *field = &frame->field;
        int moving = field->valid && field->moving && phase < 0.99;
        int whole_world = 0;
        int zoomed = zoom_transformed(zoom_shown);
        int samples = menu_samples();
        int world_pass = zoomed || (samples > 1 && zoom_shown.hud.sidebar_h);
        SDL_FRect projected = {picture.x, picture.y, picture.w, picture.h};
        SDL_Rect world_dest = {0};
        if (world_pass) {
            world_dest = zoom_world_destination(picture, w, h);
            SDL_Rect src = zoom_shown.source;
            float sx = (float)world_dest.w / src.w, sy = (float)world_dest.h / src.h;
            projected = (SDL_FRect){world_dest.x - sx * src.x, world_dest.y - sy * src.y, sx * w, sy * h};
            SDL_RenderSetClipRect(g_ren, &world_dest);
        }
        if (moving && (field->camera.x || field->camera.y)) {
            SDL_SetTextureScaleMode(scene, SDL_ScaleModeLinear);
            whole_world = ra2_motion_draw_camera(field, g_ren, scene, projected, motion.world, w, h, phase);
        }
        if (!whole_world) {
            SDL_SetTextureScaleMode(scene, filter);
            if (world_pass) {
                if (!sample_battlefield(scene, world_dest, w, h, samples))
                    zoom_draw_world(scene, world_dest, w, h);
            }
            else SDL_RenderCopy(g_ren, scene, NULL, &picture);
        }
        if (moving) {
            SDL_SetTextureScaleMode(scene, SDL_ScaleModeLinear);
            SDL_Rect visible = zoomed ? zoom_shown.source : motion.world;
            int patches = ra2_motion_draw_patches(field, g_ren, scene, projected, motion.world,
                                                  visible, w, h, phase, whole_world);
            *estimated = whole_world || patches;
        }
        if (world_pass) SDL_RenderSetClipRect(g_ren, NULL);
        SDL_Texture *live = motion.endpoints[(motion.next + MOTION_HISTORY - 1) % MOTION_HISTORY].scene;
        /* The 2x zoom target is useful for the battlefield. Downsampling
         * that target would also soften the original labels inside cameos. */
        SDL_Texture *hud = motion.scene_hd_zoom ? base : live;
        if (hud != scene || world_pass || whole_world) {
            SDL_SetTextureScaleMode(hud, filter);
            copy_battle_hud(hud, picture, motion.world, w, h);
        }
    } else {
        SDL_SetTextureScaleMode(base, filter);
        zoom_draw_scene(base, picture, w, h);
        if (motion.ov_scale && g_ov_tex) zoom_draw_scene(motion_hd_texture(), picture, w, h);
    }
    if (g_mode == 2 && picture.h >= 2 * h) {
        SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 96);
        for (int y = 0; y < h; ++y) {
            int top = picture.y + (int)((int64_t)(3 * y + 2) * picture.h / (3 * h));
            int bottom = picture.y + (int)((int64_t)(y + 1) * picture.h / h);
            SDL_Rect row = {picture.x, top, picture.w, bottom > top ? bottom - top : 1};
            SDL_RenderFillRect(g_ren, &row);
        }
        SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_NONE);
    }
    if (g_menu_depth) menu_draw();
    SDL_RenderPresent(g_ren);
    return 1;
}

void ra2_screen_motion_loop(int (*battle_active)(void)) {
    unsigned displayed = 0, synthesized = 0, source = 0;
    int trace = getenv("RA2_MOTION_TRACE") != NULL;
    uint64_t next = 0, last_log = 0, last_poll = 0;
    uint64_t hz = SDL_GetPerformanceFrequency();
    for (;;) {
        uint64_t stamp = SDL_GetPerformanceCounter();
        if (stamp - last_poll >= hz / 150 && ra2_mach_try_enter()) {
            last_poll = stamp;
            if (motion_warp_pending) {
                warp_now(motion_warp_x, motion_warp_y);
                motion_warp_pending = 0;
            }
            hle_screen_pump();
            ra2_screen_sample_drawable();
            if (motion_device_reset) {
                motion_device_reset = 0;
                motion_device_rebuild();
            }
            int stage = battle_active();
            if (stage < 0) {
                if (motion.previous_battle) motion_reset();
                present(0);
            } else {
                motion.previous_battle = 1;
            }
            mach_leave();
        }
        if (motion.previous_battle) motion_receive();
        int estimated = 0, new_frame = 0;
        uint64_t draw_at = SDL_GetPerformanceCounter();
        if (motion.previous_battle && motion_present(draw_at, &estimated, &new_frame)) ++displayed;
        synthesized += estimated;
        source += new_frame;
        if (!last_log) last_log = stamp;
        if (stamp - last_log >= hz * 3) {
            if (trace && displayed) {
                double seconds = (double)(stamp - last_log) / hz;
                fprintf(stderr, "[motion] %.1f render/s, %.1f guest picture/s, %u motion frames, %d moving cells\n",
                        displayed / seconds, source / seconds, synthesized,
                        motion.endpoints[(motion.next + MOTION_HISTORY - 1) % MOTION_HISTORY].field.moving);
                if (motion.scroll_frames)
                    fprintf(stderr, "[scroll] %u cached sources, %.0f%% base pixel transfer avoided\n",
                            motion.scroll_frames, 100.0 - 100.0 * motion.scroll_pixels / motion.scroll_full_pixels);
            }
            motion.scroll_frames = 0;
            motion.scroll_pixels = motion.scroll_full_pixels = 0;
            displayed = synthesized = source = 0;
            last_log = stamp;
        }
        /* Vsync supplies the normal cadence. The explicit test cap uses a
         * monotonic schedule and never changes the guest's clocks. */
        if (motion_rate < 0) { if (!motion.previous_battle) SDL_Delay(5); continue; }
        uint64_t step = hz / (unsigned)motion_rate;
        next = next && stamp <= next + step ? next + step : stamp + step;
        uint64_t now = SDL_GetPerformanceCounter();
        if (now < next) {
            struct timespec delay = {0, (long)((next - now) * 1000000000u / hz)};
            nanosleep(&delay, NULL);
        }
    }
}

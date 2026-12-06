/*
 * menu.c - F10, the settings menu: the Windows presenter's (src/runtime/
 * present.c, settings_menu), drawn by win32hle over the picture
 * (hle_screen_menu). Scaling, the bars, fullscreen and HD vehicles take
 * effect at once and are remembered in ra2.ini; the game's resolution is for
 * the next game; a mod restarts the program with it.
 *
 * Not here: Controls (Classic / Modern). Modern controls live in the Windows
 * presenter, and this host passes the game's own input through (main.c).
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <SDL2/SDL.h>
#include "win32hle.h"
#include "recomp_types.h"
#include "recomp_target.h"
#include "resolutions.h"
#include "battle_zoom.h"
#include "supersampling.h"
#include "hdvox.h"
#include "mods.h"
#if defined(RA2_TARGET_GAME) && defined(__linux__) && !defined(__EMSCRIPTEN__)
#define RA2_ZOOM_INPUT 1
#include "motion.h"
#endif
#ifndef RA2_ZOOM_INPUT
#define RA2_ZOOM_INPUT 0
#endif

#define MAX_MENU_MODS 64
static SDL_atomic_t zoom_percent = {150};
int menu_zoom(void) { return SDL_AtomicGet(&zoom_percent); }
void menu_load_zoom(int p) { if (p >= 100 && p <= 200 && p % 25 == 0) SDL_AtomicSet(&zoom_percent, p); }
static SDL_atomic_t ui_reference;
static SDL_atomic_t display_samples;

int ra2_display_sampling_supported(void) {
#if RA2_ZOOM_INPUT
    return ra2_screen_motion_active();
#else
    return 0;
#endif
}
int ra2_display_sampling(void) { return render_sample_index(SDL_AtomicGet(&display_samples)); }
int menu_samples(void) { return 1 << ra2_display_sampling(); }
void menu_load_samples(int samples) { SDL_AtomicSet(&display_samples, 1 << render_sample_index(samples)); }

int ra2_display_ui_scaling(void) { return RA2_ZOOM_INPUT; }
int menu_ui_scale(void) { return SDL_AtomicGet(&ui_reference); }
void menu_load_ui_scale(int reference) {
    if (battle_ui_option_index(reference) >= 0) SDL_AtomicSet(&ui_reference, reference);
}
int menu_ui_height(int height) {
    return battle_ui_height(height, menu_ui_scale());
}

int ra2_display_ui_scale(void) {
    return battle_ui_option_index(menu_ui_scale());
}
uint32_t ra2_zoom_size(uint32_t w, uint32_t h) {
    return battlefield_size(w, h, RA2_ZOOM_INPUT ? 100 : menu_zoom());
}

static void set_zoom(int percent) {
    if (percent < 100 || percent > 200 || percent == menu_zoom()) return;
    SDL_AtomicSet(&zoom_percent, percent);
    fprintf(stderr, "[display] battlefield zoom %d%%\n", percent);
}

enum { ID_ZOOM = 700, ID_UI = 800, ID_SAMPLING = 900, ID_SCALE = 100, ID_BARS = 200, ID_FULL = 300, ID_RES = 400, ID_AUTO = 496, ID_HDVOX = 500, ID_MOD = 600 };

static const char *const k_scale[] = { "sharp", "smooth", "crt", "nearest", "integer" };
static const char *const k_scale_label[] = { "Sharp (default)", "Smooth", "CRT", "Nearest", "Integer" };
static hle_menu_item_t g_view_options[RA2_UI_SCALE_CHOICES], g_sampling[RENDER_SAMPLE_CHOICES], g_main[10], g_scale[5], g_bars[2], g_hd[4], g_res[NRES + 2], g_mods[MAX_MENU_MODS + 1];
static char g_res_label[NRES + 2][40], g_mod_names[MAX_MENU_MODS][128];
static int g_nmods;
static void (*g_save)(void);
void ra2_set_display_sampling(int index) {
    if (!ra2_display_sampling_supported() || index < 0 || index >= RENDER_SAMPLE_CHOICES) return;
    menu_load_samples(1 << index);
    if (g_save) g_save();
}
void ra2_set_display_ui_scale(int index) {
    if (!ra2_display_ui_scaling() || index < 0 || index >= RA2_UI_SCALE_CHOICES) return;
    menu_load_ui_scale(battle_ui_options[index].height);
    if (g_save) g_save();
}
static int (*g_next_key)(int sdl_scancode, int down);   /* mods.c's F9 */

/* key=val in [sec] of an INI file, in place: its line replaced (with keep,
 * left as it is), else added at the section's end, else the section added at
 * the end. */
static void ini_set(const char *path, const char *sec, const char *key, const char *val, int keep) {
    FILE *f = fopen(path, "rb");
    char *in = NULL;
    size_t n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        rewind(f);
        in = (char *)malloc(size > 0 ? (size_t)size + 1 : 1);
        n = in ? fread(in, 1, size > 0 ? (size_t)size : 0, f) : 0;
        if (in) in[n] = 0;
        fclose(f);
    }
    FILE *o = fopen(path, "wb");
    if (!o) { free(in); fprintf(stderr, "[menu] cannot write %s\n", path); return; }
    size_t kl = strlen(key), sl = strlen(sec);
    int in_sec = 0, done = 0;
    for (char *p = in; p && *p;) {
        char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p + 1) : strlen(p);
        if (*p == '[') {
            if (in_sec && !done) fprintf(o, "%s=%s\r\n", key, val), done = 1;
            in_sec = !strncasecmp(p + 1, sec, sl) && p[1 + sl] == ']';
        }
        if (in_sec && !done && !strncasecmp(p, key, kl) && p[kl] == '=') {
            if (keep) fwrite(p, 1, len, o); else fprintf(o, "%s=%s\r\n", key, val);
            done = 1;
        } else fwrite(p, 1, len, o);
        p += len;
    }
    if (!done) {
        if (n && in[n - 1] != '\n') fputs("\r\n", o);
        if (!in_sec) fprintf(o, "[%s]\r\n", sec);
        fprintf(o, "%s=%s\r\n", key, val);
    }
    fclose(o);
    free(in);
}

static int g_resolution_mode;

static void read_video(const char *path, int *w, int *h, char last[32]) {
    FILE *f = fopen(path, "r");
    char line[512];
    int video = 0;
    *w = *h = 0;
    last[0] = 0;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *key = line + strspn(line, " \t");
        key[strcspn(key, "\r\n")] = 0;
        if (*key == '[') { video = !strncasecmp(key, "[Video]", 7); continue; }
        if (!video) continue;
        char *eq = strchr(key, '=');
        if (!eq) continue;
        char *end = eq++;
        while (end > key && (end[-1] == ' ' || end[-1] == '\t')) end--;
        *end = 0;
        if (!strcasecmp(key, "ScreenWidth")) *w = atoi(eq);
        else if (!strcasecmp(key, "ScreenHeight")) *h = atoi(eq);
        else if (!strcasecmp(key, "RecompAutoSize")) snprintf(last, 32, "%.31s", eq);
    }
    fclose(f);
}

static void write_resolution(const char *path, int w, int h, int mode) {
    char v[32];
    snprintf(v, sizeof v, "%d", w); ini_set(path, "Video", "ScreenWidth", v, 0);
    snprintf(v, sizeof v, "%d", h); ini_set(path, "Video", "ScreenHeight", v, 0);
    format_resolution_preference(v, sizeof v, w, h, mode);
    ini_set(path, "Video", "RecompAutoSize", v, 0);
    g_resolution_mode = mode;
}

static int display_preference(int mode, int *w, int *h) {
    int dw, dh;
    if (!hle_screen_desktop(&dw, &dh)) return 0;
    if (mode != RES_AUTOMATIC)
        return display_render_size(dw, dh, 1, w, h);
    int ram = SDL_GetSystemRAM(), cores = SDL_GetCPUCount();
    return recommended_resolution(dw, dh, (ram > 0 && ram <= 4096) || (cores > 0 && cores <= 2), w, h);
}

static void set_game_resolution(int w, int h, int mode) {
    char path[PATH_MAX];
    hle_host_path_for_write(RA2_INI_NAME, path, sizeof path, 1);
    write_resolution(path, w, h, mode);
    if (res_plausible((int)MEM32(RA2_OPT_W_VA), (int)MEM32(RA2_OPT_H_VA)))
        MEM32(RA2_OPT_W_VA) = (uint32_t)w, MEM32(RA2_OPT_H_VA) = (uint32_t)h;
    fprintf(stderr, "[menu] game resolution %dx%d\n", w, h);
}

#if RA2_ZOOM_INPUT
static int zoom_wheel, zoom_steps;
/* RA2 1.006 command vector, and the keyboard's (virtual key, command)
 * map. The original Customize Keyboard dialog enumerates these objects and
 * saves their bindings with the rest of Keyboard.ini. */
enum { KEY_SHIFT = 0x100, KEY_CTRL = 0x200, KEY_ALT = 0x400, KEYBOARD_HOTKEY = 1229 };
static const char *const zoom_command_names[] = {ZOOM_IN_NAME, ZOOM_OUT_NAME};
static const char *const zoom_command_titles[] = {ZOOM_IN_TITLE, ZOOM_OUT_TITLE};
static const char *const zoom_command_desc[] = {ZOOM_IN_DESCRIPTION, ZOOM_OUT_DESCRIPTION};
static const unsigned zoom_default_keys[] = {ZOOM_DEFAULT_IN, ZOOM_DEFAULT_OUT};
static unsigned zoom_legacy_keys[2];
static int zoom_legacy_scans[2];
static uint32_t zoom_command[2], zoom_names[2], zoom_titles[2], zoom_desc[2];
static uint32_t keyboard_dialog;
static char typed_shortcut[96];
static unsigned typed_key;
extern int ra2_zoom_battle_active(void);

static unsigned keyboard_mods(void) {
    SDL_Keymod mod = SDL_GetModState();
    return ((mod & KMOD_SHIFT) ? KEY_SHIFT : 0) | ((mod & KMOD_CTRL) ? KEY_CTRL : 0) |
           ((mod & KMOD_ALT) ? KEY_ALT : 0);
}

static uint32_t keyboard_this_call(uint32_t proc, uint32_t object, int count, const uint32_t *args) {
    uint32_t saved = g_ecx;
    g_ecx = object;
    uint32_t result = hle_call_guest(proc, count, args);
    g_ecx = saved;
    return result;
}

static uint32_t zoom_text_index(void) { return g_ecx == zoom_command[1]; }
static void zoom_get_name(void) { g_eax = zoom_names[zoom_text_index()]; g_esp += 4; }
static void zoom_get_title(void) { g_eax = zoom_titles[zoom_text_index()]; g_esp += 4; }
static void zoom_get_desc(void) { g_eax = zoom_desc[zoom_text_index()]; g_esp += 4; }
static void zoom_destroy(void) { g_eax = g_ecx; g_esp += 8; }
static void zoom_execute(void) {
    int active = ra2_zoom_battle_active();
    if (active) zoom_steps = SDL_clamp(zoom_steps + (zoom_text_index() ? -1 : 1), -4, 4);
    g_eax = (uint32_t)active;
    g_esp += 8;
}

static const win32hle_shim zoom_command_shims[] = {
    {"RA2ZoomDestroy",zoom_destroy}, {"RA2ZoomName",zoom_get_name},
    {"RA2ZoomTitle",zoom_get_title}, {"RA2ZoomDescription",zoom_get_desc},
    {"RA2ZoomExecute",zoom_execute}, {NULL,NULL},
};

static int game_keys_count(void) {
    int count = (int)MEM32(ZOOM_KEY_MAP + 4);
    return count > 0 && count <= 4096 ? count : 0;
}

static uint32_t keyboard_command_for_key(unsigned key) {
    uint32_t map = MEM32(ZOOM_KEY_MAP);
    int count = game_keys_count();
    for (int i = 0; i < count; ++i)
        if (MEM32(map + i * 8) == key) return MEM32(map + i * 8 + 4);
    return 0;
}

static unsigned key_for_zoom_command(int index) {
    uint32_t command = zoom_command[index];
    if (!command) return zoom_legacy_keys[index] ? zoom_legacy_keys[index] : zoom_default_keys[index];
    uint32_t map = MEM32(ZOOM_KEY_MAP);
    int count = game_keys_count();
    for (int i = 0; i < count; ++i)
        if (MEM32(map + i * 8 + 4) == command) return MEM32(map + i * 8);
    return 0;
}

static void bind_zoom_if_free(int index, unsigned key) {
    if (!zoom_command[index] || !key || key_for_zoom_command(index) || keyboard_command_for_key(key)) return;
    uint32_t mark = hle_scratch_mark();
    uint32_t args[] = {hle_scratch_copy(&key, sizeof key),
                       hle_scratch_copy(&zoom_command[index], sizeof zoom_command[index])};
    keyboard_this_call(ZOOM_KEY_ADD, ZOOM_KEY_MAP, 2, args);
    hle_scratch_release(mark);
}

void menu_zoom_restore_defaults(void) {
    memset(zoom_legacy_keys, 0, sizeof zoom_legacy_keys);
    memset(zoom_legacy_scans, 0, sizeof zoom_legacy_scans);
    for (int i = 0; i < 2; ++i) bind_zoom_if_free(i, zoom_default_keys[i]);
    if (g_save) g_save();
}

static uint32_t copy_wide_zoom_text(uint32_t addr, const char *text) {
    do { MEM16(addr) = (uint8_t)*text; addr += 2; } while (*text++);
    return addr;
}

void menu_zoom_commands_init(void) {
    if (zoom_command[0] || !MEM32(ZOOM_COMMAND_VECTOR + 0x10)) return;
    uint32_t page = hle_vm_reserve(0, 4096);
    if (!page) return;
    win32hle_register(zoom_command_shims);
    for (int j = 0; j < ZOOM_COMMAND_SLOTS; ++j) MEM32(page + 4*j) = MEM32(ZOOM_INTERFACE_VTABLE + 4*j);
    MEM32(page) = hle_resolve("RA2ZoomDestroy");
    MEM32(page + ZOOM_COMMAND_NAME*4) = hle_resolve("RA2ZoomName");
    MEM32(page + ZOOM_COMMAND_TITLE*4) = hle_resolve("RA2ZoomTitle");
    MEM32(page + ZOOM_COMMAND_DESCRIPTION*4) = hle_resolve("RA2ZoomDescription");
    MEM32(page + ZOOM_COMMAND_EXECUTE*4) = hle_resolve("RA2ZoomExecute");
    uint32_t space = page + 128;
    for (int i = 0; i < 2; ++i) {
        zoom_command[i] = page + 64 + i * 4;
        MEM32(zoom_command[i]) = page;
        zoom_names[i] = space;
        size_t bytes = strlen(zoom_command_names[i])+1;
        memcpy(hle_ptr(space), zoom_command_names[i], bytes);
        space += (uint32_t)((bytes + 1) & ~(size_t)1);
        zoom_titles[i] = space;
        space = copy_wide_zoom_text(space, zoom_command_titles[i]);
        zoom_desc[i] = space;
        space = copy_wide_zoom_text(space, zoom_command_desc[i]);
        uint32_t mark = hle_scratch_mark();
        uint32_t arg = hle_scratch_copy(&zoom_command[i], sizeof zoom_command[i]);
        keyboard_this_call(ZOOM_COMMAND_ADD, ZOOM_COMMAND_VECTOR, 1, &arg);
        hle_scratch_release(mark);
    }
    unsigned saved[2] = {UINT32_MAX, UINT32_MAX};
    char path[PATH_MAX], line[256];
    FILE *f = hle_host_path("Keyboard.ini", path, sizeof path) ? fopen(path, "r") : NULL;
    int hotkeys = 0;
    while (f && fgets(line, sizeof line, f)) {
        if (line[0] == '[') {
            hotkeys = !strncasecmp(line, "[Hotkey]", 8);
            continue;
        }
        if (!hotkeys) continue;
        char *value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        for (int i = 0; i < 2; ++i)
            if (!strcasecmp(line, zoom_command_names[i])) saved[i] = (unsigned)strtoul(value, NULL, 0);
    }
    if (f) fclose(f);
    for (int i = 0; i < 2; ++i) {
        unsigned key = saved[i] != UINT32_MAX ? saved[i] : zoom_legacy_keys[i] ? zoom_legacy_keys[i] : zoom_default_keys[i];
        if (key <= 0x7FF) bind_zoom_if_free(i, key);
    }
}

void menu_zoom_bind_load(int index, const char *value) {
    int scan, mods;
    if (sscanf(value, "%d,%d", &scan, &mods) != 2 || scan <= 0 || scan >= SDL_NUM_SCANCODES ||
        mods < 0 || mods > 7) return;
    unsigned vk = (unsigned)ra2_screen_virtual_key(scan);
    if (vk) {
        zoom_legacy_keys[index] = vk | ((unsigned)mods << 8);
        zoom_legacy_scans[index] = scan;
    }
}

void menu_zoom_bind_save(FILE *f) {
    /* Keep preferences from builds that stored their shortcuts here until
     * the game's own Keyboard.ini has saved them. */
    for (int i = 0; i < 2; ++i)
        if (zoom_legacy_scans[i])
            fprintf(f, "%s=%d,%u\n", i ? "zoomout" : "zoomin", zoom_legacy_scans[i], zoom_legacy_keys[i] >> 8);
}

void menu_keyboard_dialog(uint32_t dialog) {
    keyboard_dialog = dialog;
    typed_key = 0;
}

int ra2_keyboard_hotkey_caption(int *left, int *top, int *right, int *bottom, char *text, size_t size) {
    if (!keyboard_dialog || !typed_key) return 0;
    uint32_t field = hle_dialog_item(keyboard_dialog, KEYBOARD_HOTKEY);
    if (!field || hle_send(field, 0x0402, 0, 0) != typed_key) return 0;
    snprintf(text, size, "%s", typed_shortcut);
    return hle_window_screen_rect(field,left,top,right,bottom);
}

static int menu_binding_key(int scan, int down) {
    if (!keyboard_dialog) return 0;
    uint32_t field = hle_dialog_item(keyboard_dialog, KEYBOARD_HOTKEY);
    if (!field || hle_focus_window() != field) return 0;
    if (!down) return 0;
    unsigned vk = (unsigned)ra2_screen_virtual_key(scan), mods = keyboard_mods();
    if (vk == 0x09 || vk == 0x0D || vk == 0x1B || (vk >= 0x10 && vk <= 0x12)) return 0;
    if (vk >= 0x79 && vk <= 0x7B) return 1;   /* the host's F10–F12 controls */
    if (!vk) return 1;
    typed_key = vk | mods;
    snprintf(typed_shortcut,sizeof typed_shortcut,"%s%s%s%s",
             mods & KEY_CTRL ? "Ctrl+" : "", mods & KEY_ALT ? "Alt+" : "",
             mods & KEY_SHIFT ? "Shift+" : "", SDL_GetScancodeName((SDL_Scancode)scan));
    hle_send(field, 0x0401, typed_key, 0);
    hle_post_message(keyboard_dialog, 0x0111, KEYBOARD_HOTKEY | (0x300u << 16), field);
    return 1;
}

static int zoom_key_matches(int i, int scan, unsigned mods) {
    unsigned vk = (unsigned)ra2_screen_virtual_key(scan);
    unsigned key = key_for_zoom_command(i);
    if (!key || !vk) return 0;
    if ((vk | mods) == key) return 1;
    if (key == zoom_default_keys[i] && (mods & ~KEY_SHIFT) == 0 &&
        (vk == key || vk == (i ? 0x6D : 0x6B)))
        return !keyboard_command_for_key(vk | mods);
    return 0;
}

int ra2_menu_wheel_zoom(int delta) {
    if (!ra2_zoom_battle_active()) return 0;
    zoom_wheel += delta;
    return 1;
}

/* Owner-drawn Westwood combos already handle arrow keys. A list under the
 * wheel scrolls its viewport without selecting a new resolution or option. */
int ra2_menu_scroll(int notches) {
    if (!notches || ra2_zoom_battle_active()) return 0;
    int x, y;
    hle_input_position(&x, &y);
    uint32_t h = hle_window_at(x, y, NULL, NULL);
    const char *cls = hle_window_class(h);
    if (strcasecmp(cls, "ListBox") && strcasecmp(cls, "ComboBox")) {
        h = hle_focus_window();
        cls = hle_window_class(h);
    }
    if (!strcasecmp(cls, "ListBox")) {
        int left, top, right, bottom;
        int rows = 1;
        int item = (int)hle_send(h, 0x01A1 /* LB_GETITEMHEIGHT */, 0, 0);
        if (item > 0 && hle_window_screen_rect(h, &left, &top, &right, &bottom)) rows = (bottom - top) / item;
        int end = (int)hle_send(h, 0x018B /* LB_GETCOUNT */, 0, 0) - SDL_max(rows, 1);
        if (end > 0) {
            int first = (int)hle_send(h, 0x018E /* LB_GETTOPINDEX */, 0, 0);
            hle_send(h, 0x0197 /* LB_SETTOPINDEX */, (uint32_t)SDL_clamp(first - notches, 0, end), 0);
            return 1;
        }
    }
    if (!strcasecmp(cls, "ComboBox")) {
        int count = (int)hle_send(h, 0x0146 /* CB_GETCOUNT */, 0, 0);
        int current = (int)hle_send(h, 0x0147 /* CB_GETCURSEL */, 0, 0);
        if (count > 0) {
            int selected = SDL_clamp(current - notches, 0, count - 1);
            if (selected == current) return 1;
            if ((int)hle_send(h, 0x014E /* CB_SETCURSEL */, (uint32_t)selected, 0) == selected) {
                uint32_t parent = hle_window_parent(h), args[] = {h};
                uint32_t id = hle_call_guest(hle_resolve("GetDlgCtrlID"), 1, args);
                if (parent) hle_post_message(parent, 0x0111 /* WM_COMMAND */, (id & 0xFFFFu) | 0x10000u, h);
                return 1;
            }
        }
    }
    if (strcasecmp(cls, "ComboBox") && strcasecmp(cls, "ListBox")) return 0;
    unsigned key = notches > 0 ? 0x26u : 0x28u;
    for (int i = 0; i < abs(notches); ++i) hle_post_message(h, 0x0100 /* WM_KEYDOWN */, key, 1);
    return 1;
}

void menu_zoom_pump(int battle) {
    if (!battle || hle_screen_menu_open()) { zoom_steps = zoom_wheel = 0; return; }
    int step = zoom_steps + zoom_wheel / 120;
    zoom_wheel %= 120;
    zoom_steps = 0;
    if (!step) return;
    int before = menu_zoom();
    set_zoom(SDL_clamp(before + 25 * SDL_clamp(step, -4, 4), 100, 200));
    if (menu_zoom() != before && g_save) g_save();
}

#elif defined(RA2_TARGET_GAME)
/* SDL may filter events on a different thread. Only queue the wheel delta
 * here; apply it and write the preference on the game thread. */
static SDL_EventFilter previous_filter;
static void *previous_filter_data;
static SDL_atomic_t wheel_ticks, wheel_enabled;
static int SDLCALL zoom_filter(void *unused, SDL_Event *event) {
    (void)unused;
    if (previous_filter && !previous_filter(previous_filter_data,event)) return 0;
    if (event->type != SDL_MOUSEWHEEL || !SDL_AtomicGet(&wheel_enabled) ||
        !(SDL_GetModState() & KMOD_CTRL)) return 1;
    float dy = event->wheel.y;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    if (event->wheel.preciseY != 0) dy = event->wheel.preciseY;
#endif
    if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) dy = -dy;
    if (dy > 1) dy = 1;
    if (dy < -1) dy = -1;
    if (dy >= -1 && dy <= 1) SDL_AtomicAdd(&wheel_ticks,(int)(120 * dy));

    return 0;
}
void menu_zoom_pump(int battle) {
    SDL_AtomicSet(&wheel_enabled,battle && !hle_screen_menu_open());
    static int remainder;
    int ticks = SDL_AtomicSet(&wheel_ticks,0);
    remainder = battle ? remainder + ticks : 0;
    int delta = remainder / 120;
    remainder %= 120;
    if (!battle || !delta) return;
    int percent = menu_zoom() + 25 * (delta > 4 ? 4 : delta < -4 ? -4 : delta);
    set_zoom(percent < 100 ? 100 : percent > 200 ? 200 : percent);
    if (g_save) g_save();
}
#endif

static void switch_mod(const char *name) {
    char ask[256];
    if (!strcasecmp(name, mods_active())) return;
    snprintf(ask, sizeof ask, "Restart with %s? A game in progress is lost.", name[0] ? name : "no mod");
    const SDL_MessageBoxButtonData buttons[] = {
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "No" },
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Yes" },
    };
    const SDL_MessageBoxData box = { SDL_MESSAGEBOX_INFORMATION, NULL, RA2_TITLE " (recomp)", ask, 2, buttons, NULL };
    int yes = 0;
    if (SDL_ShowMessageBox(&box, &yes) == 0 && yes) mods_restart_with(name);
}

static void chosen(int id) {
    if (id >= ID_UI && id < ID_UI + RA2_UI_SCALE_CHOICES) { ra2_set_display_ui_scale(id - ID_UI); return; }
    if (id >= ID_SAMPLING && id < ID_SAMPLING + RENDER_SAMPLE_CHOICES) {
        ra2_set_display_sampling(id - ID_SAMPLING);
        return;
    }
    if (id >= ID_ZOOM && id < ID_ZOOM + 5) set_zoom(100 + (id - ID_ZOOM) * 25);
    else if (id >= ID_SCALE && id < ID_SCALE + 5) hle_screen_scale(k_scale[id - ID_SCALE]);
    else if (id == ID_BARS || id == ID_BARS + 1) hle_screen_bars(id - ID_BARS);
    else if (id == ID_FULL) { int full; hle_screen_settings(NULL, &full); hle_screen_fullscreen(!full); return; }   /* saves, as F11 */
    else if (id >= ID_HDVOX && id <= ID_HDVOX + 3) ra2_vox_set_mode(id - ID_HDVOX);
    else if (id >= ID_AUTO && id <= ID_AUTO + 1) {
        int w, h, mode = id - ID_AUTO + RES_AUTOMATIC;
        if (display_preference(mode, &w, &h)) set_game_resolution(w, h, mode);
        return;
    }
    else if (id >= ID_RES && id < ID_RES + NRES) { set_game_resolution(k_res[id - ID_RES][0], k_res[id - ID_RES][1], 0); return; }
    else if (id >= ID_MOD && id <= ID_MOD + g_nmods) { switch_mod(id == ID_MOD ? "" : g_mod_names[id - ID_MOD - 1]); return; }
    if (g_save) g_save();
}

int ra2_display_filter(void) {
    const char *scale = hle_screen_settings(NULL,NULL);
    for (int i = 0; i < 5; i++)
        if (!strcmp(scale,k_scale[i])) return i;
    return 0;
}
void ra2_set_display_filter(int index) { chosen(ID_SCALE + index); }

int ra2_display_voxels(void) { return ra2_vox_mode(); }
void ra2_set_display_voxels(int index) { chosen(ID_HDVOX + index); }
int ra2_display_live(void) {
#ifdef RA2_TARGET_GAME
    return MEM8(0xA40D0B) != 0;
#else
    return 0;
#endif
}
int ra2_display_resolution(void) {
    return display_resolution_index(MEM32(RA2_OPT_W_VA), MEM32(RA2_OPT_H_VA), g_resolution_mode);
}
void ra2_set_display_resolution(int index) {
    chosen(index < RES_PRESET_START ? ID_AUTO + index - RES_AUTOMATIC : ID_RES + index - RES_PRESET_START);
}

void menu_display_options(void) {
    int bars, full, n = 0, nm = 0;
    const char *scale = hle_screen_settings(&bars, &full);
    for (int i = 0; i < 5; i++) g_scale[i] = (hle_menu_item_t){ k_scale_label[i], NULL, ID_SCALE + i, !strcmp(scale, k_scale[i]), NULL, 0 };
    g_bars[0] = (hle_menu_item_t){ "Blurred", NULL, ID_BARS + 1, bars, NULL, 0 };
    g_bars[1] = (hle_menu_item_t){ "Black", NULL, ID_BARS, !bars, NULL, 0 };
    int mode = ra2_vox_mode();
    g_hd[0] = (hle_menu_item_t){ "Off", NULL, ID_HDVOX, mode == 0, NULL, 0 };
    g_hd[1] = (hle_menu_item_t){ "On, 2x", NULL, ID_HDVOX + 1, mode == 1, NULL, 0 };
    g_hd[2] = (hle_menu_item_t){ "On, 3x (sharper, slower)", NULL, ID_HDVOX + 2, mode == 2, NULL, 0 };
    g_hd[3] = (hle_menu_item_t){ "On, 1x smooth (antialiased)", NULL, ID_HDVOX + 3, mode == 3, NULL, 0 };
    int w = (int)MEM32(RA2_OPT_W_VA), h = (int)MEM32(RA2_OPT_H_VA), nr = 0, dw = 0, dh = 0;
    g_res[nr++] = (hle_menu_item_t){ "Automatic (recommended)", NULL, ID_AUTO, g_resolution_mode == RES_AUTOMATIC, NULL, 0 };
    int rw, rh;
    if (hle_screen_desktop(&dw, &dh) && display_render_size(dw, dh, 1, &rw, &rh)) {
        snprintf(g_res_label[NRES], sizeof g_res_label[NRES], "Display (%d x %d)", rw, rh);
        g_res[nr++] = (hle_menu_item_t){g_res_label[NRES], NULL, ID_AUTO + 1,
                                       g_resolution_mode == RES_NATIVE, NULL, 0};
    }
    for (int i = 0; i < NRES; i++) {
        snprintf(g_res_label[i], sizeof g_res_label[i], "%d x %d%s", k_res[i][0], k_res[i][1],
                 dw == k_res[i][0] && dh == k_res[i][1] ? " (this display)" : "");
        g_res[nr++] = (hle_menu_item_t){ g_res_label[i], NULL, ID_RES + i, !g_resolution_mode && w == k_res[i][0] && h == k_res[i][1], NULL, 0 };
    }
    g_nmods = mods_list(g_mod_names, MAX_MENU_MODS);
    g_mods[nm++] = (hle_menu_item_t){ "None (the game as it shipped)", NULL, ID_MOD, !mods_active()[0], NULL, 0 };
    for (int i = 0; i < g_nmods; i++)
        g_mods[nm++] = (hle_menu_item_t){ g_mod_names[i], NULL, ID_MOD + 1 + i, !strcasecmp(mods_active(), g_mod_names[i]), NULL, 0 };
    if (!g_nmods) g_mods[nm++] = (hle_menu_item_t){ "(put mods in the mods folder: mods/README.md)", NULL, 0, 0, NULL, 0 };
#ifdef RA2_TARGET_GAME
    if (ra2_display_ui_scaling()) {
        for (int i = 0; i < RA2_UI_SCALE_CHOICES; i++)
            g_view_options[i] = (hle_menu_item_t){battle_ui_options[i].label, NULL, ID_UI + i,
                                         ra2_display_ui_scale() == i, NULL, 0};
        g_main[n++] = (hle_menu_item_t){"UI scale", NULL, 0, 0, g_view_options, RA2_UI_SCALE_CHOICES};
    } else {
        static const char *const zoom_labels[] = {"100% (wide view)", "125%", "150% (default)", "175%", "200% (close)"};
        for (int i = 0; i < 5; i++)
            g_view_options[i] = (hle_menu_item_t){zoom_labels[i], NULL, ID_ZOOM + i, menu_zoom() == 100 + 25 * i, NULL, 0};
        g_main[n++] = (hle_menu_item_t){"Battlefield zoom", "Ctrl + / -", 0, 0, g_view_options, 5};
    }
#endif
    g_main[n++] = (hle_menu_item_t){ "Scaling", "F12", 0, 0, g_scale, 5 };
    g_main[n++] = (hle_menu_item_t){ "Bars beside the picture", NULL, 0, 0, g_bars, 2 };
    g_main[n++] = (hle_menu_item_t){ "Fullscreen", "F11", ID_FULL, full, NULL, 0 };
    g_main[n++] = (hle_menu_item_t){ "HD vehicles (voxels)", NULL, 0, 0, g_hd, 4 };
    g_main[n++] = (hle_menu_item_t){ NULL, NULL, 0, 0, NULL, 0 };
#ifdef RA2_TARGET_GAME
    const char *res_title = MEM8(0xA40D0B) ? "Game resolution" : "Game resolution (restart to apply)";
#else
    const char *res_title = "Game resolution (next battle)";
#endif
    g_main[n++] = (hle_menu_item_t){ res_title, NULL, 0, 0, g_res, nr };
    if (ra2_display_sampling_supported()) {
        for (int i = 0; i < RENDER_SAMPLE_CHOICES; ++i)
            g_sampling[i] = (hle_menu_item_t){render_sample_labels[i], NULL, ID_SAMPLING + i,
                                            ra2_display_sampling() == i, NULL, 0};
        g_main[n++] = (hle_menu_item_t){"Supersampling", NULL, 0, 0, g_sampling, RENDER_SAMPLE_CHOICES};
    }
    g_main[n++] = (hle_menu_item_t){ "Mod (restarts the game)", NULL, 0, 0, g_mods, nm };
    hle_screen_menu(g_main, n, chosen);
}

static int on_key(int scancode, int down) {
#if RA2_ZOOM_INPUT
    if (menu_binding_key(scancode, down)) return 1;
    if (ra2_zoom_battle_active()) {
        int mods = keyboard_mods();
        for (int i = 0; i < 2; ++i) if (zoom_key_matches(i, scancode, mods)) {
            if (down) {
                ra2_screen_zoom_anchor();
                zoom_steps = SDL_clamp(zoom_steps + (i ? -1 : 1), -4, 4);
            }
            return 1;
        }
    }
#elif defined(RA2_TARGET_GAME)
    if ((SDL_GetModState() & KMOD_CTRL) && (scancode == SDL_SCANCODE_EQUALS || scancode == SDL_SCANCODE_KP_PLUS ||
        scancode == SDL_SCANCODE_MINUS || scancode == SDL_SCANCODE_KP_MINUS)) {
        if (down) {
            set_zoom(menu_zoom() + (scancode == SDL_SCANCODE_MINUS || scancode == SDL_SCANCODE_KP_MINUS ? -25 : 25));
            if (g_save) g_save();
        }
        return 1;
    }
#endif
    if (scancode != SDL_SCANCODE_F10) return g_next_key ? g_next_key(scancode, down) : 0;
    if (down) menu_display_options();
    return 1;
}

void menu_start(void (*save)(void)) {
    /* The game's own Options screen lists only 640, 800 and 1024 wide unless
     * [Video] AllowHiResModes is on; then every mode DirectDraw offers, which
     * win32hle caps at 4K (issue #23). A player's own setting stays. Windows
     * is left alone: its DirectDraw is the display's, and can offer more than
     * the presenter shows. */
    char path[PATH_MAX];
    hle_host_path_for_write(RA2_INI_NAME, path, sizeof path, 1);
    int w, h, rw, rh;
    char last[32], size[32];
    read_video(path, &w, &h, last);
    g_resolution_mode = resolution_preference(last, w, h);
    if (g_resolution_mode == RES_LEGACY_SUPERSAMPLE) {
        if (!SDL_AtomicGet(&display_samples)) menu_load_samples(2);
        g_resolution_mode = res_plausible(w, h) ? RES_CURRENT : RES_NATIVE;
    }
    if (g_resolution_mode && display_preference(g_resolution_mode, &rw, &rh)) {
        format_resolution_preference(size, sizeof size, rw, rh, g_resolution_mode);
        if (w != rw || h != rh || strcmp(last, size)) write_resolution(path, rw, rh, g_resolution_mode);
    }
    ini_set(path, "Video", "AllowHiResModes", "yes", 1);
    fprintf(stderr, "[menu] F10 for the settings; %s has AllowHiResModes\n", path);
    g_save = save;
#if defined(RA2_TARGET_GAME) && !RA2_ZOOM_INPUT
    SDL_GetEventFilter(&previous_filter,&previous_filter_data);
    SDL_SetEventFilter(zoom_filter,NULL);
#endif
    g_next_key = hle_screen_key_hook;
    hle_screen_key_hook = on_key;
}

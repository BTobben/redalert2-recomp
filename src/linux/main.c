/*
 * Red Alert 2 and Yuri's Revenge - the native host, for Linux and macOS.
 *
 * The same lifted C as the Windows build (src/recomp/gen for Yuri's Revenge,
 * gen_game for Red Alert 2: recomp_target.h says which), on pcrecomp's
 * runtime/win32hle instead of runtime/native32: every Win32 import the game
 * makes is answered by win32hle's own implementation (files, windows and
 * dialogs, DirectDraw and DirectSound on SDL2, Bink movies on ffmpeg), so no
 * Windows and no Wine.
 * What is here is what is specific to this game: where the image goes, the
 * command line, the hooks the lift calls, and the fault report.
 *
 * 32-bit (Linux, -m32) it is linked non-PIE at the default 0x08048000, so
 * the guest's 0x00400000..0x00B7A000 is free for the image; 64-bit (macOS,
 * or Linux x86-64/arm64) the guest's memory is one block of the host's, and
 * the image goes at its own address in it.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <time.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <limits.h>
#include <pthread.h>
#include <sys/stat.h>
#include <SDL2/SDL.h>

#include "win32hle.h"
#include "pe_loader.h"
#include "host.h"
#include "recomp_target.h"

extern const uint32_t ra2_entry_va;   /* recomp_dispatch.c */

#define RA2_IMAGE_BASE 0x00400000u

static int g_debuglog, g_headless, g_fullscreen = -1;   /* -1: as ra2.ini says */
static const char *g_scale;
static const char *g_mod;              /* --mod NAME */
#if defined(__linux__) && defined(RA2_TARGET_GAME) && !defined(__EMSCRIPTEN__)
#include "motion.h"
#define RA2_LINUX_MOTION 1
#endif
static unsigned g_watchdog_s;
unsigned ra2_clip_rounds;              /* the line clipper's round cap (run_lift.py clip_line_patches) */

/* ---- what the lift calls into ---------------------------------------------
 * run_lift.py PATCHES and HOOKS. */

/* The game's debug printf, compiled out of the retail build: --debuglog
 * prints it (its arguments read off the guest stack, a %s as a guest
 * address: hle_guest_format). */
int  script_arg(int argc, char **argv, int i);   /* script.c */
int  script_active(void);
void script_log_line(const char *line);
void script_start(void);
int menu_zoom(void);
void menu_load_zoom(int);
int menu_samples(void);
void menu_load_samples(int);
void menu_start(void (*save)(void));             /* menu.c: F10 */

void ra2_hook_debuglog(void) {
#if RA2_LINUX_MOTION
    /* RA2 1.006 has built its stock command table at this startup message. */
    if (MEM32(g_esp + 4) == 0x007DB5B8u) {
        extern void menu_zoom_commands_init(void);
        menu_zoom_commands_init();
    }
#endif
    if (g_debuglog || script_active()) {
        char buf[1024];
        hle_guest_format(buf, sizeof buf, (const char *)hle_ptr(MEM32(g_esp + 4)), g_esp + 8);
        size_t n = strlen(buf);
        script_log_line(buf);
        if (g_debuglog) fprintf(stderr, "[game] %s%s", buf, n && buf[n - 1] == '\n' ? "" : "\n");
    }
    g_esp += 4;                        /* ret */
}

#ifdef RA2_TARGET_GAME
#include "sim_clock.h"

void ra2_track_battle_tick(unsigned player_mode, unsigned delay) {
    static ra2_sim_clock clock;
    uint64_t now = SDL_GetPerformanceCounter();
    uint64_t hz = SDL_GetPerformanceFrequency();
    uint64_t interval = ra2_sim_interval(player_mode, delay, hz);
    uint64_t pending = ra2_sim_wait(&clock, now, interval);
    if (pending) {
        struct timespec wait = {0, (long)(pending * UINT64_C(1000000000) / hz)};
        hle_block_begin();
        while (nanosleep(&wait, &wait) != 0 && errno == EINTR) {}
        hle_block_end();
        now = SDL_GetPerformanceCounter();
    }
    ra2_sim_tick(&clock, now, hz, interval, (int)player_mode, (int)delay);
}
#endif

/* HD voxels (src/runtime/hdvox.c): the lift's patches call it, and the
 * presenter shows its 2x picture. */
#include "hdvox.h"
#include "hdart.h"
#include "mods.h"
#if defined(RA2_TARGET_GAME) && !defined(__EMSCRIPTEN__)
static recomp_func_t bink_copy, bink_wait;
static uint32_t last_bink_copy;
enum { BINK_FRAME_COUNT = 8, BINK_FRAME_NUMBER = 12, BINK_LAST_FRAME = 16 };

static void copy_bink_frame(void) {
    last_bink_copy = hle_ticks_ms();
    bink_copy();
}

static void wait_bink_frame(void) {
    uint32_t movie = A32(0);
    if (movie) {
        uint32_t frames = MEM32(movie + BINK_FRAME_COUNT);
        // Draw_Frame loops while BinkWait returns zero. The native decoder
        // leaves FrameNum at the end so Is_Finished can see it. Once that
        // frame has been decoded, yield to Is_Finished instead of decoding
        // the exhausted stream again inside Draw_Frame.
        if (frames && MEM32(movie + BINK_FRAME_NUMBER) >= frames &&
            MEM32(movie + BINK_LAST_FRAME) >= frames) RET(1, 1);
    }
    bink_wait();
}

static void register_bink_shims(void) {
    static const char copy_name[] = "_BinkCopyToBuffer@28", wait_name[] = "_BinkWait@4";
    static const win32hle_shim shims[] = {
        {copy_name, copy_bink_frame}, {wait_name, wait_bink_frame}, {NULL, NULL},
    };
    for (const win32hle_shim *shim = win32hle_bink; shim->name; ++shim) {
        if (!strcmp(shim->name, copy_name)) bink_copy = shim->fn;
        if (!strcmp(shim->name, wait_name)) bink_wait = shim->fn;
    }
    if (bink_copy && bink_wait) win32hle_register(shims);
}
#endif

/* An empty HD layer leaves the base frame to the presenter. The headless
 * voxel probe uses the full CPU composition separately in frame_pump(). */
static int overlay_hd(const uint8_t *px16, int pitch, int w, int h, uint32_t *ov,
                      int *dx, int *dy, int *dw, int *dh) {
#if defined(RA2_TARGET_GAME) && !defined(__EMSCRIPTEN__)
    // Shell transitions are Bink movies too. A video frame has no indexed
    // artwork to compose, and matching it can delay the next dialog.
    if (last_bink_copy && hle_ticks_ms() - last_bink_copy < 200) return 0;
#endif
    int single_sample = 0;
#if RA2_LINUX_MOTION
    single_sample = ra2_screen_overlay_sampling(w, h);
    if (single_sample == 1 && !strcmp(hle_screen_settings(NULL, NULL), "smooth")) single_sample = 2;
#endif
    return hdart_overlay(px16, pitch, w, h, ov, ra2_vox_scale(), single_sample, dx, dy, dw, dh);
}

/* Modern controls (src/runtime/present.c) are a Windows presenter setting;
 * the lift's hooks call into it on every target, so here they pass the game's
 * own input through, as Classic does. */
int ra2_modern_controls(void) { return 0; }
uint32_t ra2_modern_mouse_message(uint32_t message, int special) { (void)special; return message; }
uint32_t ra2_modern_radar_event_flags(uint32_t flags) { return flags; }
uint32_t ra2_modern_left_click_action(uint32_t action, uint32_t target, uint32_t target_vtable,
                                      int selected_in_group, uint32_t selection_count, int special) {
    (void)target, (void)target_vtable, (void)selected_in_group, (void)selection_count, (void)special;
    return action;
}
int ra2_modern_take_type_select(void) { return 0; }
void ra2_modern_end_left_up(void) {}
int ra2_modern_preserve_global_selection_clear(void) { return 0; }
int ra2_modern_preserve_shift_selection(void) { return 0; }
int ra2_modern_consume_right_drag_release(void) { return 0; }
int ra2_modern_shift_box_begin(void) { return 0; }
void ra2_modern_shift_box_decide(void) {}
void ra2_modern_shift_box_end(void) {}
int ra2_modern_box_object(int selected) { (void)selected; return 1; }
int ra2_modern_attack_move_request(void) { return 0; }
void ra2_hit_logged(uint32_t victim, uint32_t house, uint32_t player, uint32_t mission) {
    (void)victim, (void)house, (void)player, (void)mission;
}

#if RA2_LINUX_MOTION
static SDL_atomic_t sidebar_layout;

int ra2_ui_sidebar_layout(int height) {
    unsigned layout = (unsigned)SDL_AtomicGet(&sidebar_layout);
    return (int)(layout >> 16) == height ? (int)(layout & 65535) : height;
}
#endif

/* The lifted game lays out its slots and bottom cap at the chosen logical
 * height. The presenter magnifies the strip and maps clicks back to it. */
int32_t ra2_ui_sidebar_h(int32_t h) {
#if RA2_LINUX_MOTION
    int screen_h = h + 158;
    if (screen_h >= 600 && screen_h <= 4096) {
        int logical_h = menu_ui_height(screen_h);
        unsigned layout = (unsigned)screen_h << 16 | (unsigned)logical_h;
        if ((unsigned)SDL_AtomicSet(&sidebar_layout, (int)layout) != layout && g_debuglog)
            fprintf(stderr, "[display] HUD layout %d lines for %d-line battlefield\n", logical_h, screen_h);
        return logical_h - 158;
    }
#endif
    return h;
}
int32_t ra2_ui_view_h(int32_t h) { return h; }
/* Battle info (src/runtime/battleinfo.c) is Windows only for now: the lift's
 * patches find every setting off, the game as it shipped. */
int ra2_healthbars, ra2_buildinfo;
int ra2_healthbar_force(int health, int strength) { (void)health, (void)strength; return 0; }
uint32_t ra2_build_pct_text(int stage) { (void)stage; return 0; }
void ra2_tooltip_time(uint32_t buffer, int frames) { (void)buffer, (void)frames; }

/* ---- game-specific answers ------------------------------------------------ */

/* Message boxes print; headless, a question is answered No. */
static void ra2_MessageBoxA(void) {
    uint32_t type = A32(3), buttons = type & 0xF;
    uint32_t answer = g_headless && (buttons == 4 || buttons == 3) ? 7u : buttons == 4 || buttons == 3 ? 6u : 1u;
    fprintf(stderr, "[messagebox] %s: %s -> %u\n", ASTR(2) ? ASTR(2) : "", ASTR(1) ? ASTR(1) : "", answer);
    RET(answer, 4);
}

#ifdef RA2_TARGET_GAME
enum {
    RA2_PEEK_WINDOWS_MESSAGE = 0x00522ED0u,
    RA2_MESSAGE_PASS = 0x00A52298u,
    RA2_RESOLUTION_LABEL = 0x007DFDF4u,
    WIN32_WM_PAINT = 0x000fu,
};
static recomp_func_t stock_peek_message;

static void simplify_resolution_label(void) {
    /* This string only formats the stock dropdown. DirectDraw still accepts
     * the original depth and the presenter composes the final RGB output. */
    static const char stock[] = "%d x %d x 16";
    static const char dimensions[] = "%d x %d";
    char *label = (char *)ADDR(RA2_RESOLUTION_LABEL);
    if (memcmp(label, stock, sizeof stock) == 0)
        memcpy(label, dimensions, sizeof dimensions);
}

static void ra2_PeekMessageA(void) {
    // Windows_Message_Handler increments this counter before draining its
    // queue. The menu may invalidate one control while painting another.
    // Let each window paint once per pass so the menu can finish closing.
    static _Thread_local uint32_t pass, painted[64];
    static _Thread_local size_t count;
    static _Thread_local int reported;
    const uint32_t msg = A32(0);
    int menu_poll = g_cur_func == RA2_PEEK_WINDOWS_MESSAGE && msg &&
                    !A32(1) && !A32(2) && !A32(3) && !A32(4);
    stock_peek_message();
    if (!menu_poll || !g_eax || MEM32(msg + 4) != WIN32_WM_PAINT) return;

    uint32_t current_pass = MEM32(RA2_MESSAGE_PASS);
    if (pass != current_pass) {
        pass = current_pass;
        count = 0;
    }
    uint32_t window = MEM32(msg);
    size_t i = 0;
    while (i < count && painted[i] != window) ++i;
    if (i < count || count == sizeof painted / sizeof *painted) {
        // A no-remove peek leaves the paint pending for the next pass.
        // Poll SDL now, since a constantly dirty window can keep the
        // ordinary empty-queue branch from processing fresh input.
        if (g_debuglog && !reported) {
            fprintf(stderr, "[menu] deferred repeated paint while draining messages\n");
            reported = 1;
        }
        hle_screen_pump();
        g_eax = 0;
        return;
    }
    painted[count++] = window;
}

static void register_paint_queue_shim(void) {
    static const char name[] = "PeekMessageA";
    static const win32hle_shim shims[] = {{name, ra2_PeekMessageA}, {NULL, NULL}};
    for (const win32hle_shim *shim = win32hle_user32; shim->name; ++shim) {
        if (strcmp(shim->name, name) != 0) continue;
        stock_peek_message = shim->fn;
        win32hle_register(shims);
        break;
    }
}
#endif

static const win32hle_shim g_ra2_shims[] = {
    { "MessageBoxA", ra2_MessageBoxA },
    { 0, 0 }
};

/* WinMain checks that Blowfish.dll, the Westwood cipher's COM server, can be
 * created, and the MIX archives' headers are decrypted through it: its object
 * is served by blowfish.c. */
static const uint8_t CLSID_Blowfish[16] = { 0x10, 0xAD, 0x40, 0x14, 0xA8, 0x6A, 0xD1, 0x11,
                                            0xB6, 0xF9, 0x00, 0xA0, 0x24, 0xDD, 0xAF, 0xD1 };
uint32_t ra2_blowfish_create(const uint8_t *iid, uint32_t *out);

/* ---- faults and the watchdog ---------------------------------------------- */
static void report(const char *why) {
    fprintf(stderr, "\n=== %s ===\n  in lifted sub_%08X, last import %s\n", why, g_cur_func,
            g_cur_import ? g_cur_import : "(none)");
    fprintf(stderr, "  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
            g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    fprintf(stderr, "last indirect calls (newest first):\n");
    for (int i = 1; i <= 40 && i <= (int)g_icall_trace_idx; i++) {
        uint32_t k = (g_icall_trace_idx - i) & (ICALL_TRACE_SIZE - 1);
        const char *nm = hle_name(g_icall_trace[k]);
        fprintf(stderr, "  0x%08X  from 0x%08X  %s\n", g_icall_trace[k], g_icall_from[k], nm ? nm : "");
    }
    fprintf(stderr, "guest stack at %08X:", g_esp);
    for (int k = 0; k < 64; k++) fprintf(stderr, "%s%08X", k % 8 ? " " : "\n  ", MEM32(g_esp + 4 * k));
    fprintf(stderr, "\n");
}

static void on_fault(int sig, siginfo_t *si, void *uc) {
    static volatile int once;
    (void)uc;
    if (__sync_lock_test_and_set(&once, 1)) _exit(3);
    char why[96];
    snprintf(why, sizeof why, "fault: signal %d, address %p", sig, si->si_addr);
    report(why);
    fflush(stderr);
    _exit(3);
}

static void *watchdog(void *arg) {
    (void)arg;
    sleep(g_watchdog_s);
    fprintf(stderr, "\n[watchdog] %u s: in sub_%08X, last import %s, %u indirect calls\n",
            g_watchdog_s, g_cur_func, g_cur_import ? g_cur_import : "(none)", g_icall_count);
    fflush(stderr);
    hle_exit(4);
    return NULL;
}

/* Every 100th frame shown, a checksum: a run's frames can be told apart
 * (the playtests count distinct ones) with no picture taken. */
static long g_shown;
static const char *g_dump_dir;        /* --dump-frames DIR: those frames as BMPs too */
static void dump_bmp(const uint8_t *px, int w, int h, int pitch, int bpp, long n) {
    char path[1024];
    snprintf(path, sizeof path, "%s/frame_%05ld.bmp", g_dump_dir, n);
    FILE *f = fopen(path, "wb");
    if (!f || bpp != 16) { if (f) fclose(f); return; }
    uint32_t row = (uint32_t)(w * 3 + 3) & ~3u, size = 54 + row * (uint32_t)h;
    uint8_t hdr[54] = { 'B', 'M' };
    memcpy(hdr + 2, &size, 4);
    hdr[10] = 54, hdr[14] = 40;
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    hdr[26] = 1, hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    uint8_t *line = (uint8_t *)calloc(1, row);
    for (int y = h - 1; y >= 0; y--) {
        const uint16_t *s = (const uint16_t *)(px + (size_t)y * pitch);
        for (int x = 0; x < w; x++) {
            uint16_t p = s[x];
            line[3 * x] = (uint8_t)((p & 31) << 3), line[3 * x + 1] = (uint8_t)((p >> 5 & 63) << 2), line[3 * x + 2] = (uint8_t)((p >> 11) << 3);
        }
        fwrite(line, 1, row, f);
    }
    free(line);
    fclose(f);
}
static uint32_t checksum(const uint8_t *px, int w, int h, int pitch, int bpp) {
    uint32_t sum = 0;
    for (int y = 0; y < h; y += 4)
        for (int x = 0; x < w * bpp / 8; x += 16) sum = sum * 31 + px[(size_t)y * pitch + x];
    return sum;
}

/* --record out.mp4: the primary, 30 frames a second, piped to ffmpeg as
 * BGRX, as the Windows host records it: at most 1280 wide, the size it
 * started with, a later mode letterboxed into it; every 100th frame's
 * checksum logged (the playtests count distinct ones). --frames N stops
 * after N frames and closes the file properly. */
static const char *g_record;
static long g_record_frames, g_recorded;
static FILE *g_ffmpeg;
static pthread_mutex_t g_rec_lock = PTHREAD_MUTEX_INITIALIZER;

static void record_close(void) {
    pthread_mutex_lock(&g_rec_lock);
    if (g_ffmpeg) {
        pclose(g_ffmpeg);
        g_ffmpeg = NULL;
        fprintf(stderr, "[record] %ld frames -> %s\n", g_recorded, g_record);
    }
    pthread_mutex_unlock(&g_rec_lock);
}
static void on_exit_close(int code) { (void)code; record_close(); }

static void *recorder(void *unused) {
    static uint32_t frame[4096 * 2160], row[4096];
    static uint16_t raw[4096 * 2160];
    int rec_w = 0, rec_h = 0;
    uint32_t next = hle_ticks_ms();
    (void)unused;
    for (;;) {
        next += 33;
        int32_t wait = (int32_t)(next - hle_ticks_ms());
        if (wait > 0) usleep((useconds_t)wait * 1000u);
        const uint8_t *px;
        const uint32_t *pal;
        int w, h, pitch, bpp, ok;
        mach_enter();                                    /* the primary can go away under a mode change */
        ok = hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pal, NULL) && bpp == 16 && w <= 4096 && h <= 2160;
        for (int y = 0; ok && y < h; y++) memcpy(raw + (size_t)y * w, px + (size_t)y * pitch, (size_t)w * 2);
        mach_leave();
        if (!ok) continue;
        uint32_t sum = checksum((const uint8_t *)raw, w, h, w * 2, 16);
        for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
            uint16_t p = raw[i];
            uint32_t r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
            frame[i] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
        }
        pthread_mutex_lock(&g_rec_lock);
        if (!g_ffmpeg && g_recorded) { pthread_mutex_unlock(&g_rec_lock); return NULL; }   /* closed */
        if (!g_ffmpeg) {
            char cmd[PATH_MAX + 256];
            int k = (w + 1279) / 1280;
            rec_w = (w / k) & ~1, rec_h = (h / k) & ~1;
            snprintf(cmd, sizeof cmd, "ffmpeg -y -loglevel error -f rawvideo -pix_fmt bgr0 -s %dx%d -r 30 -i - "
                     "-c:v libx264 -pix_fmt yuv420p '%s'", rec_w, rec_h, g_record);
            g_ffmpeg = popen(cmd, "w");
            fprintf(stderr, "[record] %dx%d -> %s\n", rec_w, rec_h, g_record);
            if (!g_ffmpeg) { pthread_mutex_unlock(&g_rec_lock); return NULL; }
        }
        if (g_recorded % 100 == 0)
            fprintf(stderr, "[record] frame %ld checksum %08X game frame %u\n", g_recorded, sum, MEM32(RA2_GAME_FRAME_VA));
        int fw = rec_w, fh = (int)((long long)rec_w * h / w);
        if (fh > rec_h) fh = rec_h, fw = (int)((long long)rec_h * w / h);
        int ox = (rec_w - fw) / 2, oy = (rec_h - fh) / 2;
        for (int y = 0; y < rec_h; y++) {
            memset(row, 0, (size_t)rec_w * 4);
            if (y >= oy && y < oy + fh) {
                const uint32_t *src = frame + (size_t)((y - oy) * h / fh) * w;
                for (int x = 0; x < fw; x++) row[ox + x] = src[x * w / fw];
            }
            fwrite(row, 4, (size_t)rec_w, g_ffmpeg);
        }
        if (ferror(g_ffmpeg)) {                          /* no ffmpeg, or it stopped: the run goes on unrecorded */
            fprintf(stderr, "[record] ffmpeg is not taking frames: not recording\n");
            pclose(g_ffmpeg);
            g_ffmpeg = NULL;
            pthread_mutex_unlock(&g_rec_lock);
            return NULL;
        }
        pthread_mutex_unlock(&g_rec_lock);
        if (++g_recorded == g_record_frames) {
            record_close();
            hle_exit(0);
        }
    }
}

/* Quit from the window's close button, Cmd+Q or the Dock is SDL_QUIT, which
 * the presenter turns into WM_CLOSE for the game. The game closes its menu on
 * that and spins without pumping, and never exits, so the process stayed in
 * the Dock. The game gets a moment to exit on its own; then the process goes. */
#define QUIT_GRACE_S 3
static void *quit_grace(void *arg) {
    (void)arg;
    sleep(QUIT_GRACE_S);
    fprintf(stderr, "[host] quit: the game did not exit in %d s, leaving\n", QUIT_GRACE_S);
    hle_exit(0);
    return NULL;
}
static int quit_watch(void *ud, SDL_Event *e) {
    static int once;
    (void)ud;
    if (e->type == SDL_QUIT && !once++) {
        pthread_t t;
        pthread_create(&t, NULL, quit_grace, NULL);
        pthread_detach(t);
    }
    return 1;
}

/* The cursor, as on Windows (src/runtime/host.c, host_menu_cursor): the menus
 * are Win32 dialogs and use the Windows cursor the game sets; in a battle the
 * mouse is captured (WWMouseClass's +0x10 byte) and the game draws its own. */
#ifdef RA2_TARGET_GAME
#define RA2_MOUSE_VA 0x00B2AF5Cu   /* the mouse object (WWMouseClass), set by its constructor */
#else
#define RA2_MOUSE_VA 0x00B78164u
#endif
#ifdef RA2_TARGET_GAME
/* Let the game finish composing a frame even when a blocking screen update
 * consumes an entire refresh interval (e.g. a software-rendered desktop). */
static void (*show_primary)(void);
static void show_primary_paced(void) {
    static _Thread_local uint32_t last_slow;
    uint32_t start = hle_ticks_ms();
    if (last_slow && start - last_slow < 15 && !hle_dd_flipping()) return;
    show_primary();
    uint32_t end = hle_ticks_ms();
    if (end - start >= 12) last_slow = end;
}

#endif

#if RA2_LINUX_MOTION
static pthread_t motion_guest;
static int battle_tick(void);
#endif

static int menus_use_windows_cursor(void) {
    uint32_t mouse = MEM32(RA2_MOUSE_VA);
    int game_draws_cursor = mouse && MEM8(mouse + 0x10);
    return !game_draws_cursor;
}
#if RA2_LINUX_MOTION
int ra2_battle_view_visible(void) {
    return MEM8(0xA40D0B) && !menus_use_windows_cursor();
}
int ra2_zoom_battle_active(void) {
    return ra2_battle_view_visible() && !hle_screen_menu_open();
}
#endif


/* Without a recording, the same checksum lines at the same rate, from the
 * pump; and --dump-frames writes those frames as BMPs. */
static void frame_pump(void) {
    static int watching;
    if (!watching && SDL_WasInit(SDL_INIT_EVENTS)) { SDL_AddEventWatch(quit_watch, NULL); watching = 1; }
    static uint32_t next;
    const uint8_t *px;
    const uint32_t *pal;
    int w, h, pitch, bpp;
#if RA2_LINUX_MOTION
    if (ra2_screen_motion_active()) {
        if (pthread_equal(pthread_self(), motion_guest)) {
            int tick = battle_tick();
            if (tick >= 0) ra2_screen_motion_capture((unsigned)tick);
        }
    } else
#endif
        hle_screen_pump();
#ifdef RA2_TARGET_GAME
    extern void menu_zoom_pump(int);
    if (!g_headless) menu_zoom_pump(!menus_use_windows_cursor());
#endif
    uint32_t now = hle_ticks_ms();
    /* Headless with HD voxels: the presenter's 2x picture at its pace, thrown
     * away, so hdvox.c counts any with the units at 1x (playtest hd-scroll). */
    static int probe = -1;
    static uint32_t probed;
    static uint32_t *probe_px;
    if (probe < 0) probe = g_headless && ra2_vox_hd_on;
    if (probe && now - probed >= 15 && hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pal, NULL) && bpp == 16) {
        int n = ra2_vox_scale();
        if (!probe_px) probe_px = malloc((size_t)4096 * 2160 * 4);
        if (probe_px && ra2_vox_hd_show && (size_t)w * n * h * n <= (size_t)4096 * 2160)   /* the Nx frame fits */
            hdvox_compose(px, pitch, w, h, probe_px, n);
        probed = now;
    }
    if ((int32_t)(now - next) < 0 || !hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pal, NULL)) return;
    next = now + 3333;
    if (!g_record)
        fprintf(stderr, "[record] frame %ld checksum %08X game frame %u\n", g_shown * 100, checksum(px, w, h, pitch, bpp),
                MEM32(RA2_GAME_FRAME_VA));
    if (g_dump_dir) dump_bmp(px, w, h, pitch, bpp, g_shown);
    g_shown++;
}

/* The presenter's settings, in ra2.ini beside this program, as the Windows
 * build keeps them beside ra2.exe: [present] scale, bars, fullscreen; and
 * [mods] active, the mod last played (mods.c). */
static char g_ini[PATH_MAX];
static void ini_path(void) {
    if (!hle_exe_path(g_ini, sizeof g_ini - 8)) { g_ini[0] = 0; return; }
    char *slash = strrchr(g_ini, '/');
    strcpy(slash ? slash + 1 : g_ini, "ra2.ini");
}
static char g_saved_scale[32] = "sharp", g_saved_mod[128];
static int g_saved_bars = 1, g_saved_full, g_saved_hd = -1, g_saved_aa = -1;   /* -1: hdvoxels not in ra2.ini */
static void settings_load(char *scale, size_t n, int *bars, int *full) {
    FILE *f = g_ini[0] ? fopen(g_ini, "r") : NULL;
    char line[256];
    int in = 0;
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') { in = !strcasecmp(line, "[present]") ? 1 : !strcasecmp(line, "[mods]") ? 2 : 0; continue; }
        char *eq = strchr(line, '=');
        if (!in || !eq) continue;
        *eq = 0;
        if (in == 2) { if (!strcasecmp(line, "active")) snprintf(g_saved_mod, sizeof g_saved_mod, "%s", eq + 1); }
        else if (!strcasecmp(line, "battlezoom")) menu_load_zoom(atoi(eq + 1));
#if RA2_LINUX_MOTION
        else if (!strcasecmp(line, "uiscale")) menu_load_ui_scale(atoi(eq + 1));
        else if (!strcasecmp(line, "supersampling")) menu_load_samples(atoi(eq + 1));
        else if (!strcasecmp(line, "zoomin") || !strcasecmp(line, "zoomout")) {
            extern void menu_zoom_bind_load(int, const char *);
            menu_zoom_bind_load(!strcasecmp(line, "zoomout"), eq + 1);
        }
#endif
        else if (!strcasecmp(line, "scale")) snprintf(scale, n, "%s", eq + 1);
        else if (!strcasecmp(line, "bars")) *bars = strcasecmp(eq + 1, "black") != 0;
        else if (!strcasecmp(line, "fullscreen")) *full = atoi(eq + 1);
        else if (!strcasecmp(line, "hdvox_aa")) g_saved_aa = atoi(eq + 1) != 0;
        else if (!strcasecmp(line, "hdvoxels")) {         /* 0 off, 2 or 3 the scale; legacy 1 = 2x */
            int v = atoi(eq + 1);
            g_saved_hd = v == 1 ? 2 : v;
        }
    }
    if (f) fclose(f);
}
static void settings_save(const char *scale, int bars, int full) {
    snprintf(g_saved_scale, sizeof g_saved_scale, "%s", scale);
    g_saved_bars = bars, g_saved_full = full;
    FILE *f = g_ini[0] ? fopen(g_ini, "w") : NULL;
    if (!f) return;
    fprintf(f, "[present]\nscale=%s\nbars=%s\nfullscreen=%d\n", scale, bars ? "blur" : "black", full);
    fprintf(f, "battlezoom=%d\n", menu_zoom());
#if RA2_LINUX_MOTION
    fprintf(f, "uiscale=%d\n", menu_ui_scale());
    fprintf(f, "supersampling=%d\n", menu_samples());
    extern void menu_zoom_bind_save(FILE *);
    menu_zoom_bind_save(f);
#endif
    if (ra2_vox_hd_on) fprintf(f, "hdvoxels=%d\nhdvox_aa=%d\n", ra2_vox_hd_show ? ra2_vox_scale() : 0, ra2_vox_aa);
    fprintf(f, "[mods]\nactive=%s\n", mods_active());
    fclose(f);
}
static void settings_save_mod(void) { settings_save(g_saved_scale, g_saved_bars, g_saved_full); }
static void settings_save_now(void) {           /* the F10 menu changed one */
    int bars, full;
    const char *scale = hle_screen_settings(&bars, &full);
    settings_save(scale, bars, full);
}

static uint32_t exe_stamp(const char *path) {
    uint8_t head[4096] = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(head, 1, sizeof head, f);
    fclose(f);
    uint32_t nt = n >= 0x40 ? *(const uint32_t *)(head + 0x3C) : 0;
    return nt && nt < sizeof head - 12 ? *(const uint32_t *)(head + nt + 8) : 0;
}

#if RA2_LINUX_MOTION
static int battle_tick(void) {
    if (menus_use_windows_cursor()) return -1;
    if (last_bink_copy && hle_ticks_ms() - last_bink_copy < 200) return -1;
    return (int)(MEM32(RA2_GAME_FRAME_VA) & INT32_MAX);
}

static void *run_guest(void *unused) {
    (void)unused;
    motion_guest = pthread_self();
    static uint8_t alt[1 << 16];
    stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
    sigaltstack(&ss, NULL);
    hle_mark_main_thread();
    hle_exit((int)hle_call_guest(ra2_entry_va, 0, NULL));
    return NULL;
}
#endif

#ifdef RA2_TARGET_GAME
static void load_recomp_serial(void) {
    FILE *file = fopen(".recomp-ra2.reg", "r");
    if (!file) return;
    char line[256];
    const char prefix[] = "\"Serial\"=\"";
    while (fgets(line, sizeof line, file)) {
        if (strncmp(line, prefix, sizeof prefix - 1) != 0) continue;
        char *serial = line + sizeof prefix - 1;
        size_t digits = strspn(serial, "0123456789");
        if (digits >= 10 && digits <= 32 && serial[digits] == '"') {
            serial[digits] = 0;
            hle_reg_set_string(0x80000002u, "Software\\Westwood\\Red Alert 2", "Serial", serial);
            break;
        }
    }
    fclose(file);
}
#endif

int main(int argc, char **argv) {
    const char *game = "game";
    int run = 0;
#if RA2_LINUX_MOTION
    int motion_limit = -1;
#endif
    setvbuf(stderr, NULL, _IONBF, 0);
    /* --args FILE: more arguments, whitespace-separated, # to the end of a
     * line a comment (tools/lan's scripts), as the Windows host reads them. */
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--args")) continue;
        static char text[16384];
        static char *av[512];
        FILE *f = fopen(argv[i + 1], "rb");
        if (!f) { fprintf(stderr, "cannot read --args %s\n", argv[i + 1]); return 1; }
        size_t n = fread(text, 1, sizeof text - 1, f);
        fclose(f);
        text[n] = 0;
        int ac = 0;
        for (int k = 0; k < argc && ac < 500; k++) if (k != i && k != i + 1) av[ac++] = argv[k];
        for (char *p = text; *p && ac < 511;) {
            while (*p && strchr(" \t\r\n", *p)) p++;
            if (*p == '#') { while (*p && *p != '\n') p++; continue; }
            if (!*p) break;
            av[ac++] = p;
            while (*p && !strchr(" \t\r\n", *p)) p++;
            if (*p) *p++ = 0;
        }
        argc = ac, argv = av;
        break;
    }
    for (int i = 1; i < argc; i++) {
        int n = script_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (!strcmp(argv[i], "--run")) run = 1;
        else if (!strcmp(argv[i], "--headless")) g_headless = 1;
#if RA2_LINUX_MOTION
        else if (!strcmp(argv[i], "--motion")) motion_limit = -1;
        else if (!strcmp(argv[i], "--no-motion")) motion_limit = 0;
        else if (!strcmp(argv[i], "--motion-fps") && i + 1 < argc) {
            char *end;
            const char *value = argv[++i];
            long limit = strtol(value, &end, 10);
            if (*end || limit < 30 || limit > 360) {
                fprintf(stderr, "--motion-fps expects a rate from 30 to 360\n");
                return 1;
            }
            motion_limit = (int)limit;
        }
#endif
        else if (!strcmp(argv[i], "--fullscreen")) g_fullscreen = 1;
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) g_scale = argv[++i];
        else if (!strcmp(argv[i], "--debuglog")) g_debuglog = 1;
        else if (!strcmp(argv[i], "--mute")) hle_dsound_set_master(0.0f);
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--mod") && i + 1 < argc) g_mod = argv[++i];
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--trace")) win32hle_trace = 1;
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) {
            static char path[PATH_MAX];                  /* absolute: the run chdirs into the game folder */
            const char *p = argv[++i];
            if (p[0] == '/') snprintf(path, sizeof path, "%s", p);
            else { char cwd[PATH_MAX]; snprintf(path, sizeof path, "%s/%s", getcwd(cwd, sizeof cwd) ? cwd : ".", p); }
            g_record = path;
        }
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) g_record_frames = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--hd-scale") && i + 1 < argc) ra2_vox_set_scale(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--hd-voxels")) hdvox_configure(1, NULL);
        else if (!strcmp(argv[i], "--hd-voxels-dump") && i + 1 < argc) {
            static char dir[PATH_MAX];               /* absolute: the run chdirs into the game folder */
            const char *p = argv[++i];
            if (p[0] == '/') snprintf(dir, sizeof dir, "%s", p);
            else { char cwd[PATH_MAX]; snprintf(dir, sizeof dir, "%s/%s", getcwd(cwd, sizeof cwd) ? cwd : ".", p); }
            hdvox_configure(1, dir);
        }
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) i++;   /* the Windows host's: here it is the game folder's Game.exe */
        else if (!strcmp(argv[i], "--dump-frames") && i + 1 < argc) {
            static char dir[PATH_MAX];
            if (!realpath(argv[++i], dir)) { fprintf(stderr, "no folder %s\n", argv[i]); return 1; }
            g_dump_dir = dir;                /* the run chdirs into the game folder */
        }
        else {
            printf("usage: ra2 [--run] [--headless | --fullscreen] [--motion | --no-motion | --motion-fps N (Linux RA2)] [--scale sharp|smooth|crt|nearest|integer] [--game DIR] [--mod NAME|none] [--debuglog] [--mute] [--watchdog S] [--trace] [--dump-frames DIR] [--record out.mp4] [--frames N] [--hd-voxels] [--hd-scale 2|3] [--hd-voxels-dump DIR]\n"
                   "           [--press DLG:CTRL@s] [--select DLG:CTRL=N@s] [--waitlog TEXT@s] [--move|--click x,y@s]\n"
                   "           [--key [c][s][a]+vk@s] [--wait VA@s] [--drag x1,y1,x2,y2@s]\n");
            return !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h") ? 0 : 1;
        }
    }
    char game_full[PATH_MAX], exe_host[PATH_MAX + 16];
    if (!realpath(game, game_full)) { fprintf(stderr, "no game folder at %s\n", game); return 1; }
    hle_set_drive('C', game_full);
    if (!hle_host_path("C:\\" RA2_EXE_NAME, exe_host, sizeof exe_host)) {
        fprintf(stderr, "no " RA2_EXE_NAME " in %s\n", game_full);
        return 1;
    }
    uint32_t stamp = exe_stamp(exe_host);
    if (stamp != RA2_EXE_STAMP) {
        fprintf(stderr, "%s is not the build this host was lifted from (PE timestamp 0x%08X, wanted 0x%08X). "
                "Lift and build from the Steam release's " RA2_EXE_NAME " (README, Getting Started).\n", exe_host, stamp, RA2_EXE_STAMP);
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);           /* a recorder whose ffmpeg went away gets an error, not a signal */
    {   /* faults report on their own stack: a guest stack overflow is one */
        static uint8_t alt[1 << 16];
        stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt };
        sigaltstack(&ss, NULL);
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_fault;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigaction(SIGSEGV, &sa, NULL);
        sigaction(SIGBUS, &sa, NULL);
        sigaction(SIGFPE, &sa, NULL);
        sigaction(SIGILL, &sa, NULL);
    }

    win32hle_register(g_ra2_shims);    /* first: the game's own answers win */
#ifdef RA2_TARGET_GAME
    register_paint_queue_shim();
#endif
#if defined(RA2_TARGET_GAME) && !defined(__EMSCRIPTEN__)
    register_bink_shims();
#endif
    recomp_host_init();
    hle_com_register_class(CLSID_Blowfish, ra2_blowfish_create);
#ifdef __APPLE__
    printf(RA2_TITLE " recomp host (native macOS)\n  lifted functions in dispatch: %u\n", recomp_dispatch_count);
#else
    printf(RA2_TITLE " recomp host (native Linux)\n  lifted functions in dispatch: %u\n", recomp_dispatch_count);
#endif

    pe_image img;
    if (recomp_pe_map(exe_host, &img) != 0 || img.base != RA2_IMAGE_BASE) {
        fprintf(stderr, "cannot map %s at 0x%08X\n", exe_host, RA2_IMAGE_BASE);
        return 1;
    }
#ifdef RA2_TARGET_GAME
    simplify_resolution_label();
#endif
    hle_module_add("C:\\" RA2_EXE_NAME, img.base, img.resource_rva, img.resource_size, 1);
    int unresolved = recomp_pe_bind(&img, hle_resolve_or_stub);
    printf("  mapped %s: 0x%08X-0x%08X, %d imports not implemented yet\n", exe_host, img.base, img.base + img.span, unresolved);
    char cd_marker[PATH_MAX + 20];
    snprintf(cd_marker, sizeof cd_marker, "%s/.recomp-cd.json", game_full);
    hle_set_command_line(access(cd_marker, F_OK) == 0
                         ? "\"C:\\" RA2_EXE_NAME "\" -CD."
                         : "\"C:\\" RA2_EXE_NAME "\"");

    if (!run) {
        printf("\n(dry run: image mapped and bound; --run enters 0x%08X)\n", ra2_entry_va);
        return 0;
    }
    hdart_open();
    if (chdir(game_full) != 0) { fprintf(stderr, "cannot enter %s\n", game_full); return 1; }
#ifdef RA2_TARGET_GAME
    load_recomp_serial();
#endif
    {   /* ra2.ini, then the command line */
        char scale[32] = "sharp";
        int bars = 1, full = !g_headless;
        ini_path();
        settings_load(scale, sizeof scale, &bars, &full);
        snprintf(g_saved_scale, sizeof g_saved_scale, "%s", scale);
        g_saved_bars = bars, g_saved_full = full;
        if (g_scale) snprintf(scale, sizeof scale, "%s", g_scale);
        if (g_fullscreen >= 0) full = g_fullscreen;
        if (!hle_screen_scale(scale)) fprintf(stderr, "[host] no scaling \"%s\": sharp, smooth, crt, nearest or integer\n", scale);
        hle_screen_bars(bars);
        hle_screen_settings_hook = settings_save;
        hle_screen_cursor_hook = menus_use_windows_cursor;
        if (hle_screen_open(RA2_TITLE, full, g_headless) != 0) return 1;
#ifdef RA2_TARGET_GAME
        if (!g_headless && hle_dd_primary_hook) {
            show_primary = hle_dd_primary_hook;
            hle_dd_primary_hook = show_primary_paced;
        }
#endif
        mods_start(game_full, g_mod, g_saved_mod, argc, argv, settings_save_mod);
        /* In a window, HD vehicles are F10's to switch, off unless ra2.ini or
         * --hd-voxels says on: the machinery stays on for the whole run, so
         * the game's voxel caches never fill (hdvox.h, issue #8). */
        if (!g_headless) {
            if (!ra2_vox_hd_on) ra2_vox_hd_show = g_saved_hd > 0;
            if (g_saved_hd >= 2) ra2_vox_set_scale(g_saved_hd);   /* the scale ra2.ini remembered */
            if (g_saved_aa >= 0) ra2_vox_aa = g_saved_aa;
            ra2_vox_hd_on = 1;
            menu_start(settings_save_now);
        }
    }
    hle_set_pump_hook(frame_pump);
    hle_screen_overlay_hook = overlay_hd;      /* the window: 1x base + 2x overlay */
    hle_on_exit = on_exit_close;
    if (g_record) {
        pthread_t t;
        pthread_create(&t, NULL, recorder, NULL);
        pthread_detach(t);
    }
    script_start();
    if (g_watchdog_s) {
        pthread_t t;
        pthread_create(&t, NULL, watchdog, NULL);
        pthread_detach(t);
    }
    printf("  entering 0x%08X\n\n", ra2_entry_va);
    fflush(stdout);
#if RA2_LINUX_MOTION
    if (!g_headless && motion_limit) {
        pthread_t guest;
        if (ra2_screen_motion_start(motion_limit)) {
            if (pthread_create(&guest, NULL, run_guest, NULL) != 0) {
                fprintf(stderr, "[motion] could not start the game thread\n");
                return 1;
            }
            if (motion_limit < 0) fprintf(stderr, "[motion] independent display, vsync\n");
            else fprintf(stderr, "[motion] independent display, cap %d fps\n", motion_limit);
            ra2_screen_motion_loop(battle_tick);
        } else {
            fprintf(stderr, "[motion] no compatible accelerated renderer, using the original display path\n");
        }
    }
#endif
    uint32_t rc = hle_call_guest(ra2_entry_va, 0, NULL);
    printf("\nentry returned eax=%08X\n", rc);
    hle_exit((int)rc);
    return 0;
}

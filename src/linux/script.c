/*
 * Scripted input for headless runs on the native Linux host: the Windows
 * host's grammar (src/runtime/input.c, docs/testing.md), so tools/playtest.py
 * drives both with the same cases.
 *
 *   --press DLG:CTRL@s   press control CTRL of menu dialog DLG, once DLG is open
 *   --select DLG:CTRL=N@s  pick item N of a list or combo box (a slider's position)
 *   --waitlog TEXT@s     hold until the game's debug log prints a line with TEXT
 *   --move x,y@s  --click [c][s][a]+x,y@s  --key [c][s][a]+vk@s  --wait VA@s
 *   --uclick x,y@s  a click as the mouse gives it: to the window under the
 *                   point (user32's hit test and capture), as screen.c does
 *   --drag x1,y1,x2,y2@s   --rdrag x1,y1,x2,y2@s (right button, held 1 s at the end)
 *
 * s is seconds after the main menu's dialog (0xE2) opened; events run in time order on their
 * own thread, and a wait moves every later event back by however long it
 * took. Input is posted as messages to the game's windows, and the key and
 * cursor state its GetKeyState and GetCursorPos read is the script's. Every
 * touch of the window manager is made holding the machine (mach_enter), as
 * the game's own threads do.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <pthread.h>
#include "win32hle.h"

#define WM_COMMAND     0x0111u
#define WM_HSCROLL     0x0114u
#define WM_VSCROLL     0x0115u
#define WM_KEYDOWN     0x0100u
#define WM_KEYUP       0x0101u
#define WM_MOUSEMOVE   0x0200u
#define WM_LBUTTONDOWN 0x0201u
#define WM_LBUTTONUP   0x0202u
#define MK_LBUTTON     1u
#define WM_RBUTTONDOWN 0x0204u
#define WM_RBUTTONUP   0x0205u
#define MK_RBUTTON     2u

typedef struct { char kind; int x, y, mods; double t; char text[64]; } ev_t;
#define MAX_EV 256
static ev_t g_ev[MAX_EV];
static int g_nev;

static uint32_t now_ms(void) { return hle_ticks_ms(); }
static void sleep_ms(uint32_t ms) { usleep(ms * 1000u); }

int script_arg(int argc, char **argv, int i) {
    if (i + 1 >= argc || g_nev >= MAX_EV) return 0;
    ev_t e;
    memset(&e, 0, sizeof e);
    const char *a = argv[i + 1];
    if (!strcmp(argv[i], "--move") || !strcmp(argv[i], "--click")) {
        const char *plus = strchr(a, '+');
        if (plus) {
            for (const char *m = a; m < plus; m++) e.mods |= *m == 'c' ? 1 : *m == 's' ? 2 : *m == 'a' ? 4 : 0;
            a = plus + 1;
        }
        if (sscanf(a, "%d,%d@%lf", &e.x, &e.y, &e.t) != 3) return 0;
        e.kind = argv[i][2];
    } else if (!strcmp(argv[i], "--uclick")) {
        if (sscanf(a, "%d,%d@%lf", &e.x, &e.y, &e.t) != 3) return 0;
        e.kind = 'u';
    } else if (!strcmp(argv[i], "--drag") || !strcmp(argv[i], "--rdrag")) {
        int x2, y2;
        if (sscanf(a, "%d,%d,%d,%d@%lf", &e.x, &e.y, &x2, &y2, &e.t) != 5) return 0;
        e.mods = x2 << 16 | (y2 & 0xFFFF);
        e.kind = argv[i][2];                             /* 'd' or 'r' */
    } else if (!strcmp(argv[i], "--press")) {
        if (sscanf(a, "%i:%i@%lf", &e.x, &e.y, &e.t) != 3) return 0;
        e.kind = 'p';
    } else if (!strcmp(argv[i], "--select")) {
        int n;
        if (sscanf(a, "%i:%i=%d@%lf", &e.x, &e.y, &n, &e.t) != 4) return 0;
        e.y |= n << 16;
        e.kind = 's';
    } else if (!strcmp(argv[i], "--waitlog")) {
        const char *at = strrchr(a, '@');
        if (!at || at - a >= (int)sizeof e.text || sscanf(at + 1, "%lf", &e.t) != 1) return 0;
        memcpy(e.text, a, (size_t)(at - a));
        e.kind = 'l';
    } else if (!strcmp(argv[i], "--wait")) {
        if (sscanf(a, "%i@%lf", &e.x, &e.t) != 2) return 0;
        e.kind = 'w';
    } else if (!strcmp(argv[i], "--key")) {
        const char *plus = strchr(a, '+');
        if (plus) {
            for (const char *m = a; m < plus; m++) e.y |= *m == 'c' ? 1 : *m == 's' ? 2 : *m == 'a' ? 4 : 0;
            a = plus + 1;
        }
        if (sscanf(a, "%i@%lf", &e.x, &e.t) != 2) return 0;
        e.kind = 'k';
    } else {
        return 0;
    }
    g_ev[g_nev++] = e;
    return 2;
}
int script_active(void) { return g_nev > 0; }

/* ---- dialogs: what is open, by resource ID ---- */
#define MAX_DLG 32
static struct { uint32_t h; int id; } g_dlg[MAX_DLG];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_dialogs_opened;
static volatile int g_menu_open;                 /* the main menu (0xE2) has opened: the script's clock starts */
static volatile uint32_t g_main_menu;            /* its window, the last time it opened */
static uint32_t g_t0;

/* user32's dialog hook: on the game's thread, holding the machine */
#include "recomp_target.h"
#if defined(RA2_TARGET_GAME) && defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "motion.h"
#endif
#ifdef RA2_TARGET_GAME
static void place_display_button(uint32_t h, uint32_t id);
#endif
static void dialog_created(uint32_t h, uint32_t id) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_DLG; i++)
        if (!g_dlg[i].h || !hle_is_window(g_dlg[i].h)) { g_dlg[i].h = h, g_dlg[i].id = (int)id; break; }
    pthread_mutex_unlock(&g_lock);
    __sync_fetch_and_add(&g_dialogs_opened, 1);
#ifdef RA2_TARGET_GAME
    place_display_button(h,id);
#endif
    fprintf(stderr, "[dialog] open 0x%X\n", id);
    if (id == 0xE2 && !__sync_lock_test_and_set(&g_menu_open, 1)) g_t0 = now_ms();
    if (id == 0xE2) g_main_menu = h;
}

/* Whether the main menu is up: nothing to lose by restarting (mods.c). */
int script_at_main_menu(void) { return g_main_menu && hle_is_window(g_main_menu); }
static uint32_t find_dialog(int id) {
    uint32_t h = 0;
    mach_enter();
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_DLG && !h; i++)
        if (g_dlg[i].id == id && g_dlg[i].h && hle_is_window(g_dlg[i].h)) h = g_dlg[i].h;
    pthread_mutex_unlock(&g_lock);
    mach_leave();
    return h;
}
static void *dialog_poller(void *unused) {
    (void)unused;
    for (;;) {
        sleep_ms(100);
        mach_enter();
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_DLG; i++)
            if (g_dlg[i].h && !hle_is_window(g_dlg[i].h)) {
                fprintf(stderr, "[dialog] closed 0x%X\n", g_dlg[i].id);
                g_dlg[i].h = 0;
            }
        pthread_mutex_unlock(&g_lock);
        mach_leave();
    }
    return NULL;
}

/* ---- the game's debug log ---- */
#define RING 64
static struct { uint32_t t; char s[160]; } g_ring[RING];
static volatile int g_ring_n;
static uint32_t g_step_t0;
static const char *volatile g_want_log;
static volatile int g_saw_log;

void script_log_line(const char *line) {
    pthread_mutex_lock(&g_lock);
    int k = g_ring_n++;
    g_ring[k % RING].t = now_ms();
    snprintf(g_ring[k % RING].s, sizeof g_ring[0].s, "%s", line);
    const char *w = g_want_log;
    if (w && strstr(line, w)) g_saw_log = 1;
    pthread_mutex_unlock(&g_lock);
}
static int seen_since(const char *text, uint32_t since) {
    int found = 0;
    pthread_mutex_lock(&g_lock);
    for (int k = g_ring_n - 1; k >= 0 && k >= g_ring_n - RING && !found; k--)
        if ((int32_t)(g_ring[k % RING].t - since) >= 0 && strstr(g_ring[k % RING].s, text)) found = 1;
    pthread_mutex_unlock(&g_lock);
    return found;
}

/* ---- posting ---- */
static uint32_t game_window(void) { mach_enter(); uint32_t h = hle_first_hwnd(); mach_leave(); return h; }
static void post(uint32_t h, uint32_t m, uint32_t w, uint32_t l) { mach_enter(); hle_post_message(h, m, w, l); mach_leave(); }
static void key_state(uint32_t vk, int down) { mach_enter(); hle_input_key_state(vk, down); mach_leave(); }
static void cursor(int x, int y) { mach_enter(); hle_input_cursor(x, y); mach_leave(); }
static uint32_t lp_of(int x, int y) { return (uint32_t)(y & 0xFFFF) << 16 | (uint32_t)(x & 0xFFFF); }

/* until the game has read the left button twice more, up to 1 s */
static void lb_seen(void) {
    int r0 = hle_lbutton_reads;
    for (int i = 0; i < 40 && hle_lbutton_reads - r0 < 2; i++) sleep_ms(25);
}
/* held until the game has seen it down, then up */
static void click(uint32_t h, uint32_t lp) {
    key_state(1, 1);
    post(h, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    sleep_ms(250);
    lb_seen();
    post(h, WM_LBUTTONUP, 0, lp);
    key_state(1, 0);
    lb_seen();
}

/* press(): the button's own button-up taken off the queue, and its BN_CLICKED */
static volatile uint32_t g_watch_btn;
static volatile int g_watch_ctrl, g_watch_up, g_watch_cmd;
#ifdef RA2_TARGET_GAME
typedef uint32_t display_window;
#include "display_buttons.h"
extern uint32_t hle_create_window(uint32_t, const char *, const char *, uint32_t,
    int, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t);

static display_window display_child(display_window h,int id) { return hle_dialog_item(h,id); }
static display_rect display_bounds(display_window h) {
    int l=0,t=0,r=0,b=0;
    hle_window_screen_rect(h,&l,&t,&r,&b);
    return (display_rect){l,t,r-l,b-t};
}
static display_window display_relative(display_window h,int first) {
    uint32_t args[] = {h, first ? 5 : 2}; /* GW_CHILD / GW_HWNDNEXT */
    return hle_call_guest(hle_resolve("GetWindow"),2,args);
}
static void display_create(display_window h,int id) {
    /* WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_OWNERDRAWFIXED | CBS_DROPDOWNLIST */
    hle_create_window(4,"ComboBox","",0x50010213,0,0,180,148,h,id,0,0);
}
static void display_position(display_window h,display_rect r) {
    uint32_t args[] = {h,0,r.x,r.y,r.w,r.h,0x14};
    hle_call_guest(hle_resolve("SetWindowPos"),7,args);
}
static void display_add_choice(display_window h,const char *label) {
    uint32_t mark = hle_scratch_mark();
    hle_send(h,WW_COMBO_APPEND,0,hle_scratch_copy(label,strlen(label)+1));
    hle_scratch_release(mark);
}
static int display_combo_message(display_window h,unsigned message,unsigned value) {
    return (int32_t)hle_send(h,message,value,0);
}
/* The original window procedure forwards WM_COMMAND through several
 * subclasses. Consume our IDs at the outermost window procedure. */
static struct { uint32_t hwnd, previous; } display_procs[MAX_DLG];
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#define RA2_ZOOM_DIALOG 1
enum { KEYBOARD_DIALOG = 0xA3, KEYBOARD_CATEGORY = 1223,
       KEYBOARD_DESCRIPTION_BOX = 1769, KEYBOARD_DESCRIPTION_TEXT = 1227, KEYBOARD_RESET = 1232 };
extern void menu_keyboard_dialog(uint32_t);
extern void menu_zoom_restore_defaults(void);
static uint32_t keyboard_window, category_popup;
static display_rect category_rect;
static struct {
    uint32_t surface;
    uint16_t *pixels;
    size_t capacity;
} category_backdrop[4];

static void keyboard_category_backdrop(uint32_t popup, int save) {
    /* ComboDropWin draws into AlternateSurface before the dialog's blit. */
    static const uint32_t layers[] = {0x00839950u, 0x00839954u, 0x00839958u, 0x00839964u};
    if (save) category_rect = display_bounds(popup);
    display_rect box = category_rect;
    if (box.x < 0 || box.y < 0 || box.w < 1 || box.h < 1 || box.w > 800 || box.h > 600) return;
    for (size_t i = 0; i < sizeof layers / sizeof *layers; ++i) {
        uint32_t layer = MEM32(layers[i]);
        uint32_t object = layer ? MEM32(layer + 0x1C) : 0;
        if (save) category_backdrop[i].surface = 0;
        else if (object != category_backdrop[i].surface) continue;
        uint8_t *base;
        int w,h,pitch,bpp;
        if (!object || !hle_dd_surface_pixels(object,&base,&w,&h,&pitch,&bpp) || bpp != 16 ||
            box.x + box.w > w || box.y + box.h > h) continue;
        size_t count = (size_t)box.w * box.h;
        if (save && count > category_backdrop[i].capacity) {
            uint16_t *data = realloc(category_backdrop[i].pixels,count * sizeof *data);
            if (!data) continue;
            category_backdrop[i].pixels = data;
            category_backdrop[i].capacity = count;
        }
        for (int y = 0; y < box.h; ++y) {
            uint8_t *row = base + (size_t)(box.y + y) * pitch + box.x * 2;
            uint16_t *saved = category_backdrop[i].pixels + (size_t)y * box.w;
            if (save) memcpy(saved,row,(size_t)box.w * 2);
            else memcpy(row,saved,(size_t)box.w * 2);
        }
        category_backdrop[i].surface = save ? object : 0;
    }
}

static void keyboard_description(uint32_t dialog, int show) {
    const int controls[] = { KEYBOARD_DESCRIPTION_BOX, KEYBOARD_DESCRIPTION_TEXT };
    for (size_t i = 0; i < sizeof controls / sizeof *controls; ++i) {
        uint32_t child = display_child(dialog, controls[i]);
        if (!child) continue;
        uint32_t args[] = {child,show ? 5u : 0u};
        hle_call_guest(hle_resolve("ShowWindow"),2,args);
    }
    if (show) {
        uint32_t args[] = {dialog,0,0,0x85}; /* invalidate, erase, include children */
        hle_call_guest(hle_resolve("RedrawWindow"),4,args);
    }
}
#endif

static void display_wndproc(void) {
    uint32_t args[4];
    for (int i=0;i<4;i++) args[i] = MEM32(g_esp + 4*(i+1));
    uint32_t result = 0;
    if (args[1] == WM_COMMAND && display_command(args[0],args[2],args[3])) result = 1;
    else {
        for (int i=0;i<MAX_DLG;i++) {
            if (display_procs[i].hwnd != args[0]) continue;
            uint32_t previous = display_procs[i].previous;
#if RA2_ZOOM_DIALOG
            int keyboard = args[0] == keyboard_window;
            unsigned command = args[2] & 0xFFFF, notification = args[2] >> 16;
#endif
            result = hle_call_guest(previous,4,args);
#if RA2_ZOOM_DIALOG
            if (keyboard && args[1] == WM_COMMAND && command == KEYBOARD_RESET && notification == 0)
                menu_zoom_restore_defaults();
            if (args[0] == keyboard_window && args[1] == 0x0082) {
                category_popup = keyboard_window = 0;
                menu_keyboard_dialog(0);
            }
#endif
            if (args[1] == 0x0082) display_procs[i].hwnd = 0; /* WM_NCDESTROY */
            break;
        }
    }
    g_eax = result;
    g_esp += 20;
}
static const win32hle_shim display_shims[] = {{"RA2DisplayWindowProc",display_wndproc},{NULL,NULL}};
static void place_display_button(uint32_t h,uint32_t id) {
    int display = display_dialog(id) && display_child(h, DISPLAY_FILTER);
    int keyboard = 0;
#if RA2_ZOOM_DIALOG
    keyboard = id == KEYBOARD_DIALOG && display_child(h, KEYBOARD_CATEGORY);
#endif
    if (display || keyboard) {
        for (int i=0;i<MAX_DLG;i++) {
            if (display_procs[i].hwnd && hle_is_window(display_procs[i].hwnd)) continue;
            uint32_t args[] = {h,(uint32_t)-4,hle_resolve("RA2DisplayWindowProc")};
            display_procs[i].previous = hle_call_guest(hle_resolve("SetWindowLongA"),3,args);
            display_procs[i].hwnd = h;
            break;
        }
        if (display) {
            display_layout(h,id);
            display_rect r = display_bounds(display_child(h, DISPLAY_FILTER));
            fprintf(stderr, "[display] filter in 0x%X at %d,%d %dx%d\n", id, r.x, r.y, r.w, r.h);
        }
#if RA2_ZOOM_DIALOG
        if (keyboard) {
            keyboard_window = h;
            menu_keyboard_dialog(h);
        }
#endif
    }
}
#endif
static void watch(uint32_t h, uint32_t m, uint32_t w, uint32_t l) {
#ifdef RA2_TARGET_GAME
#if RA2_ZOOM_DIALOG
    /* Westwood opens its own popup window and only sends a selection-change
     * notification. The description panel occupies the same part of the picture. */
    if (keyboard_window && m == 0x0018 && w && !strcasecmp(hle_window_class(h), "ComboDropWin")) {
        category_popup = h;
        keyboard_category_backdrop(h,1);
        keyboard_description(keyboard_window,0);
    } else if (keyboard_window && h == category_popup && ((m == 0x0018 && !w) || m == 0x0082)) {
        category_popup = 0;
        keyboard_category_backdrop(h,0);
        keyboard_description(keyboard_window,1);
    }
#endif
    if (m == 0x0110) {
        display_init(h);
    }
#endif
    if (!g_watch_btn) return;
    if (m == WM_LBUTTONUP && h == g_watch_btn) g_watch_up++;
    if (m == WM_COMMAND && l == g_watch_btn && (int)(w & 0xFFFF) == g_watch_ctrl && (w >> 16) == 0) g_watch_cmd++;
}

static const char *press(int dlg, int ctrl, int32_t *shift) {
    uint32_t w0 = now_ms(), d;
    while (!(d = find_dialog(dlg)) && now_ms() - w0 < 600000) sleep_ms(100);
    *shift += (int32_t)(now_ms() - w0);
    if (!d) return NULL;
    sleep_ms(1500);                                      /* the menus slide their buttons in */
    mach_enter();
    uint32_t c = hle_dialog_item(d, (uint32_t)ctrl);
    int l = 0, t = 0, r = 0, b = 0, ml = 0, mt = 0, mr, mb;
    uint32_t game = hle_first_hwnd(), target = c;
    if (c) {
        hle_window_screen_rect(c, &l, &t, &r, &b);
        hle_window_screen_rect(game, &ml, &mt, &mr, &mb);
        if (!strcasecmp(hle_window_class(c), "Static")) target = d;   /* statics pass clicks through */
    }
    mach_leave();
    if (!c) return "no such control";
    int mx = (l + r) / 2, my = (t + b) / 2, tl = 0, tt = 0, tr, tb;
    mach_enter();
    hle_window_screen_rect(target, &tl, &tt, &tr, &tb);
    mach_leave();
    uint32_t lp = lp_of(mx - tl, my - tt);
    cursor(mx - ml, my - mt);
    post(target, WM_MOUSEMOVE, 0, lp);
    sleep_ms(200);
    int opens = g_dialogs_opened;
    int up0 = g_watch_up, cmd0 = g_watch_cmd;
    g_watch_ctrl = ctrl;
    g_watch_btn = target;
    click(target, lp);
    const char *how = NULL;
    uint32_t t_up = 0;
    for (uint32_t t0 = now_ms(); !how; sleep_ms(100)) {
        if (!t_up && g_watch_up != up0) t_up = now_ms();
        mach_enter();
        int alive = hle_is_window(d);
        mach_leave();
        if (!alive || g_dialogs_opened != opens || g_watch_cmd != cmd0) how = "click";
        else if (!t_up && now_ms() - t0 > 120000) { how = "click, never taken"; mach_enter(); hle_queue_dump(); mach_leave(); }
        else if (t_up && now_ms() - t_up > 2000) {
            mach_enter();
            uint32_t parent = hle_window_parent(c);
            mach_leave();
            post(parent, WM_COMMAND, (uint32_t)ctrl, c);
            how = "BN_CLICKED";
        }
    }
    g_watch_btn = 0;
    return how;
}

static const char *select_item(int dlg, int ctrl, int n, int32_t *shift) {
    uint32_t w0 = now_ms(), d;
    while (!(d = find_dialog(dlg)) && now_ms() - w0 < 600000) sleep_ms(100);
    *shift += (int32_t)(now_ms() - w0);
    if (!d) return NULL;
    sleep_ms(1500);
    mach_enter();
    uint32_t c = hle_dialog_item(d, (uint32_t)ctrl);
    const char *how = "no such control";
    if (c) {
        const char *cls = hle_window_class(c);
        if (!strcasecmp(cls, "msctls_trackbar32")) {
            hle_send(c, 0x0405u, 1, (uint32_t)n);         /* TBM_SETPOS */
            hle_post_message(hle_window_parent(c), (hle_window_style(c) & 2u) ? WM_VSCROLL : WM_HSCROLL, 8u /* TB_ENDTRACK */, c);
            how = "slider";
        } else {
            int combo = !strcasecmp(cls, "ComboBox");
            hle_send(c, combo ? 0x014Eu : 0x0186u, (uint32_t)n, 0);   /* CB_ / LB_SETCURSEL */
            hle_post_message(d, WM_COMMAND, (uint32_t)ctrl | 1u << 16, c);   /* CBN_ / LBN_SELCHANGE */
            how = combo ? "combo" : "list";
        }
    }
    mach_leave();
    return how;
}

static int cmp_ev(const void *a, const void *b) {
    double d = ((const ev_t *)a)->t - ((const ev_t *)b)->t;
    return d < 0 ? -1 : d > 0;
}

static void *script(void *unused) {
    static const uint32_t mvk[] = { 0x11, 0x10, 0x12 };  /* Ctrl, Shift, Alt */
    (void)unused;
    while (!g_menu_open) sleep_ms(50);
    int32_t shift = 0;
    for (int i = 0; i < g_nev; i++) {
        ev_t *e = &g_ev[i];
        int32_t wait = (int32_t)(e->t * 1000) + shift - (int32_t)(now_ms() - g_t0);
        if (wait > 0) sleep_ms((uint32_t)wait);
        uint32_t prev_step = g_step_t0;
        g_step_t0 = now_ms();
        uint32_t h = game_window();
        if (e->kind == 'p') {
            const char *how = press(e->x, e->y, &shift);
            fprintf(stderr, "[input] %.1fs press 0x%X:%d -> %s\n", e->t, e->x, e->y, how ? how : "dialog never opened");
            continue;
        }
        if (e->kind == 's') {
            const char *how = select_item(e->x, e->y & 0xFFFF, e->y >> 16, &shift);
            fprintf(stderr, "[input] %.1fs select 0x%X:%d=%d -> %s\n", e->t, e->x, e->y & 0xFFFF, e->y >> 16,
                    how ? how : "dialog never opened");
            continue;
        }
        if (e->kind == 'l') {
            uint32_t w0 = now_ms();
            g_saw_log = seen_since(e->text, prev_step);
            g_want_log = e->text;
            while (!g_saw_log && now_ms() - w0 < 600000) sleep_ms(50);
            g_want_log = NULL;
            shift += (int32_t)(now_ms() - w0);
            fprintf(stderr, "[input] %.1fs waited %.1fs for log \"%s\"%s\n", e->t, (now_ms() - w0) / 1000.0, e->text,
                    g_saw_log ? "" : " -- never printed");
            continue;
        }
        if (e->kind == 'w') {
            uint32_t w0 = now_ms();
            while (!MEM32((uint32_t)e->x) && now_ms() - w0 < 300000) sleep_ms(100);
            shift += (int32_t)(now_ms() - w0);
            fprintf(stderr, "[input] %.1fs waited %.1fs for [0x%X] = %u\n", e->t, (now_ms() - w0) / 1000.0, e->x, MEM32((uint32_t)e->x));
            continue;
        }
        if (e->kind == 'k') {
            fprintf(stderr, "[input] %.1fs key %s%s%s0x%X\n", e->t, e->y & 1 ? "Ctrl-" : "", e->y & 2 ? "Shift-" : "",
                    e->y & 4 ? "Alt-" : "", e->x);
            for (int m = 0; m < 3; m++)
                if (e->y & 1 << m) { key_state(mvk[m], 1); post(h, WM_KEYDOWN, mvk[m], 1); }
            key_state((uint32_t)e->x, 1);
            post(h, WM_KEYDOWN, (uint32_t)e->x, 1);
            sleep_ms(150);
            key_state((uint32_t)e->x, 0);
            post(h, WM_KEYUP, (uint32_t)e->x, 0xC0000001u);
            sleep_ms(500);
            for (int m = 0; m < 3; m++)
                if (e->y & 1 << m) { key_state(mvk[m], 0); post(h, WM_KEYUP, mvk[m], 0xC0000001u); }
            continue;
        }
        if (e->kind == 'u') {
            fprintf(stderr, "[input] %.1fs uclick %d,%d\n", e->t, e->x, e->y);
            mach_enter();
            hle_input_mouse(0x0200u /* WM_MOUSEMOVE */, e->x, e->y);
            mach_leave();
            sleep_ms(100);
            mach_enter();
            hle_input_mouse(WM_LBUTTONDOWN, e->x, e->y);
            mach_leave();
            sleep_ms(250);
            lb_seen();
            mach_enter();
            hle_input_mouse(WM_LBUTTONUP, e->x, e->y);
            mach_leave();
            lb_seen();
            continue;
        }
        if (e->kind == 'd' || e->kind == 'r') {
            int x2 = e->mods >> 16, y2 = (int16_t)(e->mods & 0xFFFF), right = e->kind == 'r';
            uint32_t down = right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, up = right ? WM_RBUTTONUP : WM_LBUTTONUP;
            uint32_t mk = right ? MK_RBUTTON : MK_LBUTTON, vk = right ? 2 : 1;   /* VK_RBUTTON, VK_LBUTTON */
            fprintf(stderr, "[input] %.1fs %sdrag %d,%d to %d,%d\n", e->t, right ? "right " : "", e->x, e->y, x2, y2);
            cursor(e->x, e->y);
            post(h, WM_MOUSEMOVE, 0, lp_of(e->x, e->y));
            sleep_ms(100);
            key_state(vk, 1);
            post(h, down, mk, lp_of(e->x, e->y));
            lb_seen();
            for (int k = 1; k <= 10; k++) {
                int x = e->x + (x2 - e->x) * k / 10, y = e->y + (y2 - e->y) * k / 10;
                cursor(x, y);
                post(h, WM_MOUSEMOVE, mk, lp_of(x, y));
                sleep_ms(60);
            }
            if (right) sleep_ms(1000);                   /* the view scrolls while it is held */
            lb_seen();
            post(h, up, 0, lp_of(x2, y2));
            key_state(vk, 0);
            lb_seen();
            continue;
        }
        fprintf(stderr, "[input] %.1fs %s %s%d,%d\n", e->t, e->kind == 'c' ? "click" : "move",
                e->mods & 1 ? "Ctrl-" : e->mods & 2 ? "Shift-" : e->mods & 4 ? "Alt-" : "", e->x, e->y);
        cursor(e->x, e->y);
        post(h, WM_MOUSEMOVE, 0, lp_of(e->x, e->y));
        if (e->kind == 'c') {
            for (int m = 0; m < 3; m++)
                if (e->mods & 1 << m) { key_state(mvk[m], 1); post(h, WM_KEYDOWN, mvk[m], 1); }
            sleep_ms(100);
            click(h, lp_of(e->x, e->y));
            for (int m = 0; m < 3; m++)
                if (e->mods & 1 << m) { key_state(mvk[m], 0); post(h, WM_KEYUP, mvk[m], 0xC0000001u); }
        }
    }
    fprintf(stderr, "[input] script done\n");
    return NULL;
}

void script_start(void) {
    pthread_t t;
#ifdef RA2_TARGET_GAME
    win32hle_register(display_shims);
#endif
    hle_dialog_hook = dialog_created;
    hle_proc_hook = watch;
    pthread_create(&t, NULL, dialog_poller, NULL);
    pthread_detach(t);
    if (!g_nev) return;
    qsort(g_ev, (size_t)g_nev, sizeof *g_ev, cmp_ev);
    pthread_create(&t, NULL, script, NULL);
    pthread_detach(t);
}

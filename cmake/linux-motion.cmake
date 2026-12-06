# Build a Linux-specific version of the pinned pcrecomp display code. Keep the
# other hosts and the dependency checkout independent of the additional path.
function(ra2_hle_replace VAR OLD NEW)
  string(FIND "${${VAR}}" "${OLD}" POSITION)
  if(POSITION EQUAL -1)
    message(FATAL_ERROR "Unsupported pcrecomp source for Linux motion: ${OLD}")
  endif()
  string(REPLACE "${OLD}" "${NEW}" RESULT "${${VAR}}")
  set(${VAR} "${RESULT}" PARENT_SCOPE)
endfunction()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${HLE}/screen.c" "${HLE}/host_lite.c")
file(READ "${HLE}/screen.c" DISPLAY_SOURCE)
ra2_hle_replace(DISPLAY_SOURCE "static void present_gdi(void) { present(0); }"
  "static void present_gdi(void) { if (!ra2_screen_motion_active()) present(0); }")
ra2_hle_replace(DISPLAY_SOURCE "    present(0);\n    confine_update();"
  "    if (!ra2_screen_motion_active()) present(0);\n    confine_update();")
ra2_hle_replace(DISPLAY_SOURCE "if (!g_ren || !pthread_equal(pthread_self(), g_video_thread)) return;"
  "if (ra2_screen_motion_active() || !g_ren || !pthread_equal(pthread_self(), g_video_thread)) return;")
ra2_hle_replace(DISPLAY_SOURCE "static void to_game(int x, int y, int *gx, int *gy) {"
  "static void zoom_to_game(int *x, int *y);\nstatic void zoom_from_game(int *x, int *y);\nstatic void zoom_sync_pointer(void);\nstatic int zoom_wheel_at_pointer(int delta);\nstatic void to_picture(int x, int y, int *gx, int *gy) {")
ra2_hle_replace(DISPLAY_SOURCE "    if (*gy >= h) *gy = h - 1;\n}"
  "    if (*gy >= h) *gy = h - 1;\n}\nstatic void to_game(int x, int y, int *gx, int *gy) {\n    to_picture(x, y, gx, gy);\n    zoom_to_game(gx, gy);\n}")
ra2_hle_replace(DISPLAY_SOURCE "    SDL_Rect p = to_points((SDL_Rect){ g_dst.x + x * g_dst.w / w"
  "    zoom_from_game(&x, &y);\n    SDL_Rect p = to_points((SDL_Rect){ g_dst.x + x * g_dst.w / w")
ra2_hle_replace(DISPLAY_SOURCE "    SDL_Event e;\n    if (g_win) update_cursor();"
  "    SDL_Event e;\n    zoom_sync_pointer();\n    if (g_win) update_cursor();")
ra2_hle_replace(DISPLAY_SOURCE "static void present(int flip) {"
  "static void zoom_update(int active, int w, int h);\nstatic void zoom_draw_scene(SDL_Texture *texture, SDL_Rect picture, int w, int h);\nextern int ra2_battle_view_visible(void);\nstatic void present(int flip) {")
ra2_hle_replace(DISPLAY_SOURCE "    int sharp = g_mode == 0 || g_mode == 2;"
  "    zoom_update(bpp == 16 && ra2_battle_view_visible(), w, h);\n    int sharp = g_mode == 0 || g_mode == 2;")
ra2_hle_replace(DISPLAY_SOURCE "        if (k < 1) k = 1;\n        g_dst.w = w * k, g_dst.h = h * k;"
  "        if (k >= 1) g_dst.w = w * k, g_dst.h = h * k;")
foreach(TEXTURE g_pre g_tex g_ov_tex)
  ra2_hle_replace(DISPLAY_SOURCE "SDL_RenderCopy(g_ren, ${TEXTURE}, NULL, &g_dst);"
    "zoom_draw_scene(${TEXTURE}, g_dst, w, h);")
endforeach()
# Avoid SDL calls from the guest thread. Warp requests are consumed by the
# display at its next input pump, while holding the same machine lock.
ra2_hle_replace(DISPLAY_SOURCE "static void warp(int x, int y) {"
  "static int motion_warp_pending, motion_warp_x, motion_warp_y;\nstatic void warp_now(int x, int y) {")
ra2_hle_replace(DISPLAY_SOURCE "/* The game drew into the primary."
  "static void warp(int x, int y) {\n    if (!ra2_screen_motion_active()) warp_now(x, y);\n    else motion_warp_pending = 1, motion_warp_x = x, motion_warp_y = y;\n}\n\n/* The game drew into the primary.")
ra2_hle_replace(DISPLAY_SOURCE "int g_input_trace;" "static int motion_device_reset;\nint g_input_trace;")
ra2_hle_replace(DISPLAY_SOURCE "        case SDL_WINDOWEVENT:\n"
  "        case SDL_RENDER_DEVICE_RESET: case SDL_RENDER_TARGETS_RESET:\n            motion_device_reset = 1;\n            break;\n        case SDL_WINDOWEVENT:\n")
ra2_hle_replace(DISPLAY_SOURCE "static void present(int flip) {"
  "static void ra2_screen_sample_drawable(void);\nstatic void present(int flip) {")
ra2_hle_replace(DISPLAY_SOURCE "    int hd = 0, ov = 0, ovx = 0, ovy = 0, ovw = 0, ovh = 0;"
  "    ra2_screen_sample_drawable();\n    int hd = 0, ov = 0, ovx = 0, ovy = 0, ovw = 0, ovh = 0;")
ra2_hle_replace(DISPLAY_SOURCE "case SDL_KEYUP: case SDL_TEXTINPUT: case SDL_MOUSEWHEEL: return 1;" [=[
case SDL_MOUSEWHEEL: {
        float y = e->wheel.preciseY != 0 ? e->wheel.preciseY : (float)e->wheel.y;
        if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) y = -y;
        if (y != 0) menu_key(y > 0 ? SDL_SCANCODE_UP : SDL_SCANCODE_DOWN);
        return 1;
    }
    case SDL_KEYUP: case SDL_TEXTINPUT: return 1;]=])
ra2_hle_replace(DISPLAY_SOURCE [=[        case SDL_MOUSEWHEEL: {                           /* a notch is 120, as Windows counts it */
            int y = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
            if (y) hle_input_wheel(y * 120);
            break;
        }]=] [=[        case SDL_MOUSEWHEEL: {
            static int remainder;
            float y = e.wheel.preciseY != 0 ? e.wheel.preciseY : (float)e.wheel.y;
            if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) y = -y;
            if (!(y >= -8.0f && y <= 8.0f)) y = y < 0 ? -8.0f : y > 0 ? 8.0f : 0.0f;
            int delta = (int)(y * 120 + (y < 0 ? -0.5f : 0.5f));
            if (zoom_wheel_at_pointer(delta)) { remainder = 0; break; }
            remainder += delta;
            int steps = remainder / 120;
            remainder %= 120;
            if (steps && !ra2_menu_scroll(steps)) hle_input_wheel(steps * 120);
            break;
        }]=])
ra2_hle_replace(DISPLAY_SOURCE "static void present(int flip) {"
  "static void ra2_draw_keyboard_labels(void);\nstatic void present(int flip) {")
ra2_hle_replace(DISPLAY_SOURCE "    if (g_menu_depth) menu_draw();\n    if (flip) pace();"
  "    ra2_draw_keyboard_labels();\n    if (g_menu_depth) menu_draw();\n    if (flip) pace();")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ra2_screen.c" CONTENT
  "#include \"motion.h\"\n${DISPLAY_SOURCE}\n#include \"motion_screen.inc\"\n" @ONLY)

file(READ "${HLE}/host_lite.c" MACHINE_SOURCE)
ra2_hle_replace(MACHINE_SOURCE "void mach_leave(void) {" [=[
/* On the display thread, a busy guest is a reason to reuse its last image. */
int ra2_mach_try_enter(void) {
    if (g_ms.depth) { ++g_ms.depth; return 1; }
    if (!g_ms.inited) {
        uint32_t lo = hle_vm_reserve(0, GUEST_STACK);
        if (!lo) return 0;
        g_ms.r.esp = lo + GUEST_STACK - 64;
        g_ms.r.fs = make_tib(lo, lo + GUEST_STACK);
        g_ms.r.fpu_cw = 0x027F;
        g_ms.inited = 1;
    }
    if (pthread_mutex_trylock(&g_mach)) {
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_nsec += 750000;
        if (deadline.tv_nsec >= 1000000000) {
            ++deadline.tv_sec;
            deadline.tv_nsec -= 1000000000;
        }
        /* A bounded request lets the guest yield at a safe call boundary.
         * If it is busy in native code the display uses its cached texture. */
        __sync_fetch_and_add(&g_waiters, 1);
        int result = pthread_mutex_timedlock(&g_mach, &deadline);
        __sync_fetch_and_sub(&g_waiters, 1);
        if (result) return 0;
    }
    g_ms.depth = 1;
    g_owner_gen++;
    hle_dbg_takes++;
    __sync_synchronize();
    if (g_hand_watchers) {
        pthread_mutex_lock(&g_hand_mx);
        pthread_cond_broadcast(&g_hand_cv);
        pthread_mutex_unlock(&g_hand_mx);
    }
    regs_load(&g_ms.r);
    return 1;
}
void mach_leave(void) {]=])
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ra2_machine.c" CONTENT "${MACHINE_SOURCE}" @ONLY)
list(REMOVE_ITEM HLE_SOURCES "${HLE}/screen.c" "${HLE}/host_lite.c")
list(APPEND HLE_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/ra2_screen.c" "${CMAKE_CURRENT_BINARY_DIR}/ra2_machine.c")
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/ra2_screen.c" APPEND PROPERTY COMPILE_DEFINITIONS
  SDL_UpdateTexture=ra2_update_texture SDL_DestroyTexture=ra2_destroy_texture)

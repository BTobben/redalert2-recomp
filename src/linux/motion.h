#ifndef RA2_MOTION_H
#define RA2_MOTION_H

#include <SDL.h>
#include <stdint.h>

/* The motion grid is in source pixels, independent of display DPI and zoom. */
enum { RA2_MOTION_CELL = 16, RA2_MOTION_MAX_CELLS = 384 * 256 };
typedef struct {
    int8_t x, y;
} ra2_motion_vector;
typedef struct {
    int cols, rows, valid, moving, uniform;
    ra2_motion_vector camera;
    ra2_motion_vector *vectors;
    SDL_Vertex *vertices;
} ra2_motion_field;

enum { RA2_SCROLL_PATCHES = 32 };
typedef struct {
    SDL_Rect from, to;
    SDL_Rect patches[RA2_SCROLL_PATCHES];
    int count;
    size_t pixels;
} ra2_scroll_damage;
/* The old image fills the common terrain and the fixed UI. Exact matches
 * allow these rectangles to be reused, even if motion estimation was wrong. */
int ra2_motion_scroll_damage(ra2_scroll_damage *damage, const uint16_t *old,
                             const uint16_t *now, int w, int h, SDL_Rect world,
                             ra2_motion_vector camera);

int ra2_motion_overlay_damage(ra2_scroll_damage *damage, const uint32_t *old,
                              const uint32_t *now, int w, int h, SDL_Rect world,
                              ra2_motion_vector camera);

void ra2_motion_match(ra2_motion_field *field, const uint16_t *old,
                      const uint16_t *now, int w, int h, SDL_Rect world, ra2_scroll_damage *damage);
int ra2_motion_draw_camera(const ra2_motion_field *field, SDL_Renderer *renderer, SDL_Texture *texture,
                           SDL_FRect image, SDL_Rect world, int w, int h, double phase);
int ra2_motion_draw_patches(ra2_motion_field *field, SDL_Renderer *renderer, SDL_Texture *texture,
                            SDL_FRect image, SDL_Rect world, SDL_Rect visible, int w, int h,
                            double phase, int camera_drawn);

int ra2_screen_overlay_sampling(int w, int h);
int ra2_ui_sidebar_layout(int height);
void ra2_screen_zoom_anchor(void);
enum { RA2_UI_SCALE_CHOICES = 6 };
extern const char *const ra2_ui_scale_labels[RA2_UI_SCALE_CHOICES];
int menu_ui_scale(void);
void menu_load_ui_scale(int reference);
int menu_ui_height(int height);
int ra2_screen_virtual_key(int scancode);
int ra2_menu_wheel_zoom(int delta);
int ra2_menu_scroll(int notches);
int ra2_screen_motion_start(int limit);
int ra2_screen_motion_active(void);
void ra2_screen_motion_capture(unsigned tick);
void ra2_screen_motion_loop(int (*battle_active)(void));

#endif

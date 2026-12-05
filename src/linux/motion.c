#include "motion.h"

#include <stdlib.h>
#include <string.h>

/* Most tiles are static or move with the camera. Match sparse exact RGB565
 * samples first, then let changed local patches look for their own movement.
 * Require strong agreement before warping a patch, especially across fog and
 * when an object appears or plays a new animation frame. */
enum { CAMERA_RANGE = 24, OBJECT_RANGE = 8, PATCH_SAMPLES = 25 };

static int error_at(const uint16_t *old, const uint16_t *now, int pitch, int dx, int dy) {
    int errors = 0;
    const uint16_t *shifted = old - dy * pitch - dx;
    for (int y = -6; y <= 6; y += 3)
        for (int x = -6; x <= 6; x += 3)
            errors += shifted[y * pitch + x] != now[y * pitch + x];
    return errors;
}

static int textured(const uint16_t *now, int pitch) {
    return now[-5] != now[5] || now[-pitch * 5] != now[pitch * 5] ||
           now[-5 - pitch * 5] != now[5 + pitch * 5];
}

static ra2_motion_vector camera_motion(const uint16_t *old, const uint16_t *now,
                                        int pitch, SDL_Rect area) {
    unsigned votes[2 * CAMERA_RANGE + 1][2 * CAMERA_RANGE + 1] = {{0}};
    int samples = 0, static_samples = 0;
    int margin = CAMERA_RANGE + 6;
    /* The central area is sampled more densely for maps surrounded by fog. */
    int xstep = area.w / 13 + 1, ystep = area.h / 10 + 1;
    for (int y = margin; y < area.h - margin; y += ystep)
        for (int x = margin; x < area.w - margin; x += xstep) {
            int at = (area.y + y) * pitch + area.x + x;
            if (!textured(now + at, pitch)) continue;
            samples++;
            static_samples += error_at(old + at, now + at, pitch, 0, 0) <= 2;
        }
    if (samples < 6 || static_samples * 2 >= samples) return (ra2_motion_vector){0};

    int measured = 0;
    for (int y = margin; y < area.h - margin && measured < 18; y += ystep)
        for (int x = margin; x < area.w - margin && measured < 18; x += xstep) {
            int at = (area.y + y) * pitch + area.x + x;
            const uint16_t *a = old + at, *b = now + at;
            if (!textured(b, pitch) || error_at(a, b, pitch, 0, 0) <= 2) continue;
            measured++;
            for (int dy = -CAMERA_RANGE; dy <= CAMERA_RANGE; ++dy)
                for (int dx = -CAMERA_RANGE; dx <= CAMERA_RANGE; ++dx) {
                    const uint16_t *p = a - dy * pitch - dx;
                    if (p[0] == b[0] && p[4 * pitch + 4] == b[4 * pitch + 4] &&
                        error_at(a, b, pitch, dx, dy) <= 2)
                        votes[dy + CAMERA_RANGE][dx + CAMERA_RANGE]++;
                }
        }
    unsigned best = 0, second = 0;
    ra2_motion_vector result = {0};
    for (int y = -CAMERA_RANGE; y <= CAMERA_RANGE; ++y)
        for (int x = -CAMERA_RANGE; x <= CAMERA_RANGE; ++x) {
            unsigned n = votes[y + CAMERA_RANGE][x + CAMERA_RANGE];
            if (n > best) { second = best; best = n; result = (ra2_motion_vector){x, y}; }
            else if (n > second) second = n;
        }
    return best >= 4 && best >= second * 2 && best * 2 >= (unsigned)measured
        ? result : (ra2_motion_vector){0};
}

static ra2_motion_vector local_motion(const uint16_t *old, const uint16_t *now, int pitch,
                                      ra2_motion_vector camera) {
    int offsets[PATCH_SAMPLES], count = 0;
    int camera_offset = camera.y * pitch + camera.x;
    for (int y = -6; y <= 6; y += 3)
        for (int x = -6; x <= 6; x += 3) {
            int at = y * pitch + x;
            if (old[at - camera_offset] != now[at]) offsets[count++] = at;
        }
    if (count < 4 || !textured(now, pitch)) return camera;

    /* Score only changed pixels. The ground around a small unit still
     * matches the camera vector, and would drown out the unit's motion. */
    int best = 0, second = 0;
    ra2_motion_vector motion = camera;
    for (int dy = -OBJECT_RANGE; dy <= OBJECT_RANGE; ++dy)
        for (int dx = -OBJECT_RANGE; dx <= OBJECT_RANGE; ++dx) {
            if (!dx && !dy) continue;
            int offset = dy * pitch + dx, score = 0, misses = 0;
            const uint16_t *p = old - camera_offset - offset;
            const uint16_t *under = now - offset;
            for (int i = 0; i < count; ++i) {
                int at = offsets[i];
                /* A matching pixel should have moved out of its old spot. */
                if (p[at] == now[at] && p[at] != under[at]) ++score;
                else if (++misses > count / 4) { score = 0; break; }
            }
            if (score > best) {
                second = best;
                best = score;
                motion = (ra2_motion_vector){camera.x + dx, camera.y + dy};
            } else if (score > second) second = score;
        }
    return best >= 4 && best * 4 >= count * 3 && best >= second + 3 ? motion : camera;
}

static int displayed_patch_changed(const ra2_scroll_damage *damage, int x, int y) {
    for (int i = 0; i < damage->count; ++i) {
        const SDL_Rect *r = &damage->patches[i];
        if (x + 6 >= r->x && x - 6 < r->x + r->w &&
            y + 6 >= r->y && y - 6 < r->y + r->h) return 1;
    }
    return 0;
}

void ra2_motion_match(ra2_motion_field *field, const uint16_t *old,
                      const uint16_t *now, int w, int h, SDL_Rect world, ra2_scroll_damage *damage) {
    field->valid = field->moving = field->uniform = 0;
    damage->count = 0;
    if (world.w < 72 || world.h < 72 || memcmp(old, now, (size_t)w * h * 2) == 0) return;
    field->cols = (world.w + RA2_MOTION_CELL - 1) / RA2_MOTION_CELL;
    field->rows = (world.h + RA2_MOTION_CELL - 1) / RA2_MOTION_CELL;
    int cells = field->cols * field->rows;
    if (cells > RA2_MOTION_MAX_CELLS) return;
    if (!field->vectors) field->vectors = malloc(RA2_MOTION_MAX_CELLS * sizeof(*field->vectors));
    if (!field->vectors) return;
    ra2_motion_vector camera = camera_motion(old, now, w, world);
    if (!ra2_motion_scroll_damage(damage, old, now, w, h, world, camera)) damage->count = 0;
    field->camera = camera;
    field->uniform = 1;
    int margin = 6 + OBJECT_RANGE + (abs(camera.x) > abs(camera.y) ? abs(camera.x) : abs(camera.y));
    for (int y = 0; y < field->rows; ++y)
        for (int x = 0; x < field->cols; ++x) {
            int px = x * RA2_MOTION_CELL + RA2_MOTION_CELL / 2;
            int py = y * RA2_MOTION_CELL + RA2_MOTION_CELL / 2;
            ra2_motion_vector v = camera;
            if (px >= margin && py >= margin && px < world.w - margin && py < world.h - margin) {
                int sx = world.x + px, sy = world.y + py;
                if (!damage->count || displayed_patch_changed(damage, sx, sy)) {
                    int at = sy * w + sx;
                    v = local_motion(old + at, now + at, w, camera);
                }
            }
            field->vectors[y * field->cols + x] = v;
            field->moving += !!(v.x || v.y);
            field->uniform &= v.x == camera.x && v.y == camera.y;
        }
    field->valid = 1;
}

static float clamp(float value, float low, float high) {
    return value < low ? low : value > high ? high : value;
}

static int scroll_patch(ra2_scroll_damage *damage, SDL_Rect box) {
    for (int i = damage->count - 1; i >= 0; --i) {
        SDL_Rect *previous = &damage->patches[i];
        if (previous->x == box.x && previous->w == box.w && previous->y + previous->h == box.y) {
            previous->h += box.h;
            return 1;
        }
    }
    if (damage->count == RA2_SCROLL_PATCHES) return 0;
    damage->patches[damage->count++] = box;
    return 1;
}

static int scroll_damage_area(ra2_scroll_damage *damage, const uint8_t *old, const uint8_t *now,
                              int stride, int pixel_bytes, SDL_Rect area, SDL_Rect overlap, int dx, int dy, size_t limit) {
    enum { TILE_W = 96, TILE_H = 16 };
    int end = area.x + area.w;
    for (int y = area.y; y < area.y + area.h; y += TILE_H) {
        int height = area.y + area.h - y;
        if (height > TILE_H) height = TILE_H;
        int first = -1;
        for (int x = area.x; x <= end; x += TILE_W) {
            int width = end - x;
            if (width > TILE_W) width = TILE_W;
            int changed = width && (x < overlap.x || x + width > overlap.x + overlap.w ||
                                    y < overlap.y || y + height > overlap.y + overlap.h);
            for (int row = 0; width && row < height && !changed; ++row) {
                const uint8_t *before = old + ((size_t)(y + row - dy) * stride + x - dx) * pixel_bytes;
                const uint8_t *after = now + ((size_t)(y + row) * stride + x) * pixel_bytes;
                changed = memcmp(before, after, (size_t)width * pixel_bytes) != 0;
            }
            if (changed) {
                damage->pixels += (size_t)width * height;
                if (damage->pixels > limit) return 0;
                if (first < 0) first = x;
            } else if (first >= 0) {
                if (!scroll_patch(damage, (SDL_Rect){first, y, x - first, height})) return 0;
                first = -1;
            }
            if (width && x + width == end && first >= 0) {
                if (!scroll_patch(damage, (SDL_Rect){first, y, end - first, height})) return 0;
                first = -1;
            }
        }
    }
    return 1;
}

static int scroll_damage(ra2_scroll_damage *damage, const void *old, const void *now,
                         int w, int h, int pixels, SDL_Rect world, ra2_motion_vector camera) {
    *damage = (ra2_scroll_damage){0};
    int dx = camera.x, dy = camera.y;
    if (world.x || world.y || world.w > w || world.h > h) return 0;
    SDL_Rect shifted = {dx, dy, world.w, world.h};
    if (!SDL_IntersectRect(&world, &shifted, &damage->to)) return 0;
    damage->from = damage->to;
    damage->from.x -= dx;
    damage->from.y -= dy;
    SDL_Rect sidebar = {world.w, 0, w - world.w, h};
    SDL_Rect bar = {0, world.h, world.w, h - world.h};
    size_t limit = (size_t)w * h * 2 / 5;
    return scroll_damage_area(damage, old, now, w, pixels, world, damage->to, dx, dy, limit) &&
           scroll_damage_area(damage, old, now, w, pixels, sidebar, sidebar, 0, 0, limit) &&
           scroll_damage_area(damage, old, now, w, pixels, bar, bar, 0, 0, limit);
}

int ra2_motion_scroll_damage(ra2_scroll_damage *damage, const uint16_t *old,
                             const uint16_t *now, int w, int h, SDL_Rect world,
                             ra2_motion_vector camera) {
    if (!camera.x && !camera.y) { damage->count = 0; return 0; }
    return scroll_damage(damage, old, now, w, h, 2, world, camera);
}

int ra2_motion_overlay_damage(ra2_scroll_damage *damage, const uint32_t *old,
                              const uint32_t *now, int w, int h, SDL_Rect world,
                              ra2_motion_vector camera) {
    return scroll_damage(damage, old, now, w, h, 4, world, camera);
}

int ra2_motion_draw_camera(const ra2_motion_field *field, SDL_Renderer *renderer, SDL_Texture *texture,
                           SDL_FRect image, SDL_Rect world, int w, int h, double phase) {
    ra2_motion_vector v = field->camera;
    if (!v.x && !v.y) return 0;
    float remaining = 1.0f - (float)phase;
    float dx = remaining * v.x, dy = remaining * v.y;
    float x0 = world.x, x1 = world.x + world.w;
    float y0 = world.y, y1 = world.y + world.h;
    /* Split at the points where the shifted UV first reaches an edge. This
     * repeats only the outer pixel; clamping two corners would stretch the map. */
    float xs[] = {x0, clamp(x0 + 0.5f - dx, x0, x1), clamp(x1 - 0.5f - dx, x0, x1), x1};
    float ys[] = {y0, clamp(y0 + 0.5f - dy, y0, y1), clamp(y1 - 0.5f - dy, y0, y1), y1};
    const int corners[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    SDL_Vertex vertices[54];
    int count = 0;
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
            if (xs[x] == xs[x + 1] || ys[y] == ys[y + 1]) continue;
            for (int i = 0; i < 6; ++i) {
                float px = xs[x + corners[i][0]], py = ys[y + corners[i][1]];
                float tx = clamp(px + dx, x0 + 0.5f, x1 - 0.5f);
                float ty = clamp(py + dy, y0 + 0.5f, y1 - 0.5f);
                vertices[count++] = (SDL_Vertex){
                    {image.x + px * image.w / w, image.y + py * image.h / h},
                    {255, 255, 255, 255}, {tx / w, ty / h}};
            }
        }
    return SDL_RenderGeometry(renderer, texture, vertices, count, NULL, 0) == 0;
}

int ra2_motion_draw_patches(ra2_motion_field *field, SDL_Renderer *renderer, SDL_Texture *texture,
                            SDL_FRect image, SDL_Rect world, SDL_Rect visible, int w, int h,
                            double phase, int camera_drawn) {
    if (field->uniform && camera_drawn) return 0;
    if (!field->vertices) field->vertices = malloc(RA2_MOTION_MAX_CELLS * 6 * sizeof(*field->vertices));
    if (!field->vertices) return 0;
    ra2_motion_vector background = camera_drawn ? field->camera : (ra2_motion_vector){0};
    int start_x = (visible.x - world.x) / RA2_MOTION_CELL;
    int start_y = (visible.y - world.y) / RA2_MOTION_CELL;
    int end_x = (visible.x + visible.w - world.x - 1) / RA2_MOTION_CELL + 1;
    int end_y = (visible.y + visible.h - world.y - 1) / RA2_MOTION_CELL + 1;
    float sx = (float)image.w / w, sy = (float)image.h / h;
    float remaining = 1.0f - (float)phase;
    const int corners[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    int count = 0;
    for (int y = start_y; y < end_y; ++y)
        for (int x = start_x; x < end_x;) {
            const ra2_motion_vector *row = field->vectors + y * field->cols;
            ra2_motion_vector v = row[x];
            int left = x++;
            if (v.x == background.x && v.y == background.y) continue;
            while (x < end_x && row[x].x == v.x && row[x].y == v.y) ++x;
            /* At the outer edge, use real pixels from inside the battlefield.
             * The sidebar and command bar always come from the live frame. */
            float dx = remaining * v.x, dy = remaining * v.y;
            for (int i = 0; i < 6; ++i) {
                float px = clamp((corners[i][0] ? x : left) * RA2_MOTION_CELL, 0, world.w) + world.x;
                float py = clamp((y + corners[i][1]) * RA2_MOTION_CELL, 0, world.h) + world.y;
                float tx = clamp(px + dx, world.x + 0.5f, world.x + world.w - 0.5f);
                float ty = clamp(py + dy, world.y + 0.5f, world.y + world.h - 0.5f);
                field->vertices[count++] = (SDL_Vertex){
                    {image.x + px * sx, image.y + py * sy}, {255, 255, 255, 255}, {tx / w, ty / h}};
            }
        }
    return count && SDL_RenderGeometry(renderer, texture, field->vertices, count, NULL, 0) == 0;
}

#include <SDL.h>
#include <string.h>

/* The presenter uploads the complete base picture and the HD dirty rectangle.
 * Keep a copy of large streaming textures so identical rows stay on the GPU. */
typedef struct {
    SDL_Texture *texture;
    Uint8 *pixels;
    int pitch;
    int ready;
} texture_cache;

/* Allow a full 4K ARGB overlay (about 31.6 MiB) to benefit from the same
 * dirty-row comparisons as smaller modes. */
enum { MAX_CACHE_BYTES = 36 * 1024 * 1024, ROW_GAP = 8 };
static texture_cache base_cache, overlay_cache;
static SDL_atomic_t reset_pending;

static void discard_cache(texture_cache *cache) {
    SDL_free(cache->pixels);
    *cache = (texture_cache){0};
}

static int SDLCALL texture_reset(void *unused, SDL_Event *event) {
    (void)unused;
    if (event->type == SDL_RENDER_DEVICE_RESET || event->type == SDL_RENDER_TARGETS_RESET)
        SDL_AtomicSet(&reset_pending, 1);
    return 1;
}

static int upload_band(texture_cache *cache, SDL_Texture *texture, SDL_Rect rect,
                       const Uint8 *pixels, int pitch, int bpp) {
    int result = SDL_UpdateTexture(texture, &rect, pixels, pitch);
    if (result < 0) {
        cache->ready = 0;
        return result;
    }

    Uint8 *saved = cache->pixels + (size_t)rect.y * cache->pitch + rect.x * bpp;
    for (int y = 0; y < rect.h; ++y)
        memcpy(saved + (size_t)y * cache->pitch, pixels + (size_t)y * pitch, (size_t)rect.w * bpp);
    return 0;
}

int SDLCALL ra2_update_texture(SDL_Texture *texture, const SDL_Rect *provided,
                               const void *pixels, int pitch) {
    Uint32 format;
    int access, width, height;
    if (SDL_QueryTexture(texture, &format, &access, &width, &height) < 0 ||
        access != SDL_TEXTUREACCESS_STREAMING || width < 1200 || height < 640 ||
        (format != SDL_PIXELFORMAT_RGB565 && format != SDL_PIXELFORMAT_ARGB8888))
        return SDL_UpdateTexture(texture, provided, pixels, pitch);

    texture_cache *cache = format == SDL_PIXELFORMAT_RGB565 ? &base_cache : &overlay_cache;
    SDL_Rect rect = provided ? *provided : (SDL_Rect){0, 0, width, height};
    int bpp = SDL_BYTESPERPIXEL(format);
    size_t bytes = (size_t)width * height * bpp;
    if (!pixels || rect.x < 0 || rect.y < 0 || rect.w <= 0 || rect.h <= 0 ||
        rect.x > width - rect.w || rect.y > height - rect.h ||
        bytes > MAX_CACHE_BYTES || pitch < rect.w * bpp) {
        cache->ready = 0;
        return SDL_UpdateTexture(texture, provided, pixels, pitch);
    }

    static int watching;
    if (!watching) {
        SDL_AddEventWatch(texture_reset, NULL);
        watching = 1;
    }
    if (SDL_AtomicSet(&reset_pending, 0))
        base_cache.ready = overlay_cache.ready = 0;

    if (texture != cache->texture) {
        discard_cache(cache);
        cache->texture = texture;
        cache->pitch = width * bpp;
        cache->pixels = SDL_malloc(bytes);
    }
    if (!cache->pixels) return SDL_UpdateTexture(texture, provided, pixels, pitch);

    const Uint8 *source = pixels;
    if (!cache->ready) {
        int result = upload_band(cache, texture, rect, source, pitch, bpp);
        cache->ready = result == 0 && rect.w == width && rect.h == height;
        return result;
    }

    const Uint8 *saved = cache->pixels + (size_t)rect.y * cache->pitch + rect.x * bpp;
    int first = -1, last = -1;
    const size_t row_bytes = (size_t)rect.w * bpp;
    for (int y = 0; y < rect.h; ++y) {
        if (memcmp(source + (size_t)y * pitch, saved + (size_t)y * cache->pitch, row_bytes)) {
            if (first < 0) first = y;
            last = y;
        } else if (first >= 0 && y - last >= ROW_GAP) {
            SDL_Rect band = {rect.x, rect.y + first, rect.w, last - first + 1};
            int result = upload_band(cache, texture, band, source + (size_t)first * pitch, pitch, bpp);
            if (result < 0) return result;
            first = -1;
        }
    }
    if (first >= 0) {
        SDL_Rect band = {rect.x, rect.y + first, rect.w, last - first + 1};
        return upload_band(cache, texture, band, source + (size_t)first * pitch, pitch, bpp);
    }
    return 0;
}

void SDLCALL ra2_destroy_texture(SDL_Texture *texture) {
    if (texture && texture == base_cache.texture) discard_cache(&base_cache);
    if (texture && texture == overlay_cache.texture) discard_cache(&overlay_cache);
    SDL_DestroyTexture(texture);
}

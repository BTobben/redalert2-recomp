#include <stdint.h>

#ifdef _WIN32
#define GUEST_PTR(va) ((const void *)(uintptr_t)(va))
#else
#include "win32hle.h"
#define GUEST_PTR(va) hle_ptr(va)
#endif

int ra2_blit_rect_fits(uint32_t surface_va, uint32_t rect_va) {
    const int32_t *surface = GUEST_PTR(surface_va);
    const int32_t *rect = GUEST_PTR(rect_va);
    int32_t width = surface[1], height = surface[2];
    int32_t x = rect[0], y = rect[1], w = rect[2], h = rect[3];

    return x >= 0 && y >= 0 && x < width && y < height &&
           w > 0 && h > 0 && w <= width - x && h <= height - y;
}

int ra2_dsurface_lock_fits(uint32_t surface_va, int32_t x, int32_t y) {
    const uint32_t *surface = GUEST_PTR(surface_va);
    int32_t width = (int32_t)surface[1], height = (int32_t)surface[2];
    uint32_t bytes_per_pixel = surface[4], pixels = surface[5];
    uint32_t desc_va = surface[8];
    if (!pixels || !desc_va || !bytes_per_pixel || x < 0 || y < 0 || x >= width || y >= height)
        return 0;

    /* DSurface caches the 32-bit DDSURFACEDESC returned by the full lock. */
    const uint32_t *desc = GUEST_PTR(desc_va);
    const uint32_t ddsd_height = 0x02, ddsd_width = 0x04;
    if (((desc[1] & ddsd_height) && (uint32_t)height > desc[2]) ||
        ((desc[1] & ddsd_width) && (uint32_t)width > desc[3]))
        return 0;

    int64_t pitch = (int32_t)desc[4];
    int64_t row_bytes = (int64_t)width * bytes_per_pixel;
    if (row_bytes > (pitch < 0 ? -pitch : pitch))
        return 0;

    /* For negative pitch the first logical row is at the highest address. */
    int64_t last_row = (int64_t)pixels + (height - 1) * pitch;
    int64_t low = last_row < pixels ? last_row : pixels;
    int64_t high = last_row > pixels ? last_row : pixels;
    return low > 0 && high + row_bytes - 1 <= UINT32_MAX;
}

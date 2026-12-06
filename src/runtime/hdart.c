#include "hdart.h"
#include "hdvox.h"
#include "recomp_target.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef RA2_TARGET_GAME
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static CRITICAL_SECTION art_lock;
#define lock_art() EnterCriticalSection(&art_lock)
#define unlock_art() LeaveCriticalSection(&art_lock)
#define guest(a) ((void *)(uintptr_t)(a))
#else
#include <pthread.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include "win32hle.h"
static pthread_mutex_t art_lock = PTHREAD_MUTEX_INITIALIZER;
#define lock_art() pthread_mutex_lock(&art_lock)
#define unlock_art() pthread_mutex_unlock(&art_lock)
#define guest(a) hle_ptr(a)
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 8192
#include "stb_image.h"

#define VISIBLE_SURFACE 0x00839950u
#define HIDDEN_SURFACE 0x00839954u
#define COMPOSITE_SURFACE 0x00839964u
#define MAX_DIR 2048
#define MAX_IMAGES 2048
#define MAX_SHAPES 16000
#define MAX_DECODED_FRAMES 2500
#define ANCHOR_BUCKETS 4096
#define MAX_ANCHORS (3 * MAX_IMAGES)
#define MAX_PLACEMENTS 512
#define ART_PIXEL_BUDGET 786432
#define MAX_SURFACES 512
#define HASH_SEED UINT64_C(14695981039346656037)
#define HASH_MULT UINT64_C(1099511628211)

typedef struct { int x, y, w, h; } art_rect;

typedef struct {
    uint32_t id;
    uint64_t expected;
    char file[69];
    int w, h, unusable;
    uint16_t *original;
    uint32_t *enhanced;
    uint32_t *smooth;
} pcx_image;

typedef struct { uint32_t position; uint8_t indices[4]; } sprite_edge;

typedef struct shp_frame {
    int w, h, number, prepared;
    uint8_t *original, *enhanced;
    sprite_edge *edges;
    size_t edge_count, color_edges;
    struct shp_frame *next;
} shp_frame;

typedef struct {
    uint64_t key;
    char file[69];
    int ambiguous;
    shp_frame *frames;
} indexed_shape;

typedef struct {
    uint32_t surface;
    pcx_image *image;
} asset_surface;

typedef struct {
    pcx_image *image;
    uint32_t key;
    int x, y, next;
} raster_anchor;

typedef struct {
    uint32_t surface;
    pcx_image *image;
    art_rect source;
    int x, y;
    uint64_t stamp;
    shp_frame *shape;
    uint16_t palette[256];
} art_placement;

static pcx_image *images;
static int image_count;
static indexed_shape *shapes;
static int shape_count, decoded_frames;
static size_t placement_count;
static size_t next_placement;
static uint16_t placement_index[4096];
static uint32_t surface_hints[128];

static asset_surface bound[MAX_SURFACES];
static unsigned binding;
static art_placement placed[MAX_PLACEMENTS];
static uint64_t mark;
static char pack_dir[MAX_DIR];
static int verbose;
static size_t image_bytes;
static unsigned displayed, shapes_displayed;
static unsigned copied_pcx, presented_pcx;
static raster_anchor anchors[MAX_ANCHORS];
static int anchor_head[ANCHOR_BUCKETS], anchor_count;
static unsigned detect_every;
static int terrain_on, glyph_on;


static unsigned int surface_hint(uint32_t surface) {
    return ((surface >> 4) ^ (surface >> 16)) & 4095u;
}

static void mark_surface(uint32_t surface) {
    unsigned int bit = surface_hint(surface);
    surface_hints[bit / 32] |= 1u << (bit % 32);
}

static uint32_t mem32(uint32_t address) {
    uint32_t value;
    memcpy(&value, guest(address), sizeof value);
    return value;
}

static int hex_file(const char *name, const char *suffix) {
    return strlen(name) == 68 && strcmp(name + 64, suffix) == 0 &&
           strspn(name, "0123456789abcdef") == 64;
}

static int dimensions(int w, int h) {
    return w > 0 && h > 0 && w <= 4096 && h <= 4096 && (int64_t)w * h <= 4194304;
}

static int read_art_index(const char *dir) {
    char filename[MAX_DIR + 16], line[192];
    if (snprintf(filename, sizeof filename, "%s/runtime.idx", dir) >= (int)sizeof filename) return 0;
    FILE *f = fopen(filename, "rb");
    if (!f) return 0;
    if (!fgets(line, sizeof line, f) || strncmp(line, "R2HD 1", 6) != 0 ||
        !(images = (pcx_image *)calloc(MAX_IMAGES, sizeof *images))) {
        fclose(f);
        return 0;
    }
    shapes = (indexed_shape *)calloc(MAX_SHAPES, sizeof *shapes);
    while (fgets(line, sizeof line, f)) {
        if (shapes && shape_count < MAX_SHAPES && line[0] == 'S') {
            unsigned long long key;
            indexed_shape *shape = shapes + shape_count;
            if (sscanf(line, "S %16llx %68s", &key, shape->file) == 2 && (hex_file(shape->file, ".r2e") || hex_file(shape->file, ".shp"))) {
                shape->key = (uint64_t)key;
                int i = 0;
                while (i < shape_count && shapes[i].key != shape->key) ++i;
                if (i == shape_count) ++shape_count;
                else if (strcmp(shapes[i].file, shape->file)) shapes[i].ambiguous = 1;
            }
            continue;
        }
        if (image_count >= MAX_IMAGES) continue;
        pcx_image *asset = images + image_count;
        unsigned long long sample;
        unsigned int id;
        if (sscanf(line, "P %8x %16llx %d %d %68s", &id, &sample, &asset->w, &asset->h, asset->file) == 5 &&
            dimensions(asset->w, asset->h) && hex_file(asset->file, ".png")) {
            asset->id = id;
            asset->expected = (uint64_t)sample;
            ++image_count;
        }
    }
    fclose(f);
    if (!image_count && !shape_count) {
        free(images);
        free(shapes);
        images = NULL;
        shapes = NULL;
        return 0;
    }
    snprintf(pack_dir, sizeof pack_dir, "%s", dir);
    return 1;
}

void hdart_open(void) {
    char executable[MAX_DIR];
    const char *enabled = getenv("RA2_HD_ARTWORK");
    if (enabled && !strcmp(enabled, "0")) return;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    const char *terrain = getenv("RA2_HD_TERRAIN");
    terrain_on = terrain && !strcmp(terrain, "1");
    const char *glyph = getenv("RA2_HD_TEXT");
    glyph_on = glyph && !strcmp(glyph, "1");
#endif
    const char *dir = getenv("RA2_HD_ARTWORK_DIR");
    verbose = getenv("RA2_HD_ARTWORK_DEBUG") != NULL;
#ifdef _WIN32
    InitializeCriticalSection(&art_lock);
#endif
    if (dir && *dir && strlen(dir) < sizeof pack_dir) {
        read_art_index(dir);
    } else {
#ifdef _WIN32
        DWORD n = GetModuleFileNameA(NULL, executable, sizeof executable);
        if (!n || n >= sizeof executable) return;
        char *end = strrchr(executable, '\\');
#else
#ifdef __APPLE__
        uint32_t n = sizeof executable;
        if (_NSGetExecutablePath(executable, &n)) executable[0] = 0;
#else
        long n = readlink("/proc/self/exe", executable, sizeof executable - 1);
        if (n > 0) executable[n] = 0;
        else executable[0] = 0;
#endif
        char *end = strrchr(executable, '/');
#endif
        if (end) {
            *end = 0;
#ifdef _WIN32
            end = strrchr(executable, '\\');
#else
            end = strrchr(executable, '/');
#endif
            if (end) {
                *end = 0;
                char candidate[MAX_DIR];
                int size = snprintf(candidate, sizeof candidate, "%s/hd-textures/game-artwork", executable);
                if (size > 0 && size < (int)sizeof candidate) read_art_index(candidate);
            }
        }
        if (!hdart_available() && !read_art_index("hd-textures/game-artwork"))
            read_art_index("../hd-textures/game-artwork");
    }
    if (hdart_available()) fprintf(stderr, "[hd-artwork] indexed %d PCX and %d SHP replacements\n", image_count, shape_count);
}

int hdart_available(void) { return image_count || shape_count; }

static void name_hash(const char *name, uint32_t *classic, uint32_t *crc) {
    unsigned char padded[128] = {0};
    unsigned int length = 0;
    for (; length < sizeof padded - 4 && *name; ++name) {
        unsigned char c = (unsigned char)*name;
        if (c == '/' || c == '\\') {
            length = 0;
            continue;
        }
        padded[length++] = c >= 'a' && c <= 'z' ? (unsigned char)(c - 'a' + 'A') : c;
    }
    unsigned int end = (length + 3) & ~3u;
    *classic = 0;
    for (unsigned int i = length; i < end; i++) padded[i] = 0;
    for (unsigned int i = 0; i < end; i += 4) {
        uint32_t word = padded[i] | (uint32_t)padded[i+1] << 8 |
                        (uint32_t)padded[i+2] << 16 | (uint32_t)padded[i+3] << 24;
        *classic = (*classic << 1 | *classic >> 31) + word;
    }
    if (length % 4) {
        padded[length] = (unsigned char)(length % 4);
        for (unsigned int i = length + 1; i < end; ++i) padded[i] = padded[length & ~3u];
    }
    uint32_t check = UINT32_MAX;
    for (unsigned int i = 0; i < end; ++i) {
        check ^= padded[i];
        for (unsigned int j = 0; j < 8; ++j)
            check = (check >> 1) ^ ((check & 1) ? 0xedb88320u : 0);
    }
    *crc = ~check;
}

static uint64_t sample565(const uint16_t *pixels, size_t count) {
    uint64_t sum = HASH_SEED;
    for (unsigned int i = 0; i < 64; ++i)
        sum = (sum ^ pixels[(size_t)i * (count - 1) / 63]) * HASH_MULT;
    return sum;
}

static uint32_t pair_key(uint16_t a, uint16_t b) {
    return (uint32_t)a << 16 | b;
}

static unsigned bucket(uint32_t key) {
    return (key ^ (key >> 15)) * 0x9E3779B1u >> 20;
}

static void index_anchors(pcx_image *asset) {
    if (asset->w < 6 || asset->h < 6) return;
    for (int band = 0; band < 3 && anchor_count < MAX_ANCHORS; ++band) {
        int begin = asset->h * band / 3, end = asset->h * (band + 1) / 3;
        int best = 0, bx = 0, by = 0;
        for (int y = begin; y < end - 1; y += 1 + asset->h / 36) {
            for (int x = 0; x < asset->w - 5; x += 1 + asset->w / 44) {
                const uint16_t *p = asset->original + (size_t)y * asset->w + x;
                if (!p[0] || !p[1] || p[0] == p[1] || p[0] == 0xf81f || p[1] == 0xf81f) continue;
                int score = 0;
                for (int j = 0; j < 5; ++j) {
                    score += 2 * (p[j] != p[j+1]);
                    score += p[j] != p[j + asset->w];
                }
                if (score > best) { best = score; bx = x; by = y; }
            }
        }
        if (best < 5) continue;
        const uint16_t *p = asset->original + (size_t)by * asset->w + bx;
        const uint32_t key = pair_key(p[0], p[1]);
        const unsigned int hash = bucket(key);
        anchors[anchor_count] = (raster_anchor){asset, key, bx, by, anchor_head[hash]};
        anchor_head[hash] = ++anchor_count;
    }
}

static int load_pcx(pcx_image *asset, const uint16_t *pixels) {
    char path[MAX_DIR + 80];
    if (asset->enhanced) return 1;
    if (asset->unusable) return 0;
    size_t area = (size_t)asset->w * asset->h;
    size_t bytes = area * (sizeof *asset->original + 4 * sizeof *asset->enhanced);
    if (image_bytes + bytes > 128u * 1024u * 1024u) return 0;
    snprintf(path, sizeof path, "%s/images/%s", pack_dir, asset->file);
    int w, h;
    if (!stbi_info(path, &w, &h, NULL) || w != asset->w * 2 || h != asset->h * 2) {
        asset->unusable = 1;
        return 0;
    }
    unsigned char *rgba = stbi_load(path, &w, &h, NULL, 4);
    if (!rgba) {
        asset->unusable = 1;
        return 0;
    }
    asset->original = (uint16_t *)malloc(area * sizeof *asset->original);
    if (!asset->original) {
        stbi_image_free(rgba);
        return 0;
    }
    memcpy(asset->original, pixels, area * sizeof *asset->original);
    asset->enhanced = (uint32_t *)rgba;
    for (size_t i = 0; i < area * 4; ++i) {
        uint8_t *p = rgba + i * 4;
        asset->enhanced[i] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 |
                             (uint32_t)p[1] << 8 | p[2];
    }
    image_bytes += bytes;
    index_anchors(asset);
    return 1;
}

static void pcx_bind(uint32_t name, uint32_t surface, uint32_t palette) {
    if (!image_count || !surface || !name) return;
    const int bpp = (int)mem32(surface + 16);
    if (bpp != 2 && !(bpp == 1 && palette)) return;
    int w = (int)mem32(surface + 4), h = (int)mem32(surface + 8);
    uint32_t pixels = mem32(surface + 20);
    if (!pixels || !dimensions(w, h)) return;
    const char *filename = (const char *)guest(name);
    uint32_t classic, crc;
    name_hash(filename, &classic, &crc);
    const uint16_t *rgb = (const uint16_t *)guest(pixels);
    uint16_t *converted = NULL;
    lock_art();
    int slot = -1;
    for (int i = 0; i < MAX_SURFACES; ++i)
        if (bound[i].surface == surface) {
            slot = i;
            bound[i] = (asset_surface){0};
            break;
        }
    for (int i = 0; i < image_count; ++i) {
        pcx_image *asset = images + i;
        if ((asset->id != crc && asset->id != classic) || asset->w != w || asset->h != h) continue;
        if (bpp == 1 && !converted) {
            size_t area = (size_t)w * h;
            converted = (uint16_t *)malloc(area * sizeof *converted);
            if (!converted) break;
            const uint8_t *pal = (const uint8_t *)guest(palette);
            const uint8_t *indices = (const uint8_t *)guest(pixels);
            uint16_t colors[256];
            for (int index = 0; index < 256; ++index) {
                const uint8_t *c = pal + 3 * index;
                colors[index] = (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3);
            }
            for (size_t index = 0; index < area; ++index) converted[index] = colors[indices[index]];
            rgb = converted;
        }
        if (asset->expected != sample565(rgb, (size_t)w * h) || !load_pcx(asset, rgb)) {
            if (verbose) fprintf(stderr, "[hd-artwork] no matching RGB565 data for %.120s\n", filename);
            continue;
        }
        if (slot < 0) slot = (int)(binding++ % MAX_SURFACES);
        bound[slot] = (asset_surface){surface, asset};
        mark_surface(surface);
        if (verbose) fprintf(stderr, "[hd-artwork] loaded %.120s at %dx%d\n", filename, 2*w, 2*h);
        break;
    }
    free(converted);
    unlock_art();
}

void ra2_hd_pcx_cached(uint32_t name, uint32_t surface) {
    pcx_bind(name, surface, 0);
}

void ra2_hd_pcx_read(uint32_t file, uint32_t surface, uint32_t palette) {
    if (!image_count || !file || !surface) return;
    const uint32_t vt = mem32(file);
    // File_Name on the RawFileClass family uses the pointer at +0x14.
    if (!vt || mem32(vt + 4) != 0x00401940u) return;
    pcx_bind(mem32(file + 20), surface, palette);
}

static int maximum(int a, int b) { return a > b ? a : b; }
static int minimum(int a, int b) { return a < b ? a : b; }

static int valid_rect(art_rect r) {
    return r.x >= -16384 && r.x <= 16384 && r.y >= -16384 && r.y <= 16384 &&
           dimensions(r.w, r.h);
}

static void stamp(art_placement place) {
    if (place.source.w <= 0 || place.source.h <= 0) return;
    // The animation and dialogs often draw the same rectangle repeatedly.
    // Replace that placement, moving it to the latest draw order.
    uint32_t key = place.surface ^ (place.shape ? 1u : 0u);
    key = key * 16777619u ^ (uint32_t)place.x;
    key = key * 16777619u ^ (uint32_t)place.y;
    key = key * 16777619u ^ (uint32_t)place.source.x ^ ((uint32_t)place.source.y << 16);
    key = key * 16777619u ^ (uint32_t)place.source.w ^ ((uint32_t)place.source.h << 16);
    unsigned int map = (key ^ (key >> 16) ^ (key >> 8)) & 4095u;
    size_t slot = placement_count;
    const unsigned int known = placement_index[map];
    if (known) {
        art_placement *p = placed + known - 1;
        if (p->surface == place.surface && p->x == place.x && p->y == place.y &&
            (p->shape != NULL) == (place.shape != NULL) &&
            !memcmp(&p->source, &place.source, sizeof p->source)) slot = known - 1;
    }
    if (slot == placement_count) {
        if (placement_count < MAX_PLACEMENTS) ++placement_count;
        else slot = next_placement++ % MAX_PLACEMENTS;
    }
    placement_index[map] = (uint16_t)(slot + 1);
    mark_surface(place.surface);
    place.stamp = ++mark;
    placed[slot] = place;
}

static void transfer(art_placement p, uint32_t dest, art_rect from, art_rect to) {
    int x0 = maximum(p.x, from.x), y0 = maximum(p.y, from.y);
    int x1 = minimum(p.x + p.source.w, from.x + from.w);
    int y1 = minimum(p.y + p.source.h, from.y + from.h);
    p.source.x += x0 - p.x;
    p.source.y += y0 - p.y;
    p.source.w = x1 - x0;
    p.source.h = y1 - y0;
    p.x = to.x + x0 - from.x;
    p.y = to.y + y0 - from.y;
    p.surface = dest;
    stamp(p);
}

void ra2_hd_art_copy(uint32_t dest, uint32_t source, uint32_t dest_rect, uint32_t source_rect) {
    if (!hdart_available() || !source || !dest || source == dest || !source_rect || !dest_rect) return;
    art_rect from, to;
    memcpy(&from, guest(source_rect), sizeof from);
    memcpy(&to, guest(dest_rect), sizeof to);
    if (!valid_rect(from) || !valid_rect(to)) return;
    from.w = minimum(from.w, to.w);
    from.h = minimum(from.h, to.h);

    lock_art();
    const unsigned int bit = surface_hint(source);
    if (!(surface_hints[bit / 32] & (1u << (bit % 32)))) {
        unlock_art();
        return;
    }
    for (size_t i = 0; i < MAX_SURFACES; ++i) {
        const asset_surface *p = bound + i;
        if (p->surface == source && p->image->w == (int)mem32(source + 4) &&
            p->image->h == (int)mem32(source + 8)) {
            const pcx_image *asset = p->image;
            if (verbose && copied_pcx++ < 12)
                fprintf(stderr, "[hd-artwork] PCX surface %08x to %08x at %d,%d\n", source, dest, to.x, to.y);
            transfer((art_placement){.surface = source, .image = p->image, .source = {0, 0, asset->w, asset->h}}, dest, from, to);
            break;
        }
    }
    const size_t count = placement_count;
    for (size_t i = 0; i < count; ++i)
        if (placed[i].surface == source) transfer(placed[i], dest, from, to);
    unlock_art();
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)le16(p) | (uint32_t)le16(p + 2) << 16; }

/* Draw the HD shell drawer once from geometric components. The game's own
 * animation chooses the frame, draws the labels and handles input. All
 * hosts and both offscreen and visible surfaces therefore get the same skin. */
static uint32_t menu_skin[2];

static uint8_t drawer_pixel(int frame, int x, int y) {
    const int width = 156;
    const int slide[] = {0,0,0,0,0,0,20,49,82,126,156,0,20,49,82,126,156};
    int local = x - slide[frame];
    /* Recess and two guide rails, revealed by the sliding panel. */
    if (local < 0) {
        if (y == 12 || y == 29) return 146;
        if (y == 13 || y == 30) return 193;
        if (y == 20 && x >= 7 && x <= 14) return 77;
        return 224;
    }
    int cut = (y < 4 ? 4-y : y > 37 ? y-37 : 0);
    if (local < cut+2 || local >= width-cut-2 || y < 2 || y >= 40) return 224;
    if (y == 2 || local == cut+2) return 107;
    if (y == 39 || local == width-cut-3) return 193;
    int active = frame >= 2 && frame <= 4;
    int empty = frame == 0 || frame >= 11;
    if (empty) {
        if (local >= 12 && local <= 25 && y == 20) return 107;
        return 193;
    }
    if (local >= 6 && local <= 8 && y >= 9 && y <= 32)
        return active ? 19 : 77;
    if (frame == 4 && y >= 36 && y <= 37 && local >= 12 && local < width-12) return 19;
    if (local > width-17 && local < width-9 && (y == 18 || y == 21 || y == 24)) return 107;
    return frame == 4 ? 152 : frame == 3 ? 200 : active ? 193 : 146;
}

static uint8_t tray_pixel(int x, int y) {
    if (y == 0 || y == 40) return 208;
    if (x == 3 || x == 164) return 168;
    if (y == 12 || y == 29) return 208;
    return 239;
}

static uint64_t bytes_key(const uint8_t *p, size_t n) {
    uint64_t key = HASH_SEED;
    for (size_t i = 0; i < n; ++i) key = (key ^ p[i]) * HASH_MULT;
    return key;
}

uint32_t ra2_menu_shape(uint32_t address) {
    if (!shape_count || !address) return address;
    const uint8_t *src = guest(address);
    int width = le16(src + 2), count = le16(src + 6);
    int drawer = width == 156 && count == 17;
    if ((!drawer && !(width == 168 && count == 1)) || le16(src) || le16(src+4) != 42)
        return address;
    size_t header = 8 + 24 * count, pixels = (size_t)width * 42 * count;
    static struct { uint32_t input, output; } cache[2];
    if (cache[drawer].input == address) return cache[drawer].output;
    uint32_t result = address;
    /* These two stock uncompressed resources have contiguous frames. Check
     * their directory first, then their pixels, leaving custom art intact. */
    if (bytes_key(src, header) == (drawer ? UINT64_C(0xec6c9dab980c53cf) : UINT64_C(0x197a3902813e9f4d)) &&
        bytes_key(src + header, pixels) == (drawer ? UINT64_C(0xaf742d21416f03a0) : UINT64_C(0x100a40214d4ce9e9))) {
        if (!menu_skin[drawer]) {
#ifdef _WIN32
            uint8_t *out = malloc(header + pixels);
#else
            uint8_t *out = hle_alloc(header + pixels);
#endif
            if (out) {
                memcpy(out, src, header);
                for (int i = 0; i < count; ++i) {
                    for (int y = 0; y < 42; ++y)
                        for (int x = 0; x < width; ++x)
                            out[header + ((size_t)i*42+y)*width+x] = drawer ? drawer_pixel(i,x,y) : tray_pixel(x,y);
                }
#ifdef _WIN32
                menu_skin[drawer] = (uint32_t)(uintptr_t)out;
#else
                menu_skin[drawer] = hle_va(out);
#endif
            }
        }
        if (menu_skin[drawer]) result = menu_skin[drawer];
    }
    cache[drawer].input = address;
    cache[drawer].output = result;
    return result;
}

static indexed_shape *find_shape(uint32_t address, const uint8_t *data, size_t length) {
    // The title retains its shape headers alongside the frame offsets.
    static struct { uint32_t address, first_frame; uint64_t header; indexed_shape *shape; } bindings[512];
    const unsigned int slot = (address >> 4) % 512;
    const uint64_t header = (uint64_t)le32(data) | (uint64_t)le32(data + 4) << 32;
    const uint32_t first_frame = le32(data + 28);
    if (bindings[slot].address == address && bindings[slot].header == header &&
        bindings[slot].first_frame == first_frame) return bindings[slot].shape;
    uint64_t key = HASH_SEED;
    for (size_t i = 0; i < length; ++i) key = (key ^ data[i]) * HASH_MULT;
    indexed_shape *found = NULL;
    for (int i = 0; i < shape_count; ++i)
        if (shapes[i].key == key && !shapes[i].ambiguous) { found = shapes + i; break; }
    bindings[slot].address = address;
    bindings[slot].header = header;
    bindings[slot].first_frame = first_frame;
    bindings[slot].shape = found;
    return found;
}

static int unpack_indexed_frame(uint8_t *out, const uint8_t *data, size_t bytes, int w, int h, int compression) {
    if (compression < 2) {
        if (bytes < (size_t)w * h) return 0;
        memcpy(out, data, (size_t)w * h);
        return 1;
    }
    memset(out, 0, (size_t)w * h);
    for (int y = 0; y < h; ++y) {
        if (bytes < 2) return 0;
        const size_t count = le16(data);
        if (count < 2 || count > bytes || count > (size_t)w * 2 + 2) return 0;
        if (compression == 2) {
            if (count != (size_t)w + 2) return 0;
            memcpy(out + (size_t)y * w, data + 2, w);
            bytes -= count;
            data += count;
            continue;
        }
        int x = 0;
        for (size_t i = 2; i < count;) {
            int value = data[i++];
            if (x >= w) return 0;
            if (value) out[(size_t)y * w + x++] = (uint8_t)value;
            else {
                if (i == count || !data[i]) return 0;
                x += data[i++];
            }
        }
        if (x > w) return 0;
        bytes -= count;
        data += count;
    }
    return 1;
}

static int shape_edge(uint8_t index, const uint8_t *row, int stride) {
    return index && ((row[0] && row[0] != index) || (row[1] && row[1] != index) ||
                     (row[stride] && row[stride] != index) ||
                     (row[stride + 1] && row[stride + 1] != index));
}

static unsigned silhouette_corners(const uint8_t *source, int w, int h, int x, int y) {
    if (source[(size_t)y * w + x] < 2) return 0;
    unsigned mask = 0;
    for (int corner = 0; corner < 4; ++corner) {
        int dx = corner & 1 ? 1 : -1, dy = corner & 2 ? 1 : -1;
        if (x-dx < 0 || x-dx >= w || y-dy < 0 || y-dy >= h ||
            source[(size_t)y*w+x-dx] < 2 || source[(size_t)(y-dy)*w+x] < 2) continue;
        int across = x+dx >= 0 && x+dx < w, down = y+dy >= 0 && y+dy < h;
        if ((across && source[(size_t)y*w+x+dx]) ||
            (down && source[(size_t)(y+dy)*w+x]) ||
            (across && down && source[(size_t)(y+dy)*w+x+dx])) continue;
        mask |= 1u << corner;
    }
    return mask;
}

static shp_frame *load_prepared_frame(FILE *f, int frame, int total, int w, int h,
                                      const uint8_t *source, int compression) {
    uint8_t header[8], record[16];
    const size_t area = (size_t)w * h;
    if (fread(header, sizeof header, 1, f) != 1 || memcmp(header, "R2E2", 4) ||
        le32(header + 4) != (uint32_t)total || fseek(f, 8 + 16 * frame, SEEK_SET) ||
        fread(record, sizeof record, 1, f) != 1 || le16(record + 12) != w || le16(record + 14) != h)
        return NULL;
    const uint32_t offset = le32(record), count = le32(record + 4), colors = le32(record + 8);
    if (count > area || colors > count || offset < 8u + 16u * (uint32_t)total ||
        offset > (64u << 20) - count * 8u ||
        image_bytes + area + (size_t)count * sizeof(sprite_edge) > 128u * 1024u * 1024u ||
        fseek(f, (long)offset, SEEK_SET)) return NULL;
    shp_frame *slot = (shp_frame *)calloc(1, sizeof *slot);
    if (!slot) return NULL;
    slot->prepared = 1;
    if (!count) return slot;
    slot->original = (uint8_t *)malloc(area);
    slot->edges = (sprite_edge *)malloc((size_t)count * sizeof *slot->edges);
    if (!slot->original || !slot->edges ||
        !unpack_indexed_frame(slot->original, source, (size_t)(w * 2 + 2) * h, w, h, compression) ||
        fread(slot->edges, 8, count, f) != count) goto invalid;
    uint32_t previous = 0;
    for (uint32_t i = 0; i < count; ++i) {
        sprite_edge *edge = slot->edges + i;
        edge->position = le32((const uint8_t *)&edge->position);
        const uint32_t position = edge->position & 0x0fffffffu;
        int x = (int)(position & 65535u), y = (int)(position >> 16);
        if (x >= w || y >= h || (i && i != colors && position <= previous) ||
            !slot->original[(size_t)y * w + x]) goto invalid;
        previous = position;
    }
    slot->edge_count = count;
    slot->color_edges = colors;
    image_bytes += area + (size_t)count * sizeof *slot->edges;
    return slot;

invalid:
    free(slot->original);
    free(slot->edges);
    free(slot);
    return NULL;
}

static shp_frame *load_indexed_frame(indexed_shape *shape, const uint8_t *source, int frame, int total) {
    for (shp_frame *f = shape->frames; f; f = f->next)
        if (f->number == frame) return f;
    if (decoded_frames >= MAX_DECODED_FRAMES) return NULL;
    const uint8_t *original = source + 8 + frame * 24;
    int w = le16(original + 4), h = le16(original + 6);
    uint32_t offset = le32(original + 20);
    const size_t area = (size_t)w * h;
    if (!dimensions(w, h) || area > 1024u * 1024u ||
        offset < 8u + 24u * (unsigned int)total ||
        offset >= 16u * 1024u * 1024u || original[8] > 3) return NULL;

    char filename[MAX_DIR + 80];
    snprintf(filename, sizeof filename, "%s/indexed/%s", pack_dir, shape->file);
    FILE *f = fopen(filename, "rb");
    if (!f) return NULL;
    shp_frame *slot;
    if (hex_file(shape->file, ".r2e")) {
        slot = load_prepared_frame(f, frame, total, w, h, source + offset, original[8]);
        fclose(f);
        if (!slot) return NULL;
        goto cache;
    }
    if (image_bytes + area * 5 > 128u * 1024u * 1024u) {
        fclose(f);
        return NULL;
    }
    uint8_t header[8], record[24];
    if (fread(header, sizeof header, 1, f) != 1 || le16(header + 6) != total ||
        fseek(f, 8 + 24 * frame, SEEK_SET) || fread(record, sizeof record, 1, f) != 1 ||
        le16(record + 4) != w * 2 || le16(record + 6) != h * 2 ||
        le32(record + 20) < 8u + 24u * (unsigned int)total ||
        le32(record + 20) >= 64u * 1024u * 1024u || fseek(f, (long)le32(record + 20), SEEK_SET)) {
        fclose(f);
        return NULL;
    }
    const size_t max_bytes = (size_t)(w * 4 + 2) * h * 2;
    uint8_t *compressed = (uint8_t *)malloc(max_bytes);
    slot = (shp_frame *)calloc(1, sizeof *slot);
    if (slot) {
        slot->original = (uint8_t *)malloc(area);
        slot->enhanced = (uint8_t *)malloc(area * 4);
    }
    size_t length = compressed ? fread(compressed, 1, max_bytes, f) : 0;
    fclose(f);
    if (!slot || !slot->original || !slot->enhanced || !length ||
        !unpack_indexed_frame(slot->original, source + offset, (size_t)(w * 2 + 2)*h, w, h, original[8]) ||
        !unpack_indexed_frame(slot->enhanced, compressed, length, w * 2, h * 2, record[8])) {
        if (slot) { free(slot->original); free(slot->enhanced); free(slot); }
        free(compressed);
        return NULL;
    }
    free(compressed);
    // Keep changed subpixels and silhouette corners. The opaque interior
    // already has the right color in the base picture.
    size_t edge_count = 0;
    for (int y = 0; y < h; ++y) {
        const uint8_t *row = slot->enhanced + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x) {
            const uint8_t index = slot->original[(size_t)y * w + x];
            if (shape_edge(index, row + x * 2, w * 2) || silhouette_corners(slot->original,w,h,x,y))
                ++edge_count;
        }
    }
    size_t edge_bytes = edge_count * sizeof *slot->edges;
    if (edge_count && image_bytes + area * 5 + edge_bytes <= 128u * 1024u * 1024u) {
        slot->edges = (sprite_edge *)malloc(edge_bytes);
        if (slot->edges) {
            for (int y = 0; y < h; ++y) {
                const uint8_t *row = slot->enhanced + (size_t)y * w * 4;
                for (int x = 0; x < w; ++x) {
                    const uint8_t index = slot->original[(size_t)y * w + x];
                    unsigned outline = silhouette_corners(slot->original,w,h,x,y);
                    const uint8_t *top = row + x * 2, *bottom = top + w * 2;
                    if (shape_edge(index, top, w * 2) || outline) {
                        slot->edges[slot->edge_count++] = (sprite_edge){
                            outline << 28 | (uint32_t)y << 16 | (unsigned)x,
                            {top[0], top[1], bottom[0], bottom[1]}
                        };
                    }
                }
            }
        }
    }
    image_bytes += area * 5 + slot->edge_count * sizeof *slot->edges;
cache:
    slot->w = w; slot->h = h; slot->number = frame;
    slot->next = shape->frames;
    shape->frames = slot;
    ++decoded_frames;
    return slot;
}

static int get_palette(uint32_t blitter, uint16_t table[256]) {
    const uint32_t vt = mem32(blitter);
    uint32_t palette, remap = 0;
    // The translated 16-bit blitters used by RA2 1.006. Leave translucency,
    // shadows and alpha-dependent variants to their original implementation.
    switch (vt) {
    case 0x79E140: case 0x79E0F8: case 0x79E08C:
    case 0x79E42C: case 0x79E43C: case 0x79E3BC: case 0x79E31C:
        palette = mem32(blitter + 4);
        break;
    case 0x79E134: case 0x79E0EC: case 0x79E080:
    case 0x79E41C: case 0x79E3AC: case 0x79E30C:
        remap = mem32(blitter + 4);
        if (!remap || !(remap = mem32(remap))) return 0;
        palette = mem32(blitter + 8);
        break;
    default:
        return 0;
    }
    if (!palette) return 0;
    if (!remap) memcpy(table, guest(palette), sizeof(uint16_t) * 256);
    else {
        const uint8_t *map = (const uint8_t *)guest(remap);
        const uint16_t *colors = (const uint16_t *)guest(palette);
        for (int i = 0; i < 256; ++i) table[i] = colors[map[i]];
    }
    return 1;
}

void ra2_hd_shape(uint32_t dest, uint32_t address, int frame, uint32_t target_rect,
                   uint32_t source_rect, uint32_t clip_rect, uint32_t blitter) {
    if (!shape_count || !dest || !address || !target_rect || !source_rect || !clip_rect || !blitter ||
        mem32(dest + 16) != 2) return;
    if (address == menu_skin[0] || address == menu_skin[1]) return;
    const uint8_t *source = (const uint8_t *)guest(address);
    const int count = le16(source + 6);
    if (le16(source) != 0 || count == 0 || count > 4096 || frame < 0 || frame >= count) return;
    art_rect target, crop, clip;
    memcpy(&target, guest(target_rect), sizeof target);
    memcpy(&crop, guest(source_rect), sizeof crop);
    memcpy(&clip, guest(clip_rect), sizeof clip);
    if (!valid_rect(target) || !valid_rect(crop) || !valid_rect(clip)) return;
    art_placement p = {0};
    lock_art();
    indexed_shape *shape = find_shape(address, source, 8u + 24u * (unsigned int)count);
    if (shape && get_palette(blitter, p.palette)) p.shape = load_indexed_frame(shape, source, frame, count);
    if (p.shape && (!p.shape->prepared || p.shape->edge_count) && crop.x >= 0 && crop.y >= 0 && crop.x + target.w <= p.shape->w &&
        crop.y + target.h <= p.shape->h) {
        int x = maximum(clip.x, target.x), y = maximum(clip.y, target.y);
        p.surface = dest;
        p.source = (art_rect){crop.x + x - target.x, crop.y + y - target.y,
            minimum(clip.x + clip.w, target.x + target.w) - x, minimum(clip.y + clip.h, target.y + target.h) - y};
        p.x = x; p.y = y;
        stamp(p);
    }
    unlock_art();
}

static int matches_raster(const pcx_image *asset, const uint8_t *frame, int pitch, int x, int y) {
    int yes = 0, total = 0;
    for (int i = 0; i < 32; ++i) {
        int p = (int)(((uint32_t)i * 2654435761u) % (uint32_t)(asset->w * asset->h));
        uint16_t pixel = asset->original[p];
        if (pixel == 0xf81f) continue;
        ++total;
        const uint16_t *row = (const uint16_t *)(frame + (size_t)(y + p / asset->w) * pitch);
        if (row[x + p % asset->w] == pixel) ++yes;
        else if (total - yes > 7) return 0;
    }
    return yes >= 16 && yes * 5 >= total * 4;
}

/* Some dialogs copy indexed bitmaps directly into a window surface. A few
 * exact RGB565 anchors can find those bitmaps in the completed picture.
 * Per-pixel comparison during composition still preserves text and clipping. */
static void locate_rasters(const uint8_t *frame, int pitch, int w, int h, uint32_t surface) {
    if (!anchor_count || w > 1600 || h > 1200) return;
    // Visit one strip per call. Asset anchors can be at any row, but a
    // full-frame scan delays input on busy or frequently redrawn screens.
    unsigned strip = detect_every++ % 16;
    int start = (int)(strip * (unsigned)h / 16);
    int end = minimum(h - 1, (int)((strip + 1) * (unsigned)h / 16));
    int found = 0;
    for (int y = start; y < end && found < 4; ++y) {
        const uint16_t *row = (const uint16_t *)(frame + (size_t)y * pitch);
        for (int x = 0; x < w - 5 && found < 4; ++x) {
            if (!row[x] || row[x] == row[x + 1]) continue;
            uint32_t key = pair_key(row[x], row[x+1]);
            for (int i = anchor_head[bucket(key)]; i; i = anchors[i-1].next) {
                const raster_anchor *a = anchors + i - 1;
                if (a->key != key) continue;
                const pcx_image *asset = a->image;
                const int left = x - a->x, top = y - a->y;
                if (left < 0 || top < 0 || left + asset->w > w || top + asset->h > h) continue;
                const uint16_t *p = asset->original + (size_t)a->y * asset->w + a->x;
                if (row[x+2] != p[2] || row[x+3] != p[3] || row[x+4] != p[4] || row[x+5] != p[5]) continue;
                if (!matches_raster(asset, frame, pitch, left, top)) continue;
                stamp((art_placement){.surface = surface, .image = a->image,
                      .source = {0, 0, asset->w, asset->h}, .x = left, .y = top});
                ++found;
            }
        }
    }
}

static int at_order(const void *a, const void *b) {
    uint64_t left = (*(const art_placement * const *)a)->stamp;
    uint64_t right = (*(const art_placement * const *)b)->stamp;
    return left < right ? -1 : left > right;
}

static art_rect clip_placement(const art_placement *p, int w, int h) {
    int x = maximum(0, p->x), y = maximum(0, p->y);
    return (art_rect){x, y, minimum(w, p->x + p->source.w) - x, minimum(h, p->y + p->source.h) - y};
}

static void rect_union(art_rect *r, art_rect other) {
    if (other.w <= 0 || other.h <= 0) return;
    if (r->w <= 0 || r->h <= 0) {
        *r = other;
        return;
    }
    int x = minimum(r->x, other.x), y = minimum(r->y, other.y);
    r->w = maximum(r->x + r->w, other.x + other.w) - x;
    r->h = maximum(r->y + r->h, other.y + other.h) - y;
    r->x = x;
    r->y = y;
}

static uint32_t expand565(uint16_t p) {
    uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    return 0xff000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

static uint32_t average_rgb4(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t rb = ((a & 0xFF00FFu) + (b & 0xFF00FFu) + (c & 0xFF00FFu) + (d & 0xFF00FFu)) / 4;
    uint32_t g = ((a & 0x00FF00u) + (b & 0x00FF00u) + (c & 0x00FF00u) + (d & 0x00FF00u)) / 4;
    return 0xFF000000u | (rb & 0xFF00FFu) | (g & 0x00FF00u);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
enum { GLYPH_SIZE = 32, GLYPH_SLOTS = 2048 };
static struct glyph_stamp {
    uint32_t coverage[GLYPH_SIZE];
    uint16_t background[GLYPH_SIZE * GLYPH_SIZE];
    uint16_t color;
    art_rect area;
} glyphs[GLYPH_SLOTS];

void ra2_hd_glyph(uint32_t base, uint32_t start, int stride, int w, int h,
                  uint32_t bitmap, int bitmap_stride, uint16_t color) {
    if (!glyph_on || !base || !bitmap || !color || start < base || (start - base) % 2 ||
        stride < 320 || stride > 8192 || w < 1 || h < 1 || w > GLYPH_SIZE || h > GLYPH_SIZE ||
        bitmap_stride < (w + 7) / 8 || bitmap_stride > 32) return;
    uint32_t surfaces[] = {mem32(VISIBLE_SURFACE), mem32(HIDDEN_SURFACE), mem32(COMPOSITE_SURFACE)};
    int width = 0, height = 0, pitch = 0, bpp = 0;
    uint8_t *pixels = NULL;
    for (unsigned i = 0; i < sizeof surfaces / sizeof surfaces[0]; ++i) {
        uint32_t surface = surfaces[i];
        if (surface && hle_dd_surface_pixels(mem32(surface + 0x1C), &pixels, &width, &height, &pitch, &bpp) &&
            pixels == guest(base) && bpp == 16 && pitch == stride * 2) break;
        pixels = NULL;
    }
    if (!pixels) return;
    int x = (int)((start - base) / 2 % stride), y = (int)((start - base) / 2 / stride);
    if (x + w > width || y + h > height) return;
    unsigned slot = ((unsigned)x * 131 ^ (unsigned)y * 37 ^ color) & (GLYPH_SLOTS - 1);
    const uint8_t *mask = (const uint8_t *)guest(bitmap);
    lock_art();
    struct glyph_stamp *g = glyphs + slot;
    g->area = (art_rect){x,y,w,h};
    g->color = color;
    for (int row = 0; row < h; ++row) {
        uint32_t bits = 0;
        for (int col = 0; col < w; ++col)
            if (mask[row * bitmap_stride + col / 8] & (128u >> (col % 8))) bits |= 1u << col;
        g->coverage[row] = bits;
        memcpy(g->background + row * GLYPH_SIZE, pixels + (size_t)(y + row) * pitch + x * 2, w * 2);
    }
    unlock_art();
}

static int glyph_ink(const struct glyph_stamp *g, int x, int y) {
    return x >= 0 && x < g->area.w && y >= 0 && y < g->area.h && ((g->coverage[y] >> x) & 1);
}

static art_rect paint_glyphs(const uint8_t *frame, int pitch, int width, int height,
                              uint32_t *overlay, int scale) {
    art_rect dirty = {0};
    if (!glyph_on || scale != 2) return dirty;
    unsigned painted = 0;
    for (unsigned i = 0; i < GLYPH_SLOTS; ++i) {
        const struct glyph_stamp *g = glyphs + i;
        art_rect r = g->area;
        if (!r.w || r.x + r.w > width || r.y + r.h > height) continue;
        int match = 1, ink = 0;
        for (int y = 0; match && y < r.h; ++y) {
            const uint16_t *row = (const uint16_t *)(frame + (size_t)(r.y+y) * pitch) + r.x;
            uint32_t bits = g->coverage[y];
            while (bits && match) {
                unsigned x = (unsigned)__builtin_ctz(bits);
                bits &= bits - 1;
                match = row[x] == g->color;
                ++ink;
            }
        }
        if (!match || ink < 4) continue;
        unsigned per_glyph = 0;
        for (int y = 0; y < r.h; ++y) {
            const uint16_t *row = (const uint16_t *)(frame + (size_t)(r.y+y) * pitch) + r.x;
            for (int x = 0; x < r.w; ++x) {
                if (glyph_ink(g,x,y) || row[x] != g->background[y*GLYPH_SIZE+x]) continue;
                for (int sub = 0; sub < 4; ++sub) {
                    if (!glyph_ink(g,x+(sub%2 ? 1 : -1),y) || !glyph_ink(g,x,y+(sub/2 ? 1 : -1))) continue;
                    uint32_t *pixel = overlay + (size_t)(2*(r.y+y)+sub/2) * (width*2) + 2*(r.x+x)+sub%2;
                    *pixel = (expand565(g->color) & 0xFFFFFFu) | 0xA0000000u;
                    ++per_glyph;
                }
            }
        }
        if (per_glyph) {
            painted += per_glyph;
            rect_union(&dirty, (art_rect){2*r.x,2*r.y,2*r.w,2*r.h});
        }
    }
    static int logged;
    if (painted && !logged++) fprintf(stderr, "[hd-artwork] subpixel text overlay active (%u samples)\n", painted);
    return dirty;
}
#endif

static int terrain_distance(uint16_t a, uint16_t b) {
    return abs((a >> 11) - (b >> 11)) + abs(((a >> 5) & 63) - ((b >> 5) & 63)) +
           abs((a & 31) - (b & 31));
}

static uint32_t terrain_corner(uint16_t center, uint16_t a, uint16_t b, uint16_t diagonal) {
    if (!a || !b || !diagonal || a == center || b == center) return 0;
    int edge = minimum(terrain_distance(center, a), terrain_distance(center, b));
    if (edge < 11 || terrain_distance(a, b) * 3 > edge ||
        terrain_distance(diagonal, a) * 2 > edge) return 0;
    uint32_t base = expand565(center);
    return average_rgb4(base, base, expand565(a), expand565(b));
}

/* The tile surface already joins the neighbouring isometric tiles. Sample that
 * plane before the final scene's objects and effects. The live framebuffer
 * is the mask, so fog, selection, units and shadows keep their own pixels. */
static art_rect paint_terrain(const uint8_t *frame, int pitch, int width, int height,
                              uint32_t *overlay, int scale) {
    art_rect dirty = {0};
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (!terrain_on || !(mem32(0xA40D0Bu) & 255) || scale > 2) return dirty;
    uint32_t tile_surface = mem32(0x839944u);
    int tw, th, tp, bpp;
    uint8_t *tile;
    if (!tile_surface || !hle_dd_surface_pixels(mem32(tile_surface + 0x1C), &tile, &tw, &th, &tp, &bpp) ||
        bpp != 16 || !tile || tp < 2 * tw) return dirty;
    int w = minimum(tw, width - 168), h = minimum(th, height - 32);
    if (w < 160 || h < 120) return dirty;
    int checked = 0, matched = 0;
    for (int y = h / 20; y < h; y += h / 20)
        for (int x = w / 20; x < w; x += w / 20) {
            uint16_t base = ((const uint16_t *)(tile + (size_t)y * tp))[x];
            uint16_t shown = ((const uint16_t *)(frame + (size_t)y * pitch))[x];
            if (base && shown) ++checked, matched += base == shown;
        }
    if (checked < 8 || matched * 2 < checked) return dirty;

    int stride = width * scale;
    int left = w, top = h, right = 0, bottom = 0;
    unsigned painted = 0;
    for (int y = 1; y < h - 1; ++y) {
        const uint16_t *src = (const uint16_t *)(tile + (size_t)y * tp);
        const uint16_t *above = (const uint16_t *)(tile + (size_t)(y - 1) * tp);
        const uint16_t *below = (const uint16_t *)(tile + (size_t)(y + 1) * tp);
        const uint16_t *live = (const uint16_t *)(frame + (size_t)y * pitch);
        const uint16_t *live_above = (const uint16_t *)(frame + (size_t)(y - 1) * pitch);
        const uint16_t *live_below = (const uint16_t *)(frame + (size_t)(y + 1) * pitch);
        uint32_t *out = overlay + (size_t)(y * scale) * stride;
        for (int x = 1; x < w - 1; ++x) {
            uint16_t center = src[x];
            if (!center || center != live[x] || out[x * scale] || live[x-1] != src[x-1] ||
                live[x+1] != src[x+1] || live_above[x] != above[x] || live_below[x] != below[x]) continue;
            uint32_t corners[4] = {
                terrain_corner(center, src[x-1], above[x], above[x-1]),
                terrain_corner(center, src[x+1], above[x], above[x+1]),
                terrain_corner(center, src[x-1], below[x], below[x-1]),
                terrain_corner(center, src[x+1], below[x], below[x+1]),
            };
            if (!(corners[0] | corners[1] | corners[2] | corners[3])) continue;
            uint32_t *dst = out + x * scale;
            if (scale == 2) {
                if (!dst[0]) dst[0] = corners[0];
                if (!dst[1]) dst[1] = corners[1];
                if (!dst[stride]) dst[stride] = corners[2];
                if (!dst[stride+1]) dst[stride+1] = corners[3];
            } else {
                uint32_t base = expand565(center);
                *dst = average_rgb4(corners[0] ? corners[0] : base, corners[1] ? corners[1] : base,
                                    corners[2] ? corners[2] : base, corners[3] ? corners[3] : base);
            }
            left = minimum(left, x); top = minimum(top, y);
            right = maximum(right, x + 1); bottom = maximum(bottom, y + 1);
            ++painted;
        }
    }
    if (painted) {
        static int logged;
        if (!logged++) fprintf(stderr, "[hd-artwork] terrain plane %dx%d, %u edge pixels in first frame (%dx sampling)\n",
                               w, h, painted, scale);
        dirty = (art_rect){left * scale, top * scale, (right-left)*scale, (bottom-top)*scale};
    }
#else
    (void)frame; (void)pitch; (void)width; (void)height; (void)overlay; (void)scale;
#endif
    return dirty;
}

static uint32_t average_shape(const uint8_t *top, const uint8_t *bottom,
                              uint8_t original, const uint32_t colors[256]) {
    return average_rgb4(colors[top[0] ? top[0] : original], colors[top[1] ? top[1] : original],
                        colors[bottom[0] ? bottom[0] : original], colors[bottom[1] ? bottom[1] : original]);
}

static uint32_t average_pcx(const uint32_t *top, int stride, uint16_t source) {
    uint32_t base = expand565(source);
    const uint32_t *bottom = top + stride;
    return average_rgb4(top[0] >> 24 ? top[0] : base, top[1] >> 24 ? top[1] : base,
                        bottom[0] >> 24 ? bottom[0] : base, bottom[1] >> 24 ? bottom[1] : base);
}

static void cache_smooth_pcx(pcx_image *asset) {
    size_t bytes = (size_t)asset->w * asset->h * sizeof *asset->smooth;
    if (asset->smooth || image_bytes + bytes > 128u * 1024u * 1024u) return;
    char path[MAX_DIR + 96];
    snprintf(path, sizeof path, "%s/images/%.64s.smooth.png", pack_dir, asset->file);
    int w, h;
    uint8_t *rgba = NULL;
    if (stbi_info(path, &w, &h, NULL) && w == asset->w && h == asset->h)
        rgba = stbi_load(path, &w, &h, NULL, 4);
    if (rgba) {
        asset->smooth = (uint32_t *)rgba;
        for (size_t i = 0; i < bytes / sizeof *asset->smooth; ++i) {
            const uint8_t *pixel = rgba + i * 4;
            asset->smooth[i] = 0xff000000u | (uint32_t)pixel[0] << 16 | (uint32_t)pixel[1] << 8 | pixel[2];
        }
        image_bytes += bytes;
        if (verbose) fprintf(stderr, "[hd-artwork] applying prebuilt Smooth image\n");
        return;
    }
    asset->smooth = (uint32_t *)malloc(bytes);
    if (!asset->smooth) return;
    image_bytes += bytes;
    for (int y = 0; y < asset->h; ++y) {
        uint32_t *out = asset->smooth + (size_t)y * asset->w;
        const uint16_t *base = asset->original + (size_t)y * asset->w;
        const uint32_t *hd = asset->enhanced + (size_t)y * asset->w * 4;
        for (int x = 0; x < asset->w; ++x)
            out[x] = average_pcx(hd + x * 2, asset->w * 2, base[x]);
    }
}

static int paint_pcx(const art_placement *p, const uint8_t *frame, int pitch, int stride,
                     int scale, int subpixel, int smooth, uint32_t *canvas, art_rect clip) {
    pcx_image *asset = p->image;
    int sx0 = p->source.x + clip.x - p->x, sy0 = p->source.y + clip.y - p->y;
    int equal = 0, checked = 0;
    // Guard retained placements on menu transitions. Then preserve text,
    // cursors and later draws by checking the live source pixel individually.
    int step = maximum(1, (clip.w * clip.h) / 64);
    for (int i = 0; i < clip.w * clip.h; i += step) {
        int x = i % clip.w, y = i / clip.w;
        uint16_t sample = asset->original[(size_t)(sy0 + y) * asset->w + sx0 + x];
        if (sample == 0xf81f) continue;
        checked++;
        if (((const uint16_t *)(frame + (size_t)(clip.y + y) * pitch))[clip.x + x] == sample) equal++;
    }
    if (!checked || equal * 2 < checked) return -1;
    if (smooth) cache_smooth_pcx(asset);
    int painted = 0;
    for (int y = 0; y < clip.h; ++y) {
        const uint16_t *raw = (const uint16_t *)(frame + (size_t)(clip.y + y) * pitch) + clip.x;
        const uint16_t *match = asset->original + (size_t)(sy0 + y) * asset->w + sx0;
        const uint32_t *hd = asset->enhanced + (size_t)(2 * (sy0 + y) + subpixel) * asset->w * 2 + 2 * sx0 + subpixel;
        uint32_t *out = canvas + (size_t)(scale * (clip.y + y)) * stride + scale * clip.x;
        const uint32_t *cached = asset->smooth ? asset->smooth + (size_t)(sy0+y)*asset->w + sx0 : NULL;
        for (int x = 0; x < clip.w; ++x) {
            if (raw[x] != match[x] || match[x] == 0xf81f) continue;
            if (smooth) {
                uint32_t pixel = cached ? cached[x] : average_pcx(hd + 2*x, asset->w*2, match[x]);
                if (pixel && !(out[x] >> 24)) { out[x] = pixel; ++painted; }
                continue;
            }
            if (scale == 2) {
                const uint32_t *top = hd + 2 * x, *bottom = top + asset->w * 2;
                uint32_t *dst = out + 2 * x;
                if (top[0] >> 24 && !(dst[0] >> 24)) dst[0] = top[0];
                if (top[1] >> 24 && !(dst[1] >> 24)) dst[1] = top[1];
                if (bottom[0] >> 24 && !(dst[stride] >> 24)) dst[stride] = bottom[0];
                if (bottom[1] >> 24 && !(dst[stride + 1] >> 24)) dst[stride + 1] = bottom[1];
                ++painted;
                continue;
            }
            for (int y2 = 0; y2 < scale; ++y2)
                for (int x2 = 0; x2 < scale; ++x2) {
                    uint32_t pixel = hd[(size_t)(2 * y2 / scale) * asset->w * 2 + 2 * x + 2 * x2 / scale];
                    uint32_t *dst = out + (size_t)y2 * stride + scale * x + x2;
                    if (pixel >> 24 && !(*dst >> 24)) *dst = pixel;
                }
            ++painted;
        }
    }
    return painted;
}

static int paint_shape_edges(const art_placement *p, const uint8_t *frame, int pitch,
                             int width, int height, int stride, int scale, int subpixel, int smooth,
                             uint32_t *canvas, art_rect clip,
                             const uint32_t colors[256]) {
    const shp_frame *shape = p->shape;
    const int origin_x = p->x - p->source.x, origin_y = p->y - p->source.y;
    const int x1 = clip.x + clip.w, y1 = clip.y + clip.h;
    int painted = 0;
    const size_t count = shape->prepared && scale == 1 ? shape->color_edges : shape->edge_count;
    for (size_t edge = 0; edge < count; ++edge) {
        const sprite_edge *item = shape->edges + edge;
        unsigned encoded = item->position, outline = encoded >> 28;
        int sx = (int)(encoded & 0xffffu), sy = (int)((encoded >> 16) & 4095u);
        int x = origin_x + sx, y = origin_y + sy;
        if (x < clip.x || x >= x1 || y < clip.y || y >= y1) continue;
        const uint16_t *raw = (const uint16_t *)(frame + (size_t)y * pitch);
        uint8_t match = shape->original[(size_t)sy * shape->w + sx];
        if (raw[x] != p->palette[match]) continue;
        const uint8_t *hd = item->indices;
        uint32_t *out = canvas + (size_t)(scale * y) * stride + scale * x;
        if (scale == 1) {
            if (*out >> 24) continue;
            uint8_t sample = hd[3 * subpixel];
            uint32_t color = smooth ? average_shape(hd, hd + 2, match, colors) : colors[sample ? sample : match];
            if (color != colors[match]) { *out = color; ++painted; }
            continue;
        }
        for (int dy = 0; dy < scale; ++dy) {
            const uint8_t *row = hd + 2 * (2 * dy / scale + subpixel);
            for (int dx = 0; dx < scale; ++dx) {
                uint8_t index = row[2 * dx / scale];
                uint32_t *pixel = out + (size_t)dy * stride + dx;
                if (index && index != match && !(*pixel >> 24)) {
                    *pixel = colors[index];
                    ++painted;
                }
            }
        }
        /* Shade only the outside quarter of an opaque corner. The adjacent
         * transparent pixels provide a background sample if they agree;
         * no pixels beyond the original silhouette are overwritten. */
        if (scale == 2 && outline && x > 0 && x+1 < width && y > 0 && y+1 < height) {
            for (int corner = 0; corner < 4; ++corner) {
                uint32_t *dst = out + (corner & 1) + (corner >> 1)*stride;
                if (!(outline & (1u << corner)) || *dst >> 24) continue;
                int dx = corner & 1 ? 1 : -1, dy = corner & 2 ? 1 : -1;
                const uint16_t *adjacent = (const uint16_t *)(frame + (size_t)(y+dy)*pitch);
                uint16_t backdrop = adjacent[x+dx];
                if (terrain_distance(backdrop,raw[x+dx]) > 12 || terrain_distance(backdrop,adjacent[x]) > 12)
                    continue;
                uint32_t base = colors[match], background = expand565(backdrop);
                if (base == background) continue;
                *dst = average_rgb4(base,base,background,background);
                ++painted;
            }
        }
    }
    return painted;
}

static int paint_shape(const art_placement *p, const uint8_t *frame, int pitch, int width, int height, int stride,
                       int scale, int subpixel, int smooth, uint32_t *canvas, art_rect clip) {
    const shp_frame *shape = p->shape;
    if (shape->prepared && scale == 1 && !shape->color_edges) return -1;
    int sx0 = p->source.x + clip.x - p->x, sy0 = p->source.y + clip.y - p->y;
    int equal = 0, checked = 0;
    int step = maximum(1, (clip.w * clip.h) / 64);
    for (int i = 0; i < clip.w * clip.h; i += step) {
        int x = i % clip.w, y = i / clip.w;
        uint8_t index = shape->original[(size_t)(sy0 + y) * shape->w + sx0 + x];
        if (!index) continue;
        ++checked;
        if (((const uint16_t *)(frame + (size_t)(clip.y + y) * pitch))[clip.x + x] == p->palette[index]) ++equal;
    }
    if (!checked || equal * 2 < checked) return -1;
    uint32_t colors[256];
    for (int i = 1; i < 256; ++i) colors[i] = expand565(p->palette[i]);
    if (shape->prepared || (shape->edges && (scale == 2 || shape->edge_count < (size_t)clip.w * clip.h / 4)))
        return paint_shape_edges(p, frame, pitch, width, height, stride, scale, subpixel, smooth, canvas, clip, colors);
    int painted = 0;
    for (int y = 0; y < clip.h; ++y) {
        const uint16_t *raw = (const uint16_t *)(frame + (size_t)(clip.y + y) * pitch) + clip.x;
        const uint8_t *match = shape->original + (size_t)(sy0 + y) * shape->w + sx0;
        const uint8_t *hd = shape->enhanced + (size_t)(2 * (sy0 + y) + subpixel) * shape->w * 2 + 2 * sx0 + subpixel;
        uint32_t *out = canvas + (size_t)(scale * (clip.y + y)) * stride + scale * clip.x;
        for (int x = 0; x < clip.w; ++x) {
            if (!match[x] || raw[x] != p->palette[match[x]]) continue;
            if (smooth) {
                const uint8_t *top = hd + 2 * x;
                uint32_t color = average_shape(top, top + shape->w * 2, match[x], colors);
                if (color != colors[match[x]] && !(out[x] >> 24)) { out[x] = color; ++painted; }
                continue;
            }
            for (int y2 = 0; y2 < scale; ++y2)
                for (int x2 = 0; x2 < scale; ++x2) {
                    const uint8_t index = hd[(size_t)(2 * y2 / scale) * shape->w * 2 + 2 * x + 2 * x2 / scale];
                    if (index != 0 && index != match[x]) {
                        uint32_t *pixel = out + (size_t)y2 * stride + scale * x + x2;
                        // Preserve the more precise vehicle overlay on top.
                        if (!(*pixel >> 24)) {
                            *pixel = colors[index];
                            ++painted;
                        }
                    }
                }
        }
    }
    return painted;
}

static art_rect last_art;
static int canvas_w, canvas_h, canvas_scale;
static uint32_t *last_canvas;

int hdart_overlay(const uint8_t *frame, int pitch, int width, int height, uint32_t *overlay,
                   int scale, int single_sample, int *x, int *y, int *w, int *h) {
    if (!hdart_available() && !terrain_on && !glyph_on)
        return hdvox_overlay(frame, pitch, width, height, overlay, scale, single_sample, x, y, w, h);
    art_rect old = last_art;
    const int same_canvas = overlay == last_canvas && width == canvas_w && height == canvas_h;
    if (same_canvas) {
        for (int row = old.y; row < old.y + old.h; ++row)
            memset(overlay + (size_t)row * width * canvas_scale + old.x, 0, old.w * sizeof *overlay);
    }
    int vox = hdvox_overlay(frame, pitch, width, height, overlay, scale, single_sample, x, y, w, h);
    int display = single_sample == 1 || single_sample == 2 ? 1 : (vox ? vox : minimum(2, scale));
    // Sample the 2x artwork at the same point as the previous nearest
    // overlay. At 3x, its middle subpixel maps to the first 2x subpixel.
    int smooth = single_sample == 2;
    int subpixel = single_sample == 1 && (!vox || (scale == 2 && !ra2_vox_aa));
    if (!same_canvas || display != canvas_scale) {
        if (!vox) memset(overlay, 0, (size_t)width * height * display * display * sizeof *overlay);
        old = (art_rect){0};
    }

    // Art goes above the original framebuffer, with vanilla pixels masking
    // clipped and overwritten regions. The game still owns its draw order.
    art_rect written = {0};
    uint32_t surface = mem32(VISIBLE_SURFACE), hidden = mem32(HIDDEN_SURFACE);
    uint32_t composite = mem32(COMPOSITE_SURFACE);
    const art_placement *visible[MAX_PLACEMENTS];
    size_t count = 0;
    lock_art();
    if (surface) {
        locate_rasters(frame, pitch, width, height, surface);
        for (size_t i = 0; i < placement_count; ++i) {
            uint32_t where = placed[i].surface;
            if (where == surface || (placed[i].image && (where == hidden || where == composite)))
                visible[count++] = placed + i;
        }
        qsort(visible, count, sizeof *visible, at_order);
        int budget = ART_PIXEL_BUDGET;
        // Test the most recent draws first when a scene contains more art
        // than can be composited in one frame.
        for (size_t i = count; i-- > 0 && budget > 0;) {
            const art_placement *p = visible[i];
            art_rect r = clip_placement(p, width, height);
            if (r.w <= 0 || r.h <= 0) continue;
            if (verbose && p->image && presented_pcx++ < 8)
                fprintf(stderr, "[hd-artwork] comparing PCX placement at %d,%d (%dx%d)\n", r.x,r.y,r.w,r.h);
            int painted = p->shape ? paint_shape(p, frame, pitch, width, height, width * display, display, subpixel, smooth, overlay, r)
                                   : paint_pcx(p, frame, pitch, width * display, display, subpixel, smooth, overlay, r);
            if (painted >= 0) budget -= r.w * r.h;
            if (painted > 0) {
                if (p->shape) {
                    if (!shapes_displayed++)
                        fprintf(stderr, "[hd-artwork] applying %s indexed SHP frames\n",
                                p->shape->prepared ? "prebuilt sparse" : "legacy");
                } else if (!displayed++) fprintf(stderr, "[hd-artwork] applying prepared PCX artwork\n");
                rect_union(&written, (art_rect){r.x * display, r.y * display, r.w * display, r.h * display});
            }
        }
    }
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    rect_union(&written, paint_glyphs(frame, pitch, width, height, overlay, display));
#endif
    unlock_art();

    rect_union(&written, paint_terrain(frame, pitch, width, height, overlay, display));
    rect_union(&old, written);
    rect_union(&old, (art_rect){*x, *y, *w, *h});
    last_art = written;
    canvas_w = width; canvas_h = height; canvas_scale = display; last_canvas = overlay;
    *x = old.x; *y = old.y; *w = old.w; *h = old.h;
    return old.w > 0 || vox ? display : 0;
}
#else
void hdart_open(void) {}
int hdart_available(void) { return 0; }
int hdart_overlay(const uint8_t *f, int p, int w, int h, uint32_t *o, int s, int single_sample,
                   int *x, int *y, int *dw, int *dh) {
    return hdvox_overlay(f,p,w,h,o,s,single_sample,x,y,dw,dh);
}
#endif

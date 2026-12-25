// The 400x240 renderer against a second one that decides every pixel on its own.
//   test_wide FIRST COUNT     seeded random scenes
// Maps, tiles and pictures are separate allocations of the exact size, so that the address
// sanitizer sees every access outside of them.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ppu_wide.h"

enum { W = PPU_WIDE_W, H = PPU_WIDE_H, VRAM = 0x18000 };

static uint64_t seed_state;
static uint32_t rnd(void) { // xorshift64*
    seed_state ^= seed_state >> 12;
    seed_state ^= seed_state << 25;
    seed_state ^= seed_state >> 27;
    return (uint32_t)(seed_state * 0x2545F4914F6CDD1DULL >> 32);
}
static uint32_t below(uint32_t n) { return rnd() % n; }
static int chance(uint32_t percent) { return below(100) < percent; }

// --- the second renderer --------------------------------------------------

typedef struct { int r, g, b; } Rgb;
static Rgb rgb(uint32_t c) { return (Rgb){c & 31, c >> 5 & 31, c >> 10 & 31}; }
static Rgb halfway(Rgb a, Rgb b) { return (Rgb){(a.r + b.r) / 2, (a.g + b.g) / 2, (a.b + b.b) / 2}; }

typedef struct {
    int layer;      // 0 to 3 backgrounds, 4 sprites, 5 nothing
    int semi;
    int near;       // colour made of neighbours: a fade may round differently
    Rgb colour;
} Pixel;

static int tile_pixel(const uint8_t *tiles, uint32_t size, uint32_t at, int is256, int x, int y) {
    at += (uint32_t)(is256 ? y * 8 + x : y * 4 + x / 2);
    if (at >= size) return 0;
    return is256 ? tiles[at] : tiles[at] >> (x & 1) * 4 & 15;
}

// Palette index of a map entry's pixel, 0 for none.
static int cell_pixel(const PpuWideScene *s, int bg, uint32_t e, int x, int y) {
    uint32_t cnt = s->io[4 + bg], chars = (cnt >> 2 & 3) * 0x4000;
    int is256 = cnt >> 7 & 1, i;
    if (e & 0x400) x = 7 - x;
    if (e & 0x800) y = 7 - y;
    i = tile_pixel(s->vram, VRAM, chars + (e & 0x3FF) * (is256 ? 64 : 32), is256, x, y);
    return i && !is256 ? (int)(e >> 12) * 16 + i : i;
}

static Rgb far_source(const PpuWideScene *s, uint32_t x, uint32_t y) {
    const PpuWideFar *f = &s->far;
    uint32_t w = f->w * 8u, h = f->h * 8u, right = x / w, down = y / h;
    x %= w;
    y %= h;
    if (right & 1 && f->flags & PPU_FAR_MIRROR_X) x = w - 1 - x;
    if (down & 1 && f->flags & PPU_FAR_MIRROR_Y) y = h - 1 - y;
    return rgb(s->pal[cell_pixel(s, 0, (uint16_t)(f->map[y / 8 * f->w + x / 8] + f->add), x & 7, y & 7)]);
}

static Pixel far_pixel(const PpuWideScene *s, int x, int y) {
    // For each pixel of a step, twice its place in the artwork.
    static const int place[3][5] = {{0}, {0, 1, 2}, {0, 1, 2, 3, 4}}, in[3] = {1, 2, 3}, out[3] = {1, 3, 5};
    const PpuWideFar *f = &s->far;
    uint32_t n = (uint32_t)out[f->scale], u = f->x + (uint32_t)x, v = f->y + (uint32_t)y;
    uint32_t a = u / n * (uint32_t)in[f->scale] * 2 + (uint32_t)place[f->scale][u % n];
    uint32_t b = v / n * (uint32_t)in[f->scale] * 2 + (uint32_t)place[f->scale][v % n];
    Rgb top = halfway(far_source(s, a / 2, b / 2), far_source(s, (a + 1) / 2, b / 2));
    Rgb low = halfway(far_source(s, a / 2, (b + 1) / 2), far_source(s, (a + 1) / 2, (b + 1) / 2));
    return (Pixel){0, 0, (a | b) & 1, halfway(top, low)};
}

static int sprite_pixel(const PpuWideScene *s, const PpuWideSprite *o, int px, int py) {
    static const int wide[4][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}, {8, 8, 8, 8}};
    static const int high[4][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}, {8, 8, 8, 8}};
    int shape = o->a0 >> 14, size = o->a1 >> 14, w = wide[shape][size], h = high[shape][size];
    int turned = o->a0 >> 8 & 1, twice = o->a0 >> 9 & 1, is256 = o->a0 >> 13 & 1, x = px - o->x, y = py - o->y, i;
    if ((!turned && twice) || (o->a0 >> 10 & 3) >= 2) return 0;
    if (x < 0 || y < 0 || x >= w << (turned & twice) || y >= h << (turned & twice)) return 0;
    if (turned) {
        const int16_t *m = s->affine[o->a1 >> 9 & 31];
        int dx = x - (w << twice) / 2, dy = y - (h << twice) / 2;
        x = ((m[0] * dx + m[1] * dy) >> 8) + w / 2;
        y = ((m[2] * dx + m[3] * dy) >> 8) + h / 2;
        if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    } else {
        if (o->a1 & 0x1000) x = w - 1 - x;
        if (o->a1 & 0x2000) y = h - 1 - y;
    }
    uint32_t tile = (o->a2 & 0x3FFu) + (uint32_t)(y / 8 * (s->io[0] & 0x40 ? w / 8 << is256 : 32) + (x / 8 << is256));
    if (is256) tile &= ~1u;
    if (tile + (uint32_t)is256 >= o->tile_count) return 0;
    i = tile_pixel(o->tiles, o->tile_count * 32u, tile * 32, is256, x & 7, y & 7);
    return !i ? 0 : 256 + (is256 ? i : (o->a2 >> 12) * 16 + i);
}

static Rgb slow_pixel(const PpuWideScene *s, int x, int y, int *near) {
    uint32_t cnt = s->io[0], bld = s->io[40], effect = bld >> 6 & 3;
    int eva = s->io[41] & 31, evb = s->io[41] >> 8 & 31, evy = s->io[42] & 31, n = 0, object = 0, prio = 0, semi = 0;
    Pixel p[6];
    *near = 0;
    if (cnt & 0x80) return (Rgb){31, 31, 31};
    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;
    // The first sprite with a pixel here is the only one, whatever its priority.
    if (cnt & 0x1000)
        for (int i = 0; i < s->sprites && !object; i++)
            if ((object = sprite_pixel(s, &s->sprite[i], x, y)))
                prio = s->sprite[i].a2 >> 10 & 3, semi = (s->sprite[i].a0 >> 10 & 3) == 1;
    for (int q = 0; q < 4; q++) {
        if (object && prio == q) p[n++] = (Pixel){4, semi, 0, rgb(s->pal[object])};
        for (int bg = 1; bg <= 3; bg += 2) {
            const PpuWideTiles *t = bg == 1 ? &s->front : &s->room;
            int col = (x + t->fine_x) / 8, row = (y + t->fine_y) / 8, i;
            if (!(cnt >> 8 >> bg & 1) || (s->io[4 + bg] & 3) != q || col < t->first[row] || col >= t->end[row]) continue;
            if ((i = cell_pixel(s, bg, t->cell[row][col], (x + t->fine_x) & 7, (y + t->fine_y) & 7)))
                p[n++] = (Pixel){bg, 0, 0, rgb(s->pal[i])};
        }
    }
    if (cnt & 0x100) p[n++] = far_pixel(s, x, y);
    else p[n++] = (Pixel){5, 0, 0, rgb(s->pal[0])};

    Rgb c = p[0].colour;
    int first = bld >> p[0].layer & 1, second = n > 1 && bld >> 8 >> p[1].layer & 1;
    if (second && (p[0].semi || (effect == 1 && first))) {
        Rgb d = p[1].colour;
        c = (Rgb){(c.r * eva + d.r * evb) / 16, (c.g * eva + d.g * evb) / 16, (c.b * eva + d.b * evb) / 16};
        if (c.r > 31) c.r = 31;
        if (c.g > 31) c.g = 31;
        if (c.b > 31) c.b = 31;
    } else if (effect >= 2 && first && p[0].layer != 5) { // as in the classic picture, not the colour behind everything
        *near = p[0].near;
        if (effect == 2) c = (Rgb){c.r + (31 - c.r) * evy / 16, c.g + (31 - c.g) * evy / 16, c.b + (31 - c.b) * evy / 16};
        else c = (Rgb){c.r - c.r * evy / 16, c.g - c.g * evy / 16, c.b - c.b * evy / 16};
    }
    return c;
}

// --- random scenes --------------------------------------------------------

static uint8_t *vram, *loose[4];
static uint16_t loose_count[4], *map;
static PpuWideScene scene;

static void random_tiles(uint8_t *to, size_t size) {
    int kind = 0;
    for (size_t i = 0; i < size; i++) {
        if (i % 32 == 0) kind = (int)below(4); // empty, thin, full, any
        to[i] = kind == 0 ? 0 : kind == 1 && chance(80) ? 0 : (uint8_t)rnd();
        if (kind == 2) to[i] |= 0x11 << below(4); // no hole
    }
}

static void random_layer(PpuWideTiles *t) {
    int full = chance(60), runs = chance(60);
    t->fine_x = (uint8_t)below(8);
    t->fine_y = (uint8_t)below(8);
    for (int r = 0; r < PPU_WIDE_ROWS; r++) {
        int a = full ? 0 : (int)below(PPU_WIDE_COLS + 1), b = full ? PPU_WIDE_COLS : (int)below(PPU_WIDE_COLS + 1);
        t->first[r] = (uint8_t)(a < b ? a : b);
        t->end[r] = (uint8_t)(a < b ? b : a);
        for (int c = 0; c < PPU_WIDE_COLS; c++) // often runs of the same tile, as in a wall or in the sky
            t->cell[r][c] = c && runs && chance(85) ? t->cell[r][c - 1] : (uint16_t)rnd();
    }
}

static void random_scene(void) {
    random_tiles(vram, VRAM);
    for (int i = 0; i < 4; i++) {
        free(loose[i]);
        loose_count[i] = (uint16_t)(1 + below(64));
        loose[i] = malloc(loose_count[i] * 32u);
        random_tiles(loose[i], loose_count[i] * 32u);
    }
    memset(&scene, 0, sizeof scene);
    scene.vram = vram;
    for (int i = 0; i < 44; i++) scene.io[i] = (uint16_t)rnd();
    scene.io[0] = (uint16_t)((rnd() & 0xFF47) | (chance(80) ? 0x1B00 : 0));
    if (chance(97)) scene.io[0] &= 0xFF7F;
    if (chance(30)) scene.io[40] = 0;
    for (int bg = 0; bg < 4; bg++) scene.io[4 + bg] &= chance(70) ? 0xFF7F : 0xFFFF;
    for (int i = 0; i < 512; i++) scene.pal[i] = (uint16_t)rnd();
    for (int i = 0; i < 128; i++) scene.affine[i / 4][i % 4] = (int16_t)(chance(70) ? (int)below(1024) - 512 : (int)rnd());
    random_layer(&scene.room);
    random_layer(&scene.front);

    PpuWideFar *f = &scene.far;
    f->w = (uint16_t)(1 + below(chance(50) ? 8 : 64));
    f->h = (uint16_t)(1 + below(chance(50) ? 8 : 64));
    free(map);
    map = malloc(f->w * f->h * 2u);
    for (int i = 0; i < f->w * f->h; i++) map[i] = (uint16_t)rnd();
    f->map = map;
    f->add = (uint16_t)(chance(50) ? 0 : rnd());
    f->scale = (uint8_t)below(3);
    f->flags = (uint8_t)below(4);
    f->x = below(20000);
    f->y = below(20000);

    scene.sprites = chance(5) ? 0 : chance(5) ? PPU_WIDE_SPRITES : (int)below(100);
    int one_priority = chance(40), p = (int)below(4);
    for (int i = 0; i < scene.sprites; i++) {
        PpuWideSprite *o = &scene.sprite[i];
        int from = (int)below(5);
        o->x = (int16_t)(chance(90) ? (int)below(W + 140) - 130 : (int)rnd());
        o->y = (int16_t)(chance(90) ? (int)below(H + 140) - 130 : (int)rnd());
        o->a0 = (uint16_t)rnd();
        if (chance(70)) o->a0 &= 0xFCFF;
        if (chance(80)) o->a0 &= 0xF3FF;
        o->a1 = (uint16_t)rnd();
        o->a2 = (uint16_t)rnd();
        if (one_priority) o->a2 = (uint16_t)((o->a2 & 0xF3FF) | p << 10);
        if (from < 4) {
            o->tiles = loose[from];
            o->tile_count = loose_count[from];
            o->a2 = (uint16_t)((o->a2 & 0xFC00) | below(64));
        } else {
            o->tiles = vram + 0x10000;
            o->tile_count = 0x400;
        }
    }
}

int main(int argc, char **argv) {
    uint64_t first = argc > 1 ? strtoull(argv[1], NULL, 0) : 1, count = argc > 2 ? strtoull(argv[2], NULL, 0) : 200;
    PpuWideFrame *f = malloc(ppu_wide_frame_size);
    PpuWideWork *w[2] = {malloc(ppu_wide_work_size), malloc(ppu_wide_work_size)};
    uint16_t *whole = malloc(W * H * 2), *split = malloc(W * H * 2), *kept = malloc(W * H * 2);
    static PpuWideFarCache cache;
    static PpuWideTileCache tiles;
    static PpuWideScene before;
    long rounded = 0;
    vram = malloc(VRAM);
    for (uint64_t seed = first; seed < first + count; seed++) {
        seed_state = seed * 0x9E3779B97F4A7C15ULL | 1;
        rnd();
        random_scene();
        memcpy(&before, &scene, sizeof scene);
        memset(f, (int)rnd(), ppu_wide_frame_size);
        memset(w[0], (int)rnd(), ppu_wide_work_size);
        memset(w[1], (int)rnd(), ppu_wide_work_size);
        ppu_wide_begin(f, &scene);
        ppu_wide_work_begin(w[0], f);
        ppu_wide_lines(w[0], f, 0, H, whole, W);
        // The same in pieces, out of order, by two workers.
        int cut[4] = {0, (int)below(H + 1), (int)below(H + 1), H};
        if (cut[1] > cut[2]) { int t = cut[1]; cut[1] = cut[2]; cut[2] = t; }
        ppu_wide_work_begin(w[0], f);
        ppu_wide_work_begin(w[1], f);
        ppu_wide_lines(w[1], f, cut[2], cut[3], split, W);
        ppu_wide_lines(w[0], f, cut[0], cut[1], split, W);
        ppu_wide_lines(w[1], f, cut[1], cut[2], split, W);
        for (int i = 0; i < W * H; i++)
            if (whole[i] != split[i])
                return printf("seed %llu: split at %d and %d, x %d y %d is %04x, whole %04x (io %04x bld %04x sprites %d)\n",
                              (unsigned long long)seed, cut[1], cut[2], i % W, i / W, split[i], whole[i], scene.io[0],
                              scene.io[40], scene.sprites), 1;
        if (memcmp(&before, &scene, sizeof scene)) return printf("seed %llu: scene changed\n", (unsigned long long)seed), 1;
        // With the room's tiles kept, twice, and then after a change of some tiles or colours.
        scene.tiles = &tiles;
        for (int k = 0; k < 3; k++) {
            if (k == 2) {
                for (int i = 0; i < 20; i++) vram[below(0x10000)] = (uint8_t)rnd();
                if (chance(50)) scene.pal[below(256)] = (uint16_t)rnd();
            }
            for (int q = 0; q < 2; q++) {
                scene.tiles = q ? NULL : &tiles;
                ppu_wide_begin(f, &scene);
                ppu_wide_work_begin(w[q], f);
                ppu_wide_lines(w[q], f, 0, H, q ? kept : split, W);
            }
            if (memcmp(kept, split, W * H * 2)) return printf("seed %llu: differs with tiles kept, time %d\n", (unsigned long long)seed, k), 1;
        }
        memcpy(&before, &scene, sizeof scene);
        memcpy(whole, kept, W * H * 2);
        scene.tiles = &tiles;
        // With rows of the background kept: new, then a quarter of them each time, then all.
        scene.far.cache_w = scene.far.w * 8 * (uint32_t[]){1, 3, 5}[scene.far.scale] / (uint32_t[]){1, 2, 3}[scene.far.scale] & ~1u;
        cache.version++;
        for (cache.turn = PPU_WIDE_CACHE_TURNS; scene.far.cache_w <= PPU_WIDE_CACHE_W;) {
            scene.far.x = scene.far.cache_w >= W ? before.far.x % (scene.far.cache_w - W + 1) : before.far.x;
            for (int k = 0; k < 2; k++) {
                scene.far.cache = k ? NULL : &cache;
                scene.tiles = k ? NULL : &tiles;
                ppu_wide_begin(f, &scene);
                ppu_wide_work_begin(w[k], f);
                ppu_wide_lines(w[k], f, 0, H, k ? kept : split, W);
            }
            if (memcmp(kept, split, W * H * 2)) return printf("seed %llu: differs with rows kept, turn %u\n", (unsigned long long)seed, cache.turn), 1;
            if (cache.turn == PPU_WIDE_CACHE_TURNS) cache.turn = 0;
            else if (++cache.turn == PPU_WIDE_CACHE_TURNS) break;
        }
        scene = before;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int near;
                Rgb a = slow_pixel(&scene, x, y, &near), b = rgb(whole[y * W + x]);
                int d = abs(a.r - b.r), e = abs(a.g - b.g), g = abs(a.b - b.b);
                if (d + e + g == 0) continue;
                if (near && d <= 1 && e <= 1 && g <= 1) { rounded++; continue; }
                printf("seed %llu: x %d y %d is %d %d %d, should be %d %d %d (io %04x bld %04x scale %d)\n",
                       (unsigned long long)seed, x, y, b.r, b.g, b.b, a.r, a.g, a.b, scene.io[0], scene.io[40], scene.far.scale);
                return 1;
            }
    }
    printf("ok wide: %llu scenes from %llu, %ld pixels of faded backgrounds rounded differently\n",
           (unsigned long long)count, (unsigned long long)first, rounded);
    return 0;
}

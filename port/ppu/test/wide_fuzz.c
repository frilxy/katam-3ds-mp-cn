// Random rooms, drawn by ppu_wide.c and by an older one: every pixel must be the same.
//   sh port/ppu/test/wide_fuzz.sh [pictures]
// The same program draws them all, so whatever is kept from one picture to the next is tested, too: between two
// pictures the camera moves, a tile, some cells, the sprites, a palette or all of them change, the caller
// forgets what it kept, or an earlier state comes back.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppu_wide.h"
extern const size_t ref_frame_size, ref_work_size;
void ref_begin(PpuWideFrame *f, const PpuWideScene *s);
void ref_work(PpuWideWork *w, const PpuWideFrame *f);
void ref_lines(PpuWideWork *w, const PpuWideFrame *f, int y0, int y1, uint16_t *out, size_t stride);

enum { W = PPU_WIDE_W, H = PPU_WIDE_H, LONG = 512 };
static uint32_t seed;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static int below(int n) { return (int)(rnd() % (uint32_t)n); }

typedef struct { PpuWideScene scene; uint32_t vram[0x18000 / 4]; } State;
static State now, kept[3];
static uint16_t *map; // of the exact size, for the address sanitizer
static uint32_t *loose; // 64 tiles outside of VRAM
static PpuWideFarCache far[2];
static PpuWideTileCache tiles[2];

static void tile(uint32_t *t, int how) {
    for (int i = 0; i < 8; i++) t[i] = !how ? 0 : how == 1 ? rnd() | 0x11111111u : how == 2 ? rnd() & rnd() : how == 3 ? 1u << below(32) : rnd();
    if (how == 5) for (int i = 0; i < 8; i++) t[i] = below(3) ? below(2) ? 0 : 0x22222222u : rnd();
}
static void some_tiles(void) {
    for (int i = below(30) + 1; i; i--) tile(now.vram + below(0x18000 / 32) * 8, below(6));
}
static uint16_t cell(int kinds) { // few different tiles, or any
    uint32_t e = (uint32_t)below(kinds);
    return (uint16_t)(kinds > 1000 ? rnd() : (e * 7 & 0x3FF) | (e & 3) << 10 | (e % 5) << 12);
}
static void cells(PpuWideTiles *t) {
    int kinds = below(4) ? 1 + below(60) : below(3) ? 700 : 70000, runs = below(4);
    for (int r = 0; r < PPU_WIDE_ROWS; r++) for (int c = 0; c <= PPU_WIDE_COLS; c++) t->cell[r][c] = c && runs && below(3) ? t->cell[r][c - 1] : cell(kinds);
}
static void ends(PpuWideTiles *t, int full) {
    for (int r = 0; r < PPU_WIDE_ROWS; r++) {
        int a = below(PPU_WIDE_COLS + 1), b = below(PPU_WIDE_COLS + 1);
        if (full) a = 0, b = PPU_WIDE_COLS;
        t->first[r] = (uint8_t)(a < b ? a : b), t->end[r] = (uint8_t)(a < b ? b : a);
    }
}
static void walk(PpuWideTiles *t) { // the camera goes on by a few pixels, and maybe by a tile
    int dx = below(3) - 1, dy = below(3) - 1;
    static PpuWideTiles old;
    t->fine_x = (uint8_t)below(8), t->fine_y = (uint8_t)below(8);
    if (below(2)) return;
    old = *t;
    for (int r = 0; r < PPU_WIDE_ROWS; r++) for (int c = 0; c < PPU_WIDE_COLS; c++)
        if (r + dy >= 0 && r + dy < PPU_WIDE_ROWS && c + dx >= 0 && c + dx < PPU_WIDE_COLS) t->cell[r][c] = old.cell[r + dy][c + dx];
        else t->cell[r][c] = cell(200);
}
static void sprites(int n) {
    PpuWideScene *s = &now.scene;
    int prio = below(4) ? below(4) : -1, plain = below(4), semi = below(8) == 0;
    s->sprites = n;
    for (int i = 0; i < n; i++) {
        PpuWideSprite *o = &s->sprite[i];
        o->x = (int16_t)(below(20) ? below(W + 80) - 70 : (int)rnd());
        o->y = (int16_t)(below(20) ? below(H + 80) - 70 : (int)rnd());
        o->a0 = (uint16_t)(rnd() & 0xC000), o->a1 = (uint16_t)rnd(), o->a2 = (uint16_t)rnd();
        if (!plain) o->a0 |= (uint16_t)(below(6) == 0 ? rnd() & 0x3300 : 0);
        if (semi && below(4) == 0) o->a0 |= 0x400;
        if (below(200) == 0) o->a0 |= 0x800;
        if (prio >= 0) o->a2 = (uint16_t)((o->a2 & 0xF3FF) | prio << 10);
        if (below(2)) o->a2 &= 0x3FFF;
        if (below(3)) o->tiles = (const uint8_t *)(now.vram + 0x10000 / 4), o->tile_count = 0x400;
        else o->tiles = (const uint8_t *)loose, o->tile_count = 64, o->a2 = (uint16_t)((o->a2 & 0xFC00) | below(70));
    }
}
static void registers(void) {
    PpuWideScene *s = &now.scene;
    s->io[0] = 0x1B40, s->io[4] = 0x1F03, s->io[5] = 0x1C04, s->io[7] = 0x1E0A, s->io[40] = 0; // a room of the game
    if (below(3) == 0) s->io[0] ^= (uint16_t)(1u << below(16));
    if (below(3) == 0) for (int i = 4; i < 8; i++) s->io[i] = (uint16_t)(rnd() & (below(3) ? 0xFF7F : 0xFFFF));
    if (below(5) == 0) s->io[40] = (uint16_t)rnd(), s->io[41] = (uint16_t)rnd(), s->io[42] = (uint16_t)rnd();
    if (below(10) == 0) s->io[40] = (uint16_t)(rnd() & 0xFF3F);
}
static void background(void) { // new artwork
    PpuWideFar *f = &now.scene.far;
    static const int part[3][2] = {{1, 1}, {3, 2}, {5, 3}};
    f->w = (uint16_t)(1 + below(48)), f->h = (uint16_t)(1 + below(48));
    f->add = (uint16_t)(below(2) ? 0 : rnd()), f->scale = (uint8_t)below(3), f->flags = (uint8_t)below(4);
    free(map);
    map = malloc(f->w * f->h * 2u);
    for (int i = 0; i < f->w * f->h; i++) map[i] = cell(below(20) ? 40 : 70000);
    f->map = map;
    f->cache_w = f->w * 8u * (uint32_t)part[f->scale][0] / (uint32_t)part[f->scale][1] & ~1u;
    f->x = (uint32_t)below(20000), f->y = (uint32_t)below(20000);
}
static int keeps_rows;
static void change(void) {
    PpuWideScene *s = &now.scene;
    int art = 0;
    switch (below(14)) {
    case 0: some_tiles(); art = 1; break;
    case 1: s->pal[below(512)] = (uint16_t)rnd(); art = 1; break;
    case 2: for (int i = 0; i < 512; i++) s->pal[i] = (uint16_t)(s->pal[i] >> 1 & 0x3DEF); art = 1; break; // a fade
    case 3: for (int i = 0; i < 512; i++) s->pal[i] = (uint16_t)rnd(); art = 1; break;
    case 4: cells(below(2) ? &s->room : &s->front); break;
    case 5: ends(below(2) ? &s->room : &s->front, below(2)); break;
    case 6: sprites(below(4) ? below(60) : below(PPU_WIDE_SPRITES + 1)); break;
    case 7: registers(); art = 1; break;
    case 8: background(); art = 1; break;
    case 9: for (int i = below(5) + 1; i; i--) s->room.cell[below(PPU_WIDE_ROWS)][below(PPU_WIDE_COLS)] = cell(70000); break;
    default: walk(&s->room), s->far.x += (uint32_t)below(3), s->far.y += (uint32_t)below(3); break;
    }
    if (below(300) == 0) { art = 1; for (int i = 0; i < 0x18000 / 32; i++) tile(now.vram + i * 8, below(6)); }
    if (below(100) == 0) memset(&tiles[0], 0, sizeof tiles[0]), memset(&tiles[1], 0, sizeof tiles[1]);
    if (below(40) == 0) keeps_rows = !keeps_rows;
    for (int k = 0; k < 2; k++) {
        if (art && ++far[k].version >= 0x10000) far[k].version = 1, memset(far[k].key, 0, sizeof far[k].key);
        far[k].turn = art ? 0 : (far[k].turn + 1) % PPU_WIDE_CACHE_TURNS;
    }
}

// The lower part, on another core.
typedef struct { PpuWideWork *w; const PpuWideFrame *f; int from; uint16_t *out; size_t stride; } Part;
static void *lower(void *p) {
    Part *t = p;
    ppu_wide_work_begin(t->w, t->f);
    ppu_wide_lines(t->w, t->f, t->from, H, t->out, t->stride);
    return NULL;
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 20000, plain = 0;
    static uint16_t a[H * LONG + 32] __attribute__((aligned(32))), b[H * LONG + 32] __attribute__((aligned(32)));
    PpuWideFrame *f = malloc(ppu_wide_frame_size), *rf = malloc(ref_frame_size);
    PpuWideWork *w[2] = {malloc(ppu_wide_work_size), malloc(ppu_wide_work_size)}, *rw = malloc(ref_work_size);
    seed = (argc > 2 ? (uint32_t)atoi(argv[2]) : 1) * 2654435769u | 1;
    loose = malloc(64 * 32);
    for (int i = 0; i < 64; i++) tile(loose + i * 8, below(6));
    for (int i = 0; i < 0x18000 / 32; i++) tile(now.vram + i * 8, below(6));
    for (int i = 0; i < 512; i++) now.scene.pal[i] = (uint16_t)rnd();
    cells(&now.scene.room), cells(&now.scene.front), ends(&now.scene.room, 1), ends(&now.scene.front, 0);
    background(), registers(), sprites(30);
    far[0].version = far[1].version = 1;
    for (int i = 0; i < n; i++) {
        int back = below(60) == 0, k = below(3), cut = below(3) ? 0 : below(H + 1);
        size_t stride = below(8) ? W : LONG;
        change();
        if (back && kept[k].scene.sprites) { // the background's map is not kept
            PpuWideFar art = now.scene.far;
            now = kept[k];
            now.scene.far = art;
            for (int q = 0; q < 2; q++) if (++far[q].version >= 0x10000) far[q].version = 1, memset(far[q].key, 0, sizeof far[q].key);
        }
        if (below(30) == 0) kept[below(3)] = now;
        PpuWideScene *s = &now.scene;
        s->vram = (const uint8_t *)now.vram;
        plain += !(s->io[40] >> 6 & 3);
        int rows = keeps_rows && s->far.cache_w <= PPU_WIDE_CACHE_W, keep = below(50) != 0;
        if (rows && s->far.cache_w >= W) s->far.x %= s->far.cache_w - W + 1;
        memset(a, 0x5A, sizeof a), memset(b, 0x5A, sizeof b);
        if (below(4) == 0) memset(f, below(256), ppu_wide_frame_size), memset(w[0], below(256), ppu_wide_work_size), memset(w[1], below(256), ppu_wide_work_size);
        s->far.cache = rows ? &far[1] : NULL, s->tiles = keep ? &tiles[1] : NULL;
        ref_begin(rf, s), ref_work(rw, rf), ref_lines(rw, rf, 0, H, b + 16, stride);
        s->far.cache = rows ? &far[0] : NULL, s->tiles = keep ? &tiles[0] : NULL;
        ppu_wide_begin(f, s);
        Part part = {w[1], f, cut, a + 16, stride};
        pthread_t other;
        if (pthread_create(&other, NULL, lower, &part)) return 2;
        ppu_wide_work_begin(w[0], f), ppu_wide_lines(w[0], f, 0, cut, a + 16, stride);
        pthread_join(other, NULL);
#ifdef TEXTURE_COLOURS
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            uint16_t *c = b + 16 + (size_t)y * stride + x;
            *c = (uint16_t)(*c << 11 | (*c & 0x3E0) << 1 | (*c >> 9 & 0x3E));
            a[16 + (size_t)y * stride + x] &= 0xFFFE; // a mark may stay in the spare bit
        }
#endif
        for (int y = 0; stride == LONG && y < H; y++) memset(a + 16 + (size_t)y * stride + W, 0x5A, 24 * sizeof *a); // may be written over
        if (memcmp(a, b, sizeof a)) {
            int q = 0;
            while (a[q] == b[q]) q++;
            printf("picture %d: x %d y %d is %04x, should be %04x (io %04x bld %04x)\n", i, (q - 16) % (int)stride, (q - 16) / (int)stride, a[q], b[q], s->io[0], s->io[40]);
            return 1;
        }
    }
    printf("%d random rooms, %d of them without blending: every pixel as before\n", n, plain);
    return 0;
}

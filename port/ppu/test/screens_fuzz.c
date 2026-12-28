// Random screens, drawn by ppu_screen.c and by an older one: every pixel must be the same.
//   sh port/ppu/test/screens_fuzz.sh [pictures]
// The same program draws them all, so whatever is kept from one picture to the next is tested, too: between two
// pictures one tile, a piece of the map, a register, the palette or all of the video memory changes, or an
// earlier state comes back.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppu_screen.h"
void ref_screen_draw(const PpuWideScene *scene, const PpuScreen *s, uint16_t *out, size_t stride);

static uint32_t seed;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static int below(int n) { return (int)(rnd() % (uint32_t)n); }

typedef struct { PpuWideScene scene; PpuScreen s; } State;
static State now, kept[4];
static uint32_t vram[0x18000 / 4], kept_vram[4][0x18000 / 4], other[0x18000 / 4];
static uint8_t numbers[512 * 256] __attribute__((aligned(32)));
static int8_t shift[4][PPU_WIDE_H];
static uint16_t a[PPU_WIDE_H * PPU_WIDE_W + 16] __attribute__((aligned(32))), b[PPU_WIDE_H * PPU_WIDE_W + 16] __attribute__((aligned(32)));

static void tile(void) { // anything from empty to full
    int at = below(0x18000 / 32) * 8, how = below(5);
    for (int i = 0; i < 8; i++) vram[at + i] = !how ? 0 : how == 1 ? rnd() | 0x11111111u : how == 2 ? rnd() & rnd() : how == 3 ? 0x1u << below(32) : rnd();
}
static void map(void) { // a rectangle of a map with one byte pair, or with any
    uint16_t *m = (uint16_t *)vram + below(32) * 0x400, e = (uint16_t)rnd();
    int same = below(2), x0 = below(32), y0 = below(32), w = below(32 - x0) + 1, h = below(32 - y0) + 1;
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) m[y * 32 + x] = same ? e : (uint16_t)rnd();
}
static void clear(void) { // most of it, so that little is left of the background
    memset(vram, 0, sizeof vram);
    for (int i = below(40); i; i--) tile();
    for (int i = below(6); i; i--) map();
}
static void turn(int k) {
    PpuScreenTurned *t = &now.s.turn[k];
    static const int16_t steps[] = {0, 0, 1, 32, 100, 128, 200, 255, 256, 257, 300, 512, 1000, 32767};
    int16_t v[4];
    for (int i = 0; i < 4; i++) v[i] = (int16_t)(below(3) ? steps[below(14)] * (below(4) ? 1 : -1) : below(1024) - 512);
    if (below(2)) v[1] = v[2] = 0; // only enlarged
    if (below(8) == 0) v[0] = 0;
    t->pa = v[0], t->pb = v[1], t->pc = v[2], t->pd = v[3];
    int size = 128 << below(4);
    t->x = below(3) ? below(size * 512) - size * 128 : below(1 << 27) - (1 << 26);
    t->y = below(3) ? below(size * 512) - size * 128 : below(1 << 27) - (1 << 26);
}
static void cells(int bg) {
    PpuScreenTiles *t = &now.s.tiles[bg];
    int flat = below(3);
    uint16_t e = (uint16_t)rnd();
    for (int y = 0; y < PPU_SCREEN_ROWS; y++) {
        int p = below(54), q = below(55);
        t->first[y] = (uint8_t)(below(3) ? 0 : p), t->end[y] = (uint8_t)(below(3) ? 54 : q);
        for (int x = 0; x < PPU_SCREEN_COLS; x++) t->cell[y][x] = below(12) == 0 ? PPU_SCREEN_NO_TILE : flat ? (uint16_t)(e ^ (rnd() & 0x0C1F)) : (uint16_t)rnd();
    }
    t->x = -16 - below(8), t->y = -below(8);
    for (int y = 0; y < PPU_WIDE_H; y++) shift[bg][y] = (int8_t)(below(31) - 15);
    t->shift = below(3) ? NULL : shift[bg];
}
static void ring(void) { // the picture around a background
    PpuScreenFill *f = &now.s.fill;
    memset(f, 0, sizeof *f);
    if (below(3) == 0) return;
    int round = below(2);
    f->px = numbers, f->bg = below(4);
    f->w = round ? 512 : (below(50) + 50) * 8, f->h = round ? 256 : below(200) + 56;
    if (f->w > 512) f->w = 512;
    f->x = below(300) - 200, f->y = below(200) - 100;
    f->round_x = round, f->round_y = round && below(2);
    f->hole_x = below(20) * 8, f->hole_y = below(12) * 8, f->hole_w = below(40) * 8, f->hole_h = below(20) * 8;
    if (f->hole_x + f->hole_w > f->w) f->hole_w = f->w - f->hole_x;
    int dense = below(3);
    for (size_t i = 0; i < sizeof numbers; i++) numbers[i] = (uint8_t)(dense ? rnd() | 1 : below(4) ? 0 : rnd());
}
static void registers(void) {
    uint16_t *io = now.scene.io;
    int mode = below(3);
    io[0] = (uint16_t)(mode | (below(3) ? 0x1000 : 0) | (below(4) ? 0 : below(8) << 13) | below(2) << 6);
    for (int i = 0; i < 4; i++) io[4 + i] = (uint16_t)rnd();
    io[36] = (uint16_t)rnd(), io[37] = (uint16_t)rnd();
    io[40] = below(2) ? 0 : (uint16_t)rnd(), io[41] = (uint16_t)rnd(), io[42] = (uint16_t)below(32);
    now.s.turned = mode == 1 ? 4 : mode == 2 ? 12 : 0;
    now.s.layers = rnd() & (mode == 1 ? 7u : mode == 2 ? 12u : 15u);
    if (mode) now.s.layers |= now.s.turned;
    for (int i = 0; i < 2; i++) now.s.window[i] = (PpuScreenWindow){below(400), below(401), below(240), below(241)};
    for (int i = 0; i < 2; i++) if (below(3) == 0) now.s.window[i].left = 0, now.s.window[i].right = 400; // as wide as the picture
}
static void sprites(void) {
    PpuWideScene *s = &now.scene;
    s->sprites = below(30);
    for (int i = 0; i < 32 * 4; i++) s->affine[i / 4][i % 4] = (int16_t)(below(1024) - 512);
    for (int i = 0; i < s->sprites; i++)
        s->sprite[i] = (PpuWideSprite){(int16_t)(below(460) - 60), (int16_t)(below(300) - 60), (uint16_t)(rnd() & 0xF7FF & (below(8) ? ~0x400 : ~0)), (uint16_t)rnd(), (uint16_t)rnd(), 0x400, (const uint8_t *)vram + 0x10000};
}
static void colours(void) { for (int i = 0; i < 512; i++) now.scene.pal[i] = (uint16_t)(rnd() & 0x7FFF); }

int main(int argc, char **argv) {
    int count = argc > 1 ? atoi(argv[1]) : 20000, from = argc > 2 ? atoi(argv[2]) : 1, bad = 0;
    long turned = 0, two = 0;
    seed = (uint32_t)from * 2654435761u | 1;
    now.scene.vram = (const uint8_t *)vram;
    for (size_t i = 0; i < sizeof vram / 4; i++) vram[i] = rnd();
    colours(), registers(), sprites(), turn(0), turn(1), ring();
    for (int i = 0; i < 4; i++) cells(i), kept[i] = now, memcpy(kept_vram[i], vram, sizeof vram);
    for (int n = 0; n < count; n++) {
        for (int k = below(3) + 1; k; k--) switch (below(16)) {
            case 0: case 1: case 2: tile(); break;
            case 3: map(); break;
            case 4: clear(); break;
            case 5: for (size_t i = 0; i < sizeof vram / 4; i++) vram[i] = rnd(); break; // spoiled
            case 6: vram[below(0x18000 / 4)] ^= 1u << below(32); break;
            case 7: registers(); break;
            case 8: now.scene.io[6 + below(2)] ^= (uint16_t)(1 << below(16)); break;
            case 9: case 10: turn(below(2)); break;
            case 11: cells(below(4)); break;
            case 12: ring(); break;
            case 13: colours(); break;
            case 14: sprites(); break;
            case 15: { // a state is loaded
                int i = below(4);
                if (below(2)) kept[i] = now, memcpy(kept_vram[i], vram, sizeof vram);
                else {
                    now = kept[i];
                    // from the other memory, as after a rollback that keeps its states elsewhere
                    if (below(2)) memcpy(other, kept_vram[i], sizeof vram), now.scene.vram = (const uint8_t *)other;
                    else memcpy(vram, kept_vram[i], sizeof vram), now.scene.vram = (const uint8_t *)vram;
                    if (now.scene.vram != (const uint8_t *)vram) memcpy(vram, other, sizeof vram);
                }
                break;
            }
        }
        if (now.scene.vram != (const uint8_t *)vram && below(3) == 0) now.scene.vram = (const uint8_t *)vram;
        memset(a, 0x55, sizeof a), memset(b, 0x55, sizeof b);
        ref_screen_draw(&now.scene, &now.s, a + 8, PPU_WIDE_W);
        ppu_screen_draw(&now.scene, &now.s, b + 8, PPU_WIDE_W);
        turned += (now.s.layers & now.s.turned) != 0, two += (now.s.layers & now.s.turned) == 12;
#ifdef TEXTURE_COLOURS
        for (int i = 8; i < 8 + PPU_WIDE_W * PPU_WIDE_H; i++) {
            a[i] = (uint16_t)(a[i] << 11 | (a[i] & 0x3E0) << 1 | (a[i] >> 9 & 0x3E));
            b[i] &= 0xFFFE; // a mark may stay in the spare bit, as in bit 15 of the other colours
        }
#endif
        if (memcmp(a, b, sizeof a)) {
            int i = 0;
            while (a[i] == b[i]) i++;
            if (bad++ < 5) printf("picture %d: x %d y %d is %04x, should be %04x (mode %d, layers %x)\n", n, (i - 8) % 400, (i - 8) / 400, b[i], a[i], now.scene.io[0] & 7, now.s.layers);
        }
    }
    printf("%s: %d pictures, %ld with a turned background, %ld with two\n", bad ? "FAILED" : "ok", count, turned, two);
    return bad != 0;
}

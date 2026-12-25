// See ppu_bench.h.
#include "ppu_bench.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rnd(uint32_t *s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

// blank and solid: tiles out of 16 that are empty, or without a transparent pixel.
static void tiles(uint32_t *s, uint8_t *at, int count, uint32_t blank, uint32_t solid) {
    for (int i = 0; i < count; i++, at += 32) {
        uint32_t kind = rnd(s) & 15;
        for (int b = 0; b < 32; b++) {
            uint32_t v = rnd(s) >> 8;
            at[b] = kind < blank ? 0 : (uint8_t)(kind < blank + solid ? v | 0x11 : v & (v >> 8));
        }
    }
}

typedef struct {
    const char *name;
    uint16_t dispcnt, bgcnt[4], bldcnt, bldalpha, bldy, winh, winv, winin, winout;
    uint8_t blank, solid, sprites, affine_sprites, special; // special: every n-th sprite, mode 1 or 2
    uint8_t special_mode;
} Scene;

// Maps are at 0xC000 and up, one per background; tiles at 0x0000 and 0x4000.
#define BG(prio, chars, map, more) (uint16_t)((prio) | (chars) << 2 | (map) << 8 | (more))
static const Scene scenes[] = {
    {"room: 3 layers, 24 sprites", 0x1D40, {BG(0, 0, 24, 0), 0, BG(1, 1, 26, 0), BG(3, 0, 28, 0x4000)},
     0, 0, 0, 0, 0, 0, 0, 7, 6, 24, 0, 0, 0},
    {"busy: 4 layers, 64 sprites", 0x1F40, {BG(0, 0, 24, 0), BG(1, 1, 25, 0), BG(2, 1, 26, 0), BG(3, 0, 28, 0x4000)},
     0, 0, 0, 0, 0, 0, 0, 4, 8, 64, 8, 0, 0},
    {"fade: busy, fading to white", 0x1F40, {BG(0, 0, 24, 0), BG(1, 1, 25, 0), BG(2, 1, 26, 0), BG(3, 0, 28, 0x4000)},
     0x00BF, 0, 7, 0, 0, 0, 0, 4, 8, 64, 8, 0, 0},
    {"mist: layer 0 mixed over busy", 0x1F40, {BG(0, 0, 24, 0), BG(1, 1, 25, 0), BG(2, 1, 26, 0), BG(3, 0, 28, 0x4000)},
     0x3E41, 0x080A, 0, 0, 0, 0, 0, 4, 8, 64, 8, 0, 0},
    {"ghosts: mist, see-through sprites", 0x1F40, {BG(0, 0, 24, 0), BG(1, 1, 25, 0), BG(2, 1, 26, 0), BG(3, 0, 28, 0x4000)},
     0x3E41, 0x080A, 0, 0, 0, 0, 0, 4, 8, 64, 8, 4, 1},
    {"spin: turned background, 32 turned sprites", 0x1741, {BG(0, 0, 24, 0), BG(1, 1, 25, 0), BG(2, 1, 26, 0x6000), 0},
     0, 0, 0, 0, 0, 0, 0, 4, 8, 48, 32, 0, 0},
    {"windows: ghosts, window and object window", 0xBF40, {BG(0, 0, 24, 0), BG(1, 1, 25, 0), BG(2, 1, 26, 0), BG(3, 0, 28, 0x4000)},
     0x3E41, 0x080A, 0, 0x28C8, 0x1890, 0x003F, 0x1F3D, 4, 8, 64, 8, 4, 2},
};

const char *ppu_bench_scene(int n, PpuCapture *c, void *vram_out) {
    if (n < 0 || n >= (int)(sizeof scenes / sizeof scenes[0])) return NULL;
    const Scene *sc = &scenes[n];
    uint8_t *vram = vram_out;
    uint32_t s = 0x1234567;
    memset(c, 0, sizeof *c);
    c->vram = vram;
    tiles(&s, vram, 0xC000 / 32, sc->blank, sc->solid);
    for (int i = 0; i < 0x2000; i++) {
        uint16_t e = (uint16_t)(rnd(&s) >> 7);
        memcpy(vram + 0xC000 + i * 2, &e, 2);
    }
    tiles(&s, vram + 0x10000, 1024, 3, 3);
    for (int i = 0; i < 512; i++) c->pal[i] = (uint16_t)(rnd(&s) >> 9 & 0x7FFF);

    for (int i = 0; i < 128; i++) {
        uint16_t *o = c->oam + i * 4;
        o[0] = 0x200;
        if (i >= sc->sprites) continue;
        uint32_t r = rnd(&s), size = i % 8 == 0 ? 3u : i % 3 == 0 ? 1u : 2u;
        uint32_t mode = sc->special && i % sc->special == 0 ? sc->special_mode : 0;
        int turned = i < sc->affine_sprites;
        o[0] = (uint16_t)(r % 150 | (turned ? 0x300u : 0) | mode << 10);
        o[1] = (uint16_t)((r >> 8) % 230 | (turned ? (uint32_t)i % 32 << 9 : r >> 16 & 0x1000) | size << 14);
        o[2] = (uint16_t)((r >> 12 & 0x3BF) | (i % 5 == 0 ? 1u : 2u) << 10 | (r >> 20 & 15) << 12);
    }
    for (int i = 0; i < 32; i++) {
        c->oam[i * 16 + 3] = 0xE0;
        c->oam[i * 16 + 7] = (uint16_t)(i * 8);
        c->oam[i * 16 + 11] = (uint16_t)-(i * 8);
        c->oam[i * 16 + 15] = 0xE0;
    }
    for (int y = 0; y < PPU_H; y++) {
        PpuLine *l = &c->line[y];
        l->io[0] = sc->dispcnt;
        for (int b = 0; b < 4; b++) {
            l->io[4 + b] = sc->bgcnt[b];
            l->io[8 + b * 2] = (uint16_t)(37 * b + 5);
            l->io[9 + b * 2] = (uint16_t)(11 * b + 3);
        }
        for (int b = 0; b < 2; b++) {
            l->io[16 + b * 8] = 0xF0;
            l->io[18 + b * 8] = 0x30;
            l->ax[b] = 0x1000 - y * 0x30;
            l->ay[b] = 0x800 + y * 0xF0;
        }
        l->io[32] = sc->winh;
        l->io[34] = sc->winv;
        l->io[36] = sc->winin;
        l->io[37] = sc->winout;
        l->io[40] = sc->bldcnt;
        l->io[41] = sc->bldalpha;
        l->io[42] = sc->bldy;
    }
    return sc->name;
}

typedef struct {
    PpuCapture cap;
    PpuFrame frame;
    PpuWork work;
    uint32_t vram[PPU_VRAM_SIZE / 4], copy[PPU_VRAM_SIZE / 4], out[PPU_W * PPU_H / 2];
} Bench;

#define ROUNDS 32
#define TIME(best, total, what) do { \
    uint64_t t_ = ticks(); \
    what; \
    t_ = ticks() - t_; \
    double us_ = (double)t_ * 1e6 / ticks_per_second; \
    if (us_ < best) best = us_; \
    total += us_; \
} while (0)

static void one(Bench *b, const PpuCapture *c, const char *name, uint64_t (*ticks)(void),
                double ticks_per_second, void (*say)(const char *)) {
    char text[128];
    double best = 1e30, sum = 0, begin = 1e30, unused = 0;
    for (int i = 0; i < ROUNDS; i++) {
        TIME(best, sum, ppu_capture_draw(c, &b->frame, &b->work, 0, (uint16_t *)(void *)b->out, PPU_W));
        TIME(begin, unused, ppu_begin(&b->frame, c->vram, c->pal, c->oam, 0));
    }
    (void)unused;
    snprintf(text, sizeof text, "%-42.42s best %7.1f us  mean %7.1f us  setup %5.1f us", name, best, sum / ROUNDS, begin);
    say(text);
}

int ppu_bench(const PpuCapture *real, uint64_t (*ticks)(void), double ticks_per_second,
              void (*say)(const char *line)) {
    Bench *b = malloc(sizeof *b);
    if (!b) return -1;
    char text[128];
    const char *name;
    if (real) one(b, real, "captured game frame", ticks, ticks_per_second, say);
    for (int i = 0; (name = ppu_bench_scene(i, &b->cap, b->vram)) != NULL; i++)
        one(b, &b->cap, name, ticks, ticks_per_second, say);

    double copy = 1e30, copy_sum = 0, rec = 1e30, rec_sum = 0;
    int32_t a[2] = {0, 0};
    for (int i = 0; i < ROUNDS; i++) {
        TIME(copy, copy_sum, b->cap.vram = (const uint8_t *)b->vram; ppu_capture_freeze_vram(&b->cap, b->copy));
        // Palette and OAM come from the start of VRAM here; only the amount matters.
        TIME(rec, rec_sum, {
            ppu_capture_memory(&b->cap, b->vram, b->vram, b->vram + 256);
            for (int y = 0; y < PPU_H; y++) ppu_capture_line(&b->cap.line[y], b->vram, 0, a, a);
        });
    }
    snprintf(text, sizeof text, "freeze VRAM (96 KB)  best %.1f us  mean %.1f us", copy, copy_sum / ROUNDS);
    say(text);
    snprintf(text, sizeof text, "record 160 lines, palette and OAM  best %.1f us  mean %.1f us", rec, rec_sum / ROUNDS);
    say(text);
    free(b);
    return 0;
}

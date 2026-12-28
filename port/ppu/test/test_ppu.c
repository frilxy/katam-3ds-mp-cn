// Compares ppu_port.c + ppu_fast.c with the reference, platform/ppu.c, on whole frames.
//
//   test_ppu fuzz FIRST COUNT     seeded random states
//   test_ppu frames FILE...       frames recorded from the game (see record.h)
//   test_ppu unit                 fixes, splitting between cores, drawing in the background
//   test_ppu bench [FILE...]      speed against the reference
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "map.h"
#include "gba/io_reg.h"
#include "ppu_bench.h"
#include "ppu_port.h"
#include "record.h"

_Alignas(8) unsigned char gba_io[0x400], gba_pal[0x400], gba_vram[0x18000], gba_oam[0x400];
u8 gNumHBlankIntrs;

// The reference, renamed when compiled.
void RefRenderFrame(void);
extern u32 RefFramebuffer[240 * 160];
void RefSetLayerMask(u32 a, u32 o);
void RefStateSave(void *d);
void PortSetLayerMask(u32 a, u32 o);
void PortPpuStateSave(void *d);

static uint64_t seed_state;
static uint32_t rnd(void) { // xorshift64*
    seed_state ^= seed_state >> 12;
    seed_state ^= seed_state << 25;
    seed_state ^= seed_state >> 27;
    return (uint32_t)(seed_state * 0x2545F4914F6CDD1DULL >> 32);
}
static uint32_t below(uint32_t n) { return rnd() % n; }
static int chance(uint32_t percent) { return below(100) < percent; }

// --- what the scanline loop calls -----------------------------------------

enum { H_NONE, H_REGS, H_MEMORY, H_REPLAY };
static int hblank_kind, render_on = 1, bitmap_reports;
static uint32_t hblank_seed;
static const Record *replay;
static uint64_t log_hash;

static void note(uint32_t v) { log_hash = (log_hash ^ v) * 0x100000001B3ULL; }

int PortRenderEnabled(void) { return render_on; }
void PortUnimplemented(const char *what) { (void)what; bitmap_reports++; }

static void see_state(uint32_t who) {
    note(who);
    for (int i = 0; i < 0x60; i += 2) note(*(uint16_t *)(void *)(gba_io + i));
}

static uint32_t line_rnd(uint32_t *s) {
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

static int dma_at_hblank(void) { // as the real one: only a channel that is switched on does anything
    for (int i = 0; i < 4; i++)
        if ((*(uint32_t *)(void *)(gba_io + 0xB8 + i * 12) >> 16 & 0xB000) == 0xA000) return 1;
    return 0;
}

static void at_hblank(int line) {
    uint32_t s = hblank_seed ^ (uint32_t)line * 0x9E3779B9u;
    if (hblank_kind == H_REPLAY) {
        if (line < 159) memcpy(gba_io + 8, &replay->io[line + 1][4], 0x50), memcpy(gba_io, replay->io[line + 1], 2);
    } else if (hblank_kind != H_NONE) {
        line_rnd(&s);
        if (line_rnd(&s) % 4 == 0) { // any drawing register, including the display control
            static const uint8_t regs[] = {0x00, 0x08, 0x0A, 0x0C, 0x0E, 0x10, 0x12, 0x14, 0x16, 0x18, 0x1A, 0x1C, 0x1E,
                                           0x20, 0x22, 0x24, 0x26, 0x28, 0x30, 0x32, 0x34, 0x36, 0x40, 0x42, 0x44, 0x46,
                                           0x48, 0x4A, 0x4C, 0x50, 0x52, 0x54};
            uint32_t r = regs[line_rnd(&s) % sizeof regs], v = line_rnd(&s);
            if (r == 0) v = *(uint16_t *)(void *)gba_io ^ (0x100u << v % 8);
            *(uint16_t *)(void *)(gba_io + r) = (uint16_t)v;
        }
        if (hblank_kind == H_MEMORY && line_rnd(&s) % 3 == 0) {
            uint32_t v = line_rnd(&s), at = line_rnd(&s);
            switch (line_rnd(&s) % 3) {
            case 0: *(uint16_t *)(void *)(gba_pal + (at & 0x3FE)) = (uint16_t)v; break;
            case 1: *(uint16_t *)(void *)(gba_oam + (at & 0x3FE)) = (uint16_t)v; break;
            default: memset(gba_vram + at % 0xBFF * 32, (int)v & 255, 32); break;
            }
        }
    }
}

void PortDmaHBlank(int line) {
    if (!dma_at_hblank()) return;
    see_state(1u << 16 | (uint32_t)line);
    at_hblank(line);
}

void PortDispatchInterrupt(u32 flag) {
    if (!(gba_io[0x208] & 1) || !(*(uint16_t *)(void *)(gba_io + 0x200) & flag)) return;
    see_state(2u << 16 | flag);
    if (flag == INTR_FLAG_HBLANK && !dma_at_hblank()) at_hblank(gba_io[6]);
}

// --- comparing ------------------------------------------------------------

typedef struct { unsigned char io[0x400], pal[0x400], vram[0x18000], oam[0x400]; } Memory;
static void keep(Memory *m) {
    memcpy(m->io, gba_io, 0x400); memcpy(m->pal, gba_pal, 0x400);
    memcpy(m->vram, gba_vram, 0x18000); memcpy(m->oam, gba_oam, 0x400);
}
static void bring_back(const Memory *m) {
    memcpy(gba_io, m->io, 0x400); memcpy(gba_pal, m->pal, 0x400);
    memcpy(gba_vram, m->vram, 0x18000); memcpy(gba_oam, m->oam, 0x400);
}
static int same_memory(const Memory *m) {
    return !memcmp(gba_io, m->io, 0x400) && !memcmp(gba_pal, m->pal, 0x400) &&
           !memcmp(gba_vram, m->vram, 0x18000) && !memcmp(gba_oam, m->oam, 0x400);
}

static int compare_frame(const char *what, uint64_t id) {
    static Memory before, after;
    int32_t ref_affine[4], our_affine[4];
    keep(&before);
    log_hash = 1;
    bitmap_reports = 0;
    RefRenderFrame();
    RefStateSave(ref_affine);
    uint64_t want_log = log_hash;
    int want_bitmap = bitmap_reports > 0;
    keep(&after);

    bring_back(&before);
    log_hash = 1;
    bitmap_reports = 0;
    PortRenderFrame();
    PortPpuStateSave(our_affine);
    const char *wrong = NULL;
    if (log_hash != want_log) wrong = "order of side effects";
    else if (!same_memory(&after)) wrong = "memory after the frame";
    else if (memcmp(ref_affine, our_affine, sizeof ref_affine)) wrong = "affine state";
    else if (render_on && want_bitmap != (bitmap_reports > 0)) wrong = "bitmap mode report";
    if (wrong) {
        printf("%s %" PRIu64 ": %s differs\n", what, id, wrong);
        return 1;
    }
    if (!render_on) return 0;
    for (int i = 0; i < 240 * 160; i++) {
        if (gPortFramebuffer[i] == RefFramebuffer[i]) continue;
        const uint16_t *io = PpuPortCapture()->line[i / 240].io;
        printf("%s %" PRIu64 ": pixel x %d y %d is %08x, reference %08x (dispcnt %04x bldcnt %04x)\n", what, id,
               i % 240, i / 240, gPortFramebuffer[i], RefFramebuffer[i], io[0], io[40]);
        return 1;
    }
    size_t stride;
    const uint16_t *p = PpuPortPicture(&stride);
    for (size_t i = 0; i < 240 * 160; i++)
        if ((p[i] & (PPU_FORMAT == PPU_FMT_RGBA5551 ? 1 : 0x8000)) != (PPU_FORMAT == PPU_FMT_RGBA5551 ? 1 : 0)) {
            printf("%s %" PRIu64 ": spare bit is wrong\n", what, id);
            return 1;
        }
    return 0;
}

// --- random states --------------------------------------------------------

static void set(uint32_t reg, uint32_t v) { *(uint16_t *)(void *)(gba_io + reg) = (uint16_t)v; }

static uint32_t edge(void) {
    static const uint8_t e[] = {0, 1, 7, 8, 9, 120, 159, 160, 161, 232, 239, 240, 241, 255};
    return chance(40) ? e[below(sizeof e)] : below(256);
}
static uint32_t matrix(void) {
    switch (below(5)) {
    case 0: return 0x100;
    case 1: return 0;
    case 2: return below(0x400) - 0x200u;
    case 3: return below(0x80) - 0x40u;
    default: return rnd();
    }
}

static void random_state(uint64_t seed) {
    seed_state = seed * 0x9E3779B97F4A7C15ULL + 0x1234567;
    for (int i = 0; i < 8; i++) rnd();
    memset(gba_io, 0, sizeof gba_io);
    for (int i = 0; i < 0x200; i++) ((uint16_t *)(void *)gba_pal)[i] = (uint16_t)rnd();

    uint32_t blank = below(80), solid = below(40);
    uint32_t *v = (uint32_t *)(void *)gba_vram;
    for (int t = 0; t < 0x18000 / 32; t++, v += 8) {
        uint32_t k = below(100);
        for (int i = 0; i < 8; i++)
            v[i] = k < blank ? 0 : k < blank + solid ? rnd() | 0x11111111 : chance(50) ? rnd() : rnd() & rnd() & rnd();
    }

    static const uint8_t modes[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 3, 4, 5, 6, 7};
    uint32_t d = chance(90) ? modes[below(sizeof modes - 5)] : modes[below(sizeof modes)];
    if (chance(60)) d |= 0x40;
    if (chance(2)) d |= 0x80;
    for (int b = 8; b < 12; b++) if (chance(75)) d |= 1u << b;
    if (chance(85)) d |= 0x1000;
    if (chance(50)) for (int b = 13; b < 16; b++) if (chance(55)) d |= 1u << b;
    set(0x00, d);
    int flat = chance(20); // all layers on one priority
    for (uint32_t b = 0; b < 4; b++) {
        uint32_t c = rnd() & 0xFFBF;
        if (chance(15)) c |= 0x40;
        if (chance(40)) c &= ~0x80u;
        if (flat) c = (c & ~3u) | 1;
        set(0x08 + b * 2, c);
        set(0x10 + b * 4, rnd());
        set(0x12 + b * 4, rnd());
    }
    for (uint32_t b = 0; b < 2; b++) {
        for (uint32_t i = 0; i < 4; i++) set(0x20 + b * 16 + i * 2, matrix());
        uint32_t x = chance(70) ? below(0x60000) - 0x10000 : rnd(), y = chance(70) ? below(0x40000) - 0x10000 : rnd();
        set(0x28 + b * 16, x); set(0x2A + b * 16, x >> 16);
        set(0x2C + b * 16, y); set(0x2E + b * 16, y >> 16);
    }
    set(0x40, edge() << 8 | edge()); set(0x42, edge() << 8 | edge());
    for (uint32_t n = 0; n < 2; n++) if (chance(20)) set(0x40 + n * 2, 240); // as wide as the picture
    set(0x44, edge() << 8 | edge()); set(0x46, edge() << 8 | edge());
    if (chance(50)) set(0x44, below(80) << 8 | (80 + below(100)));
    set(0x48, rnd()); set(0x4A, rnd()); set(0x4C, rnd());
    uint32_t bld = rnd();
    switch (below(5)) {
    case 0: bld |= 0x3F; break;
    case 1: bld = (bld & 0xC0) | 0x3E01; break;
    case 2: bld = (bld & 0xC0FF) | 0x3F00; break;
    default: break;
    }
    set(0x50, bld);
    set(0x52, chance(50) ? below(17) | below(17) << 8 : rnd());
    set(0x54, chance(80) ? below(17) : rnd());
    set(0x04, rnd() & 0xFF38); // interrupt enables and the VCount target

    uint16_t *o = (uint16_t *)(void *)gba_oam;
    uint32_t hidden = below(100), affine = below(60), special = below(60);
    for (int i = 0; i < 128; i++, o += 4) {
        uint32_t a0 = rnd() & 0xE0FF, a1 = rnd(), a2 = rnd();
        if (chance(70)) a0 = (a0 & ~0xFFu) | ((below(200) - 30) & 0xFF);
        if (chance(70)) a1 = (a1 & ~0x1FFu) | ((below(300) - 60) & 0x1FF);
        if (chance(95) && (a0 >> 14) == 3) a0 &= 0x3FFF;
        if (chance(70)) a2 &= ~0x200u;
        if (chance(affine)) a0 |= chance(50) ? 0x300 : 0x100;
        else if (chance(hidden)) a0 |= 0x200;
        if (chance(special)) a0 |= below(100) < 97 ? 0x400u + 0x400u * below(2) : 0xC00;
        o[0] = (uint16_t)a0; o[1] = (uint16_t)a1; o[2] = (uint16_t)a2;
        o[3] = (uint16_t)matrix();
    }

    hblank_seed = rnd();
    hblank_kind = chance(55) ? H_NONE : chance(70) ? H_REGS : H_MEMORY;
    gNumHBlankIntrs = hblank_kind == H_MEMORY;
    if (hblank_kind == H_MEMORY && chance(50)) { // a DMA channel that says so, instead of a handler
        gNumHBlankIntrs = 0;
        *(uint32_t *)(void *)(gba_io + 0xB4) = 0x05000000;
        *(uint32_t *)(void *)(gba_io + 0xB8) = 0xA2400001;
    } else if (chance(20)) { // and one that only feeds a register
        *(uint32_t *)(void *)(gba_io + 0xB4) = 0x04000018;
        *(uint32_t *)(void *)(gba_io + 0xB8) = 0xA2600001;
    }
    set(0x208, chance(70));
    set(0x200, (chance(40) ? INTR_FLAG_HBLANK : 0) | (chance(40) ? INTR_FLAG_VCOUNT : 0) | (rnd() & 0x3FF9));
    if (hblank_kind != H_NONE && !dma_at_hblank()) { // then it is a handler
        set(0x208, 1);
        set(0x200, INTR_FLAG_HBLANK | INTR_FLAG_VCOUNT * below(2));
        gba_io[4] |= DISPSTAT_HBLANK_INTR;
    }
    render_on = !chance(10);
    u32 off = chance(5) ? rnd() & 0x1F : 0x1F, force = chance(5) ? rnd() & 0x1F : 0;
    RefSetLayerMask(off, force);
    PortSetLayerMask(off, force);
}

static int fuzz(uint64_t first, uint64_t count) {
    int bad = 0;
    for (uint64_t i = first; i < first + count && bad < 5; i++) {
        random_state(i);
        bad += compare_frame("seed", i);
    }
    uint32_t a, b;
    PpuPortCounts(&a, &b);
    printf("fuzz %" PRIu64 "..%" PRIu64 ": %s (%u drawn from a capture, %u line by line)\n", first, first + count - 1,
           bad ? "FAILED" : "all pixels and side effects equal", a, b);
    return bad;
}

// --- recorded frames ------------------------------------------------------

static void load_record(const Record *r) {
    memset(gba_io, 0, sizeof gba_io);
    memcpy(gba_io, r->io[0], sizeof r->io[0]);
    memcpy(gba_pal, r->pal, sizeof r->pal);
    memcpy(gba_oam, r->oam, sizeof r->oam);
    memcpy(gba_vram, r->vram, sizeof r->vram);
    replay = r;
    hblank_kind = H_REPLAY;
    gNumHBlankIntrs = 0;
    *(uint32_t *)(void *)(gba_io + 0xB4) = 0x04000018;
    *(uint32_t *)(void *)(gba_io + 0xB8) = 0xA2600001;
    render_on = 1;
    RefSetLayerMask(0x1F, 0);
    PortSetLayerMask(0x1F, 0);
}

static int frames(int n, char **files) {
    static Record r;
    int bad = 0, total = 0, bitmap = 0, blend = 0, window = 0, affine = 0, per_line = 0, blank = 0;
    for (int i = 0; i < n; i++) {
        FILE *f = fopen(files[i], "rb");
        if (!f) { perror(files[i]); return 1; }
        while (fread(&r, sizeof r, 1, f) == 1) {
            load_record(&r);
            uint32_t d = r.io[80][0], e = r.io[80][40] >> 6 & 3;
            blank += (d & 0x80) != 0;
            bitmap += (d & 7) > 2;
            affine += (d & 7) == 1 || (d & 7) == 2;
            window += (d & 0xE000) != 0;
            blend += e == 1 || (e > 1 && r.io[80][42]);
            int moves = 0;
            for (int y = 1; y < 160; y++)
                moves |= r.io[y][0] != r.io[0][0] || memcmp(&r.io[y][4], &r.io[0][4], 0x50);
            per_line += moves;
            bad += compare_frame("frame", r.number);
            total++;
        }
        fclose(f);
    }
    printf("%d game frames: %s. Blank %d, affine %d, windows %d, blending or fading %d, per-line effects %d, bitmap %d\n",
           total, bad ? "FAILED" : total ? "all pixels equal" : "none given", blank, affine, window, blend, per_line, bitmap);
    return bad;
}

// --- unit tests -----------------------------------------------------------

static int failures;
#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

typedef struct { const PpuFrame *f; const PpuCapture *c; uint16_t *out; int y0, y1; } Job;
static void *run_job(void *p) {
    Job *j = p;
    PpuWork *w = malloc(sizeof *w);
    ppu_work_begin(w, j->f);
    ppu_lines(w, j->f, j->c->line, j->y0, j->y1, j->out, 240);
    free(w);
    return NULL;
}

static pthread_t background;
static PpuCapture background_capture;
static void *draw_background(void *out) {
    PpuFrame *f = malloc(sizeof *f);
    PpuWork *w = malloc(sizeof *w);
    ppu_capture_draw(&background_capture, f, w, 0, out, 240);
    free(f);
    free(w);
    return NULL;
}
static uint32_t frozen[PPU_VRAM_SIZE / 4], background_picture[240 * 80];
static int start_background(PpuCapture *c, void *user) {
    (void)user;
    ppu_capture_fill(c);
    background_capture = *c;
    ppu_capture_freeze_vram(&background_capture, frozen);
    pthread_create(&background, NULL, draw_background, background_picture);
    return 1;
}

static void unit(void) {
    static uint32_t whole[240 * 80], split[240 * 80];
    static PpuFrame f;
    static PpuWork w;
    static PpuCapture c;
    static uint32_t vram[PPU_VRAM_SIZE / 4];
    static Memory m;

    // Two cores, each with its own scratch, sharing one read-only frame.
    for (int i = 0; ppu_bench_scene(i, &c, vram); i++) {
        ppu_capture_draw(&c, &f, &w, 0, (uint16_t *)(void *)whole, 240);
        for (int cut = 40; cut < 160; cut += 40) {
            memset(split, 0, sizeof split);
            Job a = {&f, &c, (uint16_t *)(void *)split, 0, cut}, b = {&f, &c, (uint16_t *)(void *)split, cut, 160};
            pthread_t t;
            pthread_create(&t, NULL, run_job, &a);
            run_job(&b);
            pthread_join(t, NULL);
            CHECK(!memcmp(whole, split, sizeof whole));
        }
    }

    // In the background, with the simulation writing all over the live memory meanwhile.
    for (uint64_t s = 1; s < 60; s++) {
        random_state(s);
        if (hblank_kind == H_MEMORY || !render_on) continue;
        keep(&m);
        PortRenderFrame();
        memcpy(whole, PpuPortPicture(NULL), sizeof whole);
        bring_back(&m);
        PpuPortSetDraw(start_background, NULL);
        PortRenderFrame();
        memset(gba_vram, (int)s, sizeof gba_vram);
        memset(gba_pal, (int)s, sizeof gba_pal);
        memset(gba_oam, (int)s, sizeof gba_oam);
        PpuPortSetDraw(NULL, NULL);
        pthread_join(background, NULL);
        CHECK(!memcmp(whole, background_picture, sizeof whole));
    }

    // Fixes. An empty screen with a grey backdrop, fading to white.
    static uint16_t out[240 * 160], fixed[240 * 160];
    static uint16_t pal[512], oam[512];
    static PpuLine l;
    memset(vram, 0, sizeof vram);
    for (int i = 0; i < 128; i++) oam[i * 4] = 0x200;
    memset(&l, 0, sizeof l);
    pal[0] = 0x4210;
    l.io[40] = 0x00BF;
    l.io[42] = 16;
    ppu_begin(&f, vram, pal, oam, 0);
    ppu_work_begin(&w, &f);
    ppu_line(&w, &f, &l, 0, out);
    CHECK(out[0] == (PPU_FORMAT == PPU_FMT_RGBA5551 ? 0x8421 : 0x4210));
    ppu_begin(&f, vram, pal, oam, PPU_FIX_BACKDROP_FADE);
    ppu_work_begin(&w, &f);
    ppu_line(&w, &f, &l, 0, fixed);
    CHECK(fixed[0] == (PPU_FORMAT == PPU_FMT_RGBA5551 ? 0xFFFF : 0x7FFF));

    // An 8x16 sprite whose second tile is number 1024, which is tile 0 on the console.
    memset(&l, 0, sizeof l);
    l.io[0] = 0x1040;
    pal[257] = 0x7FFF;
    memset((uint8_t *)vram + 0x10000, 0x11, 32);
    oam[0] = 0x8000;
    oam[1] = 0;
    oam[2] = 1023;
    for (int fix = 0; fix < 2; fix++) {
        ppu_begin(&f, vram, pal, oam, fix ? PPU_FIX_OBJ_TILE_WRAP : 0);
        ppu_work_begin(&w, &f);
        ppu_line(&w, &f, &l, 8, out);
        CHECK((out[0] == out[100]) == !fix);
    }

    // A 64x64 double-size sprite at y = 140 ends on line 268, which is line 12.
    memset((uint8_t *)vram + 0x10000, 0x11, 0x8000);
    oam[0] = 0x0300 | 140;
    oam[1] = 0xC000;
    oam[2] = 0;
    oam[3] = oam[15] = 0x80; // drawn at twice its size
    for (int fix = 0; fix < 2; fix++) {
        ppu_begin(&f, vram, pal, oam, fix ? PPU_FIX_OBJ_Y_WRAP : 0);
        ppu_work_begin(&w, &f);
        ppu_line(&w, &f, &l, 11, out);
        CHECK((out[64] == out[200]) == !fix);
        ppu_line(&w, &f, &l, 12, out);
        CHECK(out[64] == out[200]);
        ppu_line(&w, &f, &l, 150, out);
        CHECK(out[64] != out[200]);
    }
    printf("unit tests: %s\n", failures ? "FAILED" : "passed");
}

// --- speed ----------------------------------------------------------------

static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void say(const char *s) { puts(s); }

static void race(const char *name) {
    static Memory m;
    double ref = 1e30, us = 1e30;
    keep(&m);
    for (int i = 0; i < 40; i++) {
        bring_back(&m);
        uint64_t t = now();
        RefRenderFrame();
        double d = (double)(now() - t) / 1000;
        if (d < ref) ref = d;
        bring_back(&m);
        t = now();
        PortRenderFrame();
        d = (double)(now() - t) / 1000;
        if (d < us) us = d;
    }
    printf("%-42s reference %7.1f us  fast %6.1f us  %5.1fx\n", name, ref, us, ref / us);
}

static void bench(int n, char **files) {
    static PpuCapture c;
    static Record r;
    const char *name;
    puts("PortRenderFrame, best of 40:");
    render_on = 1;
    for (int i = 0; (name = ppu_bench_scene(i, &c, gba_vram)); i++) {
        memset(gba_io, 0, sizeof gba_io);
        memcpy(gba_io, c.line[0].io, sizeof c.line[0].io);
        memcpy(gba_pal, c.pal, sizeof c.pal);
        memcpy(gba_oam, c.oam, sizeof c.oam);
        hblank_kind = H_NONE;
        race(name);
    }
    for (int i = 0; i < n; i++) {
        FILE *f = fopen(files[i], "rb");
        if (!f) continue;
        double ref = 0, us = 0, worst_ref = 0, worst = 0;
        int count = 0;
        static Memory m;
        while (fread(&r, sizeof r, 1, f) == 1) {
            load_record(&r);
            keep(&m);
            double best_ref = 1e30, best = 1e30;
            for (int k = 0; k < 3; k++) {
                bring_back(&m);
                uint64_t t = now();
                RefRenderFrame();
                double d = (double)(now() - t) / 1000;
                if (d < best_ref) best_ref = d;
                bring_back(&m);
                t = now();
                PortRenderFrame();
                d = (double)(now() - t) / 1000;
                if (d < best) best = d;
            }
            ref += best_ref;
            us += best;
            if (best_ref > worst_ref) worst_ref = best_ref;
            if (best > worst) worst = best;
            count++;
        }
        fclose(f);
        if (count)
            printf("%d game frames: reference mean %.1f us, worst %.1f us; fast mean %.1f us, worst %.1f us; %.1fx\n",
                   count, ref / count, worst_ref, us / count, worst, ref / us);
    }
    puts("ppu_bench(), as the 3DS app will call it:");
    ppu_bench(NULL, now, 1e9, say);
}

int main(int argc, char **argv) {
    if (argc >= 4 && !strcmp(argv[1], "fuzz")) return fuzz(strtoull(argv[2], 0, 0), strtoull(argv[3], 0, 0)) != 0;
    if (argc >= 2 && !strcmp(argv[1], "frames")) return frames(argc - 2, argv + 2) != 0;
    if (argc >= 2 && !strcmp(argv[1], "unit")) { unit(); return failures != 0; }
    if (argc >= 2 && !strcmp(argv[1], "bench")) { bench(argc - 2, argv + 2); return 0; }
    fprintf(stderr, "usage: %s fuzz FIRST COUNT | frames FILE... | unit | bench [FILE...]\n", argv[0]);
    return 2;
}

// See ppu_wide.h. The painters are those of ppu_fast.c, compiled for the larger picture.
#include "ppu_wide.h"

#define PPU_WIDE 1
#define PPU_WIDE_ROOMS // with the tiles that are kept from one picture to the next
#define PPU_W PPU_WIDE_W
#define PPU_H PPU_WIDE_H
#define PPU_SPRITES PPU_WIDE_SPRITES
#define PPU_WIDE_SPANS 6
#define PPU_SPARE 16 // a double step of the background can end 10 pixels past the edge
// Names of its own, next to those of the classic picture.
#define ppu_begin wide_unused_begin
#define ppu_work_begin wide_work_begin
#define ppu_line wide_line
#define ppu_lines wide_lines
#include "ppu_fast.c"

// Nearly every room has no blending. Everything that is the same for all lines is decided once then, and all
// colours come straight from the palette. Any other picture goes through ppu_fast.c line by line.
#ifdef KEEPS_ROOM
#define PAIRS_PAY 64 // tiles' lines of a palette, for which a table is worth making

// A sprite of 16 colours that is not turned, with all of its tiles. Only the columns in the picture.
typedef struct {
    const uint8_t *tile;    // the leftmost, of the first row
    const WidePairs *pairs; // its palette; NULL: any other sprite
    int16_t x, y;           // of the leftmost tile
    int16_t pitch;          // from one row of tiles to the next, in bytes
    uint8_t tiles;          // columns
    uint8_t turn;           // for a line's number: 0, or the last one if it is upside down
    uint8_t way;            // 1: x is odd, 2: mirrored
} WideSprite;

enum { STEP_END, STEP_ROOM, STEP_TILES, STEP_TILES8, STEP_SPRITES };
struct PpuWideFrame {
    PpuFrame f;
    PpuLine line;
    int plain;                            // without blending. The rest is only set in this case
    struct { uint8_t what, bg; } step[4]; // from back to front
    const uint32_t *pairs[16];            // the backgrounds' tables of two pixels, or NULL
    int words;                            // of the sprites' bits in use
    WideSprite sprite[PPU_SPRITES];
};
#else
struct PpuWideFrame { PpuFrame f; PpuLine line; };
#endif
struct PpuWideWork { PpuWork w; };
const size_t ppu_wide_frame_size = sizeof(PpuWideFrame), ppu_wide_work_size = sizeof(PpuWideWork);
_Static_assert(sizeof(PpuWideFrame) <= PPU_WIDE_FRAME_MAX, "PPU_WIDE_FRAME_MAX");
_Static_assert(sizeof(PpuWideWork) <= PPU_WIDE_WORK_MAX, "PPU_WIDE_WORK_MAX");

static void take_sprite(PpuFrame *f, int i, const PpuWideSprite *in, const int16_t affine[32][4]) {
    PpuSprite *s = &f->sprite[i];
    uint32_t mode = in->a0 >> 10 & 3, shape = in->a0 >> 14, size = in->a1 >> 14;
    int turned = in->a0 >> 8 & 1, twice = in->a0 >> 9 & 1;
    s->box_h = 0; // not in the picture
    s->sheen = 0;
    if ((!turned && twice) || mode >= 2) return;
    s->x = in->x;
    s->y = in->y;
    s->w = obj_w[shape][size];
    s->h = obj_h[shape][size];
    s->box_w = (uint8_t)(s->w << (turned & twice));
    s->box_h = (uint8_t)(s->h << (turned & twice));
    if (s->x + s->box_w <= 0 || s->x >= PPU_W) {
        s->box_h = 0;
        return;
    }
    s->tile = in->a2 & 0x3FF;
    s->mode = (uint8_t)mode;
    s->affine = (uint8_t)turned;
    s->is256 = in->a0 >> 13 & 1;
    s->flip = turned ? 0 : in->a1 >> 12 & 3;
    s->attr = (uint16_t)(OBJ_SOLID | (in->a2 >> 10 & 3) << OBJ_PRIO_SHIFT | (mode == 1 ? OBJ_SEMI : 0) |
                         (s->is256 ? 0 : (in->a2 >> 12) << 4));
    s->tiles = in->tiles;
    s->tile_count = in->tile_count;
    if (turned) {
        const int16_t *m = affine[in->a1 >> 9 & 31];
        s->pa = m[0];
        s->pb = m[1];
        s->pc = m[2];
        s->pd = m[3];
    }
    add_lines(f, i, s->y, s->y + s->box_h);
}

#ifdef KEEPS_ROOM
// --- pictures without blending ----------------------------------------------

// Four words or a half-word at each end: a tile's line without a hole. odd: q is one pixel past a word.
INLINE void full_line(int odd, uint16_t *q, const uint32_t *two, uint32_t w) {
    if (odd) {
        Word *z = (Word *)(void *)(q + 1);
        *q = (uint16_t)two[w & 15];
        z[0] = two[w >> 4 & 255], z[1] = two[w >> 12 & 255], z[2] = two[w >> 20 & 255];
        q[7] = (uint16_t)two[w >> 28];
    } else {
        Word *z = (Word *)(void *)q;
        z[0] = two[w & 255], z[1] = two[w >> 8 & 255], z[2] = two[w >> 16 & 255], z[3] = two[w >> 24];
    }
}

INLINE void sprite_line(int odd, int mirror, uint16_t *q, const uint8_t *in, const WideSprite *s) {
    const uint16_t *pal = s->pairs->colour, *end = q + s->tiles * 8;
    const uint32_t *two = s->pairs->two;
    uint32_t ones = 0x11111111u;
    IN_REGISTER(ones);
    do {
        uint32_t w = *(const Word *)(const void *)in;
        in += mirror ? -32 : 32;
        if (!w) continue;
        if (mirror) w = flip4(w);
        if ((w - ones) & ~w & ones << 3) row4(PLAIN, NULL, (Spot){q, NULL}, w, pal, 0);
        else full_line(odd, q, two, w); // no pixel is 0
    } while ((q += 8) < end);
}

static __attribute__((noinline)) void sprites_line(uint16_t *line, const PpuWideFrame *wf, int y) {
    const PpuFrame *f = &wf->f;
    for (int k = wf->words - 1; k >= 0; k--) {
        uint32_t bits = f->line_sprites[y][k];
        while (bits) {
            int i = 31 - __builtin_clz(bits);
            const WideSprite *s = &wf->sprite[k * 32 + i];
            bits ^= 1u << i;
            if (UNLIKELY(!s->pairs)) {
                obj_draw(DIRECT, line, f->pal + 256, f, k * 32 + i, y, wf->line.io[R_DISPCNT] >> 6 & 1);
                continue;
            }
            int row = (y - s->y) ^ s->turn;
            const uint8_t *in = s->tile + (row >> 3) * s->pitch + (row & 7) * 4;
            uint16_t *q = line + s->x;
            switch (s->way) {
            case 0: sprite_line(0, 0, q, in, s); break;
            case 1: sprite_line(1, 0, q, in, s); break;
            case 2: sprite_line(0, 1, q, in, s); break;
            case 3: sprite_line(1, 1, q, in, s); break;
            }
        }
    }
}

// A layer of tiles of 16 colours.
INLINE void tiles_line(int odd, uint16_t *q, const PpuWideFrame *wf, const uint8_t *chars, uint32_t row, const uint16_t *e,
                       const uint16_t *end) {
    uint32_t ones = 0x11111111u;
    IN_REGISTER(ones);
    for (; e < end; q += 8) {
        uint32_t c = *e++, off = (c & 0x3FF) * 32 + row;
        if (c & 0x800) off ^= 7 * 4;
        uint32_t w = *(const Word *)(const void *)(chars + off);
        if (!w) continue;
        if (c & 0x400) w = flip4(w);
        const uint32_t *two = wf->pairs[c >> 12];
        if (two && !((w - ones) & ~w & ones << 3)) {
            full_line(odd, q, two, w);
            continue;
        }
        row4(PLAIN, NULL, (Spot){q, NULL}, w, wf->f.pal + (c >> 12) * 16, 0);
    }
}

static __attribute__((noinline)) void tiles_plain(uint16_t *line, const PpuWideFrame *wf, int bg, const PpuWideTiles *in,
                                                  uint32_t sy) {
    uint32_t row = sy >> 3;
    const uint8_t *chars = wf->f.vram + (wf->line.io[R_BGCNT + bg] >> 2 & 3) * 0x4000u;
    const uint16_t *e = in->cell[row] + in->first[row], *end = in->cell[row] + in->end[row];
    uint16_t *q = line + in->first[row] * 8 - in->fine_x;
    if (in->fine_x & 1) tiles_line(1, q, wf, chars, (sy & 7) * 4, e, end);
    else tiles_line(0, q, wf, chars, (sy & 7) * 4, e, end);
}

static void plain_line(PpuWork *w, const PpuWideFrame *wf, int y, uint16_t *line) {
    const PpuFrame *f = &wf->f;
    uint32_t cnt = wf->line.io[R_DISPCNT];
    Paint p = {.kind = PLAIN, .pal = f->pal, .line = line};
    if (cnt & FAR_LAYER << 8) far_begin(w, f, &p, y, cnt >> 8, 0, 0, 0);
    else fill(line, 0, PPU_W, f->pal[0]);
    for (int i = 0; wf->step[i].what != STEP_END; i++) {
        int bg = wf->step[i].bg;
        switch (wf->step[i].what) {
        case STEP_ROOM: kept_room(f, y, &p); break;
        case STEP_TILES: {
            const PpuWideTiles *in = bg == 1 ? &f->scene->front : &f->scene->room;
            uint32_t sy = (uint32_t)y + in->fine_y;
            if (in->first[sy >> 3] < in->end[sy >> 3]) tiles_plain(line, wf, bg, in, sy); // the display is only a few lines high
            break;
        }
        case STEP_TILES8: tiles8_plain(f, &wf->line, bg, y, 0, PPU_W, &p); break;
        case STEP_SPRITES: sprites_line(line, wf, y); break;
        }
    }
}

static __attribute__((noinline)) void plain_lines(PpuWork *w, const PpuWideFrame *wf, int y0, int y1, uint16_t *out, size_t stride) {
    for (int y = y0; y < y1; y++) {
        Word *q = (Word *)(void *)(out + (size_t)y * stride);
        if (STRAIGHT(y, y0, y1, stride)) {
            // Straight into the picture. That spills over both ends of the line: the line before gets
            // its pixels back, and the next one is painted later.
            uint32_t a = q[-4], b = q[-3], c = q[-2], d = q[-1];
            plain_line(w, wf, y, (uint16_t *)(void *)q);
            q[-4] = a, q[-3] = b, q[-2] = c, q[-1] = d;
        } else {
            plain_line(w, wf, y, w->line[0] + 8);
            copy_words(q, w->line[0] + 8, PPU_W / 2);
        }
    }
}

// Whether the picture can be painted without blending, and how. Never with another result than ppu_fast.c's.
static int plan_plain(PpuWideFrame *wf, const PpuWideScene *s) {
    PpuFrame *f = &wf->f;
    const uint16_t *io = wf->line.io;
    uint32_t cnt = io[R_DISPCNT], layers = cnt >> 8 & (FAR_LAYER | 2 | 8), effect = io[R_BLDCNT] >> 6 & 3;
    uint32_t semi = 0, prios = 0, lines[16] = {0};
    if (cnt & 0x80 || effect) return 0;
    wf->words = cnt & 0x1000 ? (s->sprites + 31) >> 5 : 0;
    for (int i = 0; wf->words && i < s->sprites; i++) {
        const PpuSprite *o = &f->sprite[i];
        WideSprite *t = &wf->sprite[i];
        if (!o->box_h) continue; // not in the picture
        semi |= o->attr & OBJ_SEMI;
        prios |= 1u << (o->attr >> OBJ_PRIO_SHIFT & 3);
        int wide = o->w >> 3, pitch = cnt & 0x40 ? wide : 32, from = o->x > -8 ? 0 : (-8 - o->x) / 8 + 1;
        int to = (PPU_W - o->x + 7) >> 3;
        if (to > wide) to = wide;
        t->pairs = NULL;
        t->tiles = 0;
        if (o->sheen || o->affine || o->is256 || o->tile + (uint32_t)(((o->h >> 3) - 1) * pitch + wide - 1) >= o->tile_count) continue;
        t->tile = o->tiles + (o->tile + (uint32_t)(o->flip & 1 ? wide - 1 - from : from)) * 32;
        t->x = (int16_t)(o->x + from * 8);
        t->y = o->y;
        t->pitch = (int16_t)(pitch * 32);
        t->tiles = (uint8_t)(to - from);
        t->turn = o->flip & 2 ? (uint8_t)(o->h - 1) : 0; // the height is a power of two
        t->way = (uint8_t)((t->x & 1) | (o->flip & 1) << 1);
        lines[o->attr >> 4 & 15] += (uint32_t)(t->tiles * o->h);
    }
    if (semi && io[R_BLDCNT] >> 8) return 0;
    if (prios & (prios - 1)) return 0; // which sprite is in front has to be found out for every pixel
    for (uint32_t i = 0; i < 16; i++) {
        wf->pairs[i] = sWidePairs[i].made && same_colours(sWidePairs[i].colour, f->pal + i * 16) ? sWidePairs[i].two : NULL;
        if (lines[i] >= PAIRS_PAY) wide_pairs(&sWidePairs[16 + i], f->pal + 256 + i * 16);
    }
    for (int i = 0; wf->words && i < s->sprites; i++) {
        const PpuSprite *o = &f->sprite[i];
        WideSprite *t = &wf->sprite[i];
        uint32_t pal = o->attr >> 4 & 15;
        if (o->box_h && t->tiles && lines[pal] >= PAIRS_PAY) t->pairs = &sWidePairs[16 + pal];
    }
    int n = 0;
    for (uint32_t prio = 4; prio-- > 0;) {
        for (uint32_t bg = 3; bg != ~0u; bg -= 2) {
            if (!(layers >> bg & 1) || (io[R_BGCNT + bg] & 3) != prio) continue;
            wf->step[n].what = bg == 3 && f->keeps ? STEP_ROOM : io[R_BGCNT + bg] & 0x80 ? STEP_TILES8 : STEP_TILES;
            wf->step[n++].bg = (uint8_t)bg;
        }
        if (prios >> prio & 1) wf->step[n++].what = STEP_SPRITES;
    }
    wf->step[n].what = STEP_END;
    return 1;
}
#endif

// --- the interface ------------------------------------------------------------

// What is kept from one picture to the next is changed here and nowhere else, except for the rows of the
// background. So the lines of one picture have to be done before the next one begins.

void ppu_wide_begin(PpuWideFrame *wf, const PpuWideScene *s) {
    PpuFrame *f = &wf->f;
    f->vram = s->vram;
    f->fix = 0;
    f->sheens = NULL;
    f->scene = s;
    f->layers = FAR_LAYER | 2 | 8;
    for (int i = 0; i < 512; i++) f->pal[i] = (uint16_t)encode(s->pal[i]);
    memset(f->line_sprites, 0, sizeof f->line_sprites);
    for (int i = 0; i < s->sprites; i++) take_sprite(f, i, &s->sprite[i], s->affine);
    if (s->sheens) take_sheens(f, s->sheens, s->sprites, &s->sprite[0].middle_x, sizeof s->sprite[0] / 2);
    f->keeps = keep_room(f, s);
    memset(&wf->line, 0, sizeof wf->line);
    memcpy(wf->line.io, s->io, sizeof wf->line.io);
    wf->line.io[R_DISPCNT] &= 0x1FF8; // mode 0, no windows
#ifdef KEEPS_ROOM
    wf->plain = plan_plain(wf, s);
#endif
}

void ppu_wide_work_begin(PpuWideWork *w, const PpuWideFrame *f) {
    w->w.far_key[0] = w->w.far_key[1] = w->w.far_filled_key = ~0u;
#ifdef KEEPS_ROOM
    if (f->plain) return; // needs no other palettes and no line for sprites
#endif
    wide_work_begin(&w->w, &f->f);
}

void ppu_wide_lines(PpuWideWork *w, const PpuWideFrame *f, int y0, int y1, uint16_t *out, size_t stride) {
#ifdef KEEPS_ROOM
    if (f->plain) {
        plain_lines(&w->w, f, y0, y1, out, stride);
        return;
    }
#endif
    for (int y = y0; y < y1; y++) {
        w->w.between = STRAIGHT(y, y0, y1, stride);
        wide_line(&w->w, &f->f, &f->line, y, out + (size_t)y * stride);
    }
}

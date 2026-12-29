// See ppu_screen.h.
#include "ppu_screen.h"

#define PPU_WIDE 1
#define PPU_W PPU_WIDE_W
#define PPU_H PPU_WIDE_H
#define PPU_SPRITES PPU_WIDE_SPRITES
#define PPU_WIDE_SPANS 6
#define PPU_SPARE 16
// Names of its own. What is not used of these files stays out of the program.
#define ppu_begin screen_unused_begin
#define ppu_work_begin screen_work_begin
#define ppu_line screen_unused_line
#define ppu_lines screen_unused_lines
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ppu_fast.c"

static PpuFrame sFrame __attribute__((aligned(32)));
static PpuWork sWork __attribute__((aligned(32)));

static void take_sprites(PpuFrame *f, const PpuWideScene *in) {
    memset(f->line_sprites, 0, sizeof f->line_sprites);
    for (int i = 0; i < in->sprites; i++) {
        const PpuWideSprite *a = &in->sprite[i];
        PpuSprite *s = &f->sprite[i];
        s->sheen = 0;
        uint32_t mode = a->a0 >> 10 & 3, shape = a->a0 >> 14, size = a->a1 >> 14;
        int turned = a->a0 >> 8 & 1, twice = a->a0 >> 9 & 1;
        if ((!turned && twice) || mode >= 2) continue;
        s->x = a->x;
        s->y = a->y;
        s->w = obj_w[shape][size];
        s->h = obj_h[shape][size];
        s->box_w = (uint8_t)(s->w << (turned & twice));
        s->box_h = (uint8_t)(s->h << (turned & twice));
        if (s->x + s->box_w <= 0 || s->x >= PPU_W) continue;
        s->tile = a->a2 & 0x3FF;
        s->mode = (uint8_t)mode;
        s->affine = (uint8_t)turned;
        s->is256 = a->a0 >> 13 & 1;
        s->flip = turned ? 0 : a->a1 >> 12 & 3;
        s->attr = (uint16_t)(OBJ_SOLID | (a->a2 >> 10 & 3) << OBJ_PRIO_SHIFT | (mode == 1 ? OBJ_SEMI : 0) |
                             (s->is256 ? 0 : (a->a2 >> 12) << 4));
        s->tiles = a->tiles;
        s->tile_count = a->tile_count;
        if (turned) {
            const int16_t *m = in->affine[a->a1 >> 9 & 31];
            s->pa = m[0], s->pb = m[1], s->pc = m[2], s->pd = m[3];
        }
        add_lines(f, i, s->y, s->y + s->box_h);
    }
    if (in->sheens) take_sheens(f, in->sheens, in->sprites, &in->sprite[0].middle_x, sizeof in->sprite[0] / 2);
}

// --- backgrounds ------------------------------------------------------------

typedef struct {
    LinePlan lp;
    const PpuScreen *s;
} Plan;

// Two pixels at once: for a byte of a tile both colours, for tiles without a transparent pixel. A table
// is made for a palette that many tiles use, and only for this picture.
enum { PAIR_SETS = 4, PAIR_TABLES = 24, PAIR_WORTH = 48 };
typedef struct {
    const uint16_t *pal;        // of the layer: as it is, faded or marked
    const uint32_t *table[16];
    uint8_t used[16];
} Pairs;
static Pairs sPairs[PAIR_SETS];
static uint32_t sPairTable[PAIR_TABLES][256] __attribute__((aligned(32)));
static int sPairSets, sPairTables;

static Pairs *pairs_of(const uint16_t *pal) {
    for (int i = 0; i < sPairSets; i++) if (sPairs[i].pal == pal) return &sPairs[i];
    if (sPairSets == PAIR_SETS) return NULL;
    Pairs *new = &sPairs[sPairSets++];
    memset(new, 0, sizeof *new);
    new->pal = pal;
    return new;
}

static __attribute__((noinline)) void make_pairs(Pairs *in, uint32_t n) {
    if (sPairTables == PAIR_TABLES) return;
    uint32_t *t = sPairTable[sPairTables++];
    const uint16_t *pal = in->pal + n * 16;
    in->table[n] = t;
    for (int b = 0; b < 16; b++) {
        uint32_t right = (uint32_t)pal[b] << 16;
        for (int a = 0; a < 16; a++) *t++ = right | pal[a];
    }
}

// Whole tiles of four bits, PLAIN: what text_tile() draws. odd: x is.
INLINE void plain_cells(int odd, const Paint *p, Pairs *pairs, const uint8_t *chars, uint32_t row, int x, const uint16_t *e,
                        const uint16_t *stop) {
    uint32_t ones = 0x11111111u;
    IN_REGISTER(ones);
    for (uint16_t *q = p->line + x; e < stop; q += 8) {
        uint32_t c = *e++, off = (c & 0x3FF) * 32 + row, n = c >> 12;
        if (c == PPU_SCREEN_NO_TILE) continue;
        if (c & 0x800) off ^= 7 * 4;
        uint32_t w = *(const Word *)(const void *)(chars + off);
        if (!w) continue;
        if (c & 0x400) w = flip4(w);
        if (LIKELY(!((w - ones) & ~w & ones << 3))) { // no pixel is 0
            const uint32_t *two = pairs->table[n];
            if (LIKELY(two)) {
                if (odd) {
                    Word *z = (Word *)(void *)(q + 1);
                    *q = (uint16_t)two[w & 15];
                    z[0] = two[w >> 4 & 255], z[1] = two[w >> 12 & 255], z[2] = two[w >> 20 & 255];
                    q[7] = (uint16_t)two[w >> 28];
                } else {
                    Word *z = (Word *)(void *)q;
                    z[0] = two[w & 255], z[1] = two[w >> 8 & 255], z[2] = two[w >> 16 & 255], z[3] = two[w >> 24];
                }
                continue;
            }
            if (++pairs->used[n] == PAIR_WORTH) make_pairs(pairs, n);
        }
        row4(PLAIN, p, (Spot){q, NULL}, w, p->pal + n * 16, 0);
    }
}

// Pixels x0 to x1 - 1. Tiles at the ends hang over; the line has room for that at the edges of the
// picture, and at those of a window the caller cuts them off with a mask.
INLINE void cells_bg(int kind, int is256, const PpuFrame *f, uint32_t cnt, const PpuScreenTiles *in, int y,
                     int x0, int x1, const Paint *p) {
    int sy = y - in->y, row = sy >> 3, x = in->x + (in->shift ? in->shift[y] : 0);
    uint32_t chars = (cnt >> 2 & 3) * 0x4000u, bits = is256 ? 8 : 4;
    TextLine t = {f->vram + chars, (uint32_t)(sy & 7) * bits, PPU_VRAM_SIZE - chars};
    int col = in->first[row], end = in->end[row], some = (x0 - x) >> 3;
    if (col < some) col = some;
    some = (x1 - x + 7) >> 3;
    if (end > some) end = some;
    const uint16_t *e = &in->cell[row][col], *stop = &in->cell[row][end];
    int cut = x0 != 0 || x1 != PPU_W;
    x += col * 8;
    if (kind == PLAIN && !is256 && !cut) {
        Pairs *pairs = pairs_of(p->pal);
        if (pairs) {
            if (x & 1) plain_cells(1, p, pairs, t.chars, t.row, x, e, stop);
            else plain_cells(0, p, pairs, t.chars, t.row, x, e, stop);
            return;
        }
    }
    uint32_t blank = PPU_SCREEN_NO_TILE; // the last entry with nothing on this line: often many next to each other
    for (; e < stop; e++, x += 8) {
        if (*e == blank || *e == PPU_SCREEN_NO_TILE) continue;
        if (!is256) {
            uint32_t off = (*e & 0x3FF) * 32 + t.row;
            if (*e & 0x800) off ^= 7 * 4;
            if (!*(const Word *)(const void *)(t.chars + off)) {
                blank = *e;
                continue;
            }
        }
        uint64_t mask = ~0ull;
        if (UNLIKELY(cut)) {
            if (x < x0) mask <<= (uint32_t)(x0 - x) * bits;
            if (x + 8 > x1) {
                uint32_t over = (uint32_t)(x + 8 - x1);
                mask &= is256 ? ~0ull >> over * 8 : ~0u >> over * 4;
            }
        }
        text_tile(kind, is256, p, &t, x, *e, mask);
    }
}

// Pixels x to end - 1 of a picture of palette numbers.
INLINE void numbers(int kind, const Paint *p, const uint8_t *z, int x, int end) {
    Spot at = spot(kind, p, 0);
    for (; x < end && (uintptr_t)z & 3; x++) {
        uint32_t i = *z++;
        if (i) put(kind, p, at, x, p->pal, i * 2, p->deep);
    }
    for (; x + 4 <= end; x += 4, z += 4) row8(kind, p, spot(kind, p, x), 0, *(const Word *)(const void *)z, p->pal, p->deep);
    for (; x < end; x++) {
        uint32_t i = *z++;
        if (i) put(kind, p, at, x, p->pal, i * 2, p->deep);
    }
}

INLINE void fill_bg(int kind, const PpuScreenFill *in, int shift, int y, int x0, int x1, const Paint *p) {
    int row = y - in->y, x = in->x + shift, from = x0, to = x1;
    if (in->round_y) row &= in->h - 1;
    if ((unsigned)row >= (unsigned)in->h) return;
    int inside = (unsigned)(row - in->hole_y) < (unsigned)in->hole_h, a = x + in->hole_x, b = a + in->hole_w;
    if (inside && in->round_x) return; // the tiles go round, too
    const uint8_t *px = in->px + row * in->w;
    if (!in->round_x) {
        if (from < x) from = x;
        if (to > x + in->w) to = x + in->w;
    }
    for (int part = 0; part < 2; part++) {
        int c = part ? (inside && b > from ? b : from) : from, end = !part ? (inside ? (a < to ? a : to) : to) : to;
        if (part && !inside) break;
        if (in->round_x) {
            while (c < end) { // up to where it begins again
                int q = (c - x) & (in->w - 1), stop = c + in->w - q;
                if (stop > end) stop = end;
                numbers(kind, p, px + q, c, stop);
                c = stop;
            }
        } else {
            numbers(kind, p, px + (c - x), c, end);
        }
    }
}

// Which cells of a turned background are not empty. Found anew for each picture, from the memory that the
// picture is drawn from: so it can never be of another one, whatever happened to the memory before.
typedef struct {
    int x0, y0, x1, y1;         // all of them are in here
    uint8_t first[128], end[128]; // in each row
    uint8_t empty[256];         // tiles: 1: empty, 2: not, 0: not in the map
    int16_t edge[129];          // if it is only enlarged: the first column of the picture that shows a cell, or one after it
    int upright;
} Turned;
static Turned sTurned[2];

static void look_at_turned(Turned *t, const PpuFrame *f, uint32_t cnt, const PpuScreenTurned *in) {
    const uint8_t *chars = f->vram + (cnt >> 2 & 3) * 0x4000, *map = f->vram + (cnt >> 8 & 31) * 0x800;
    int cells = 16 << (cnt >> 14);
    uint32_t none = 0; // four empty cells
    int some = 0;
    memset(t->empty, 0, sizeof t->empty);
    t->x0 = t->y0 = cells, t->x1 = t->y1 = 0;
    for (int y = 0; y < cells; y++) {
        int first = cells, end = 0;
        for (int x = 0; x < cells; x += 4, map += 4) {
            if (some && *(const Word *)(const void *)map == none) continue;
            for (int i = 0; i < 4; i++) {
                uint32_t c = map[i];
                if (!t->empty[c]) {
                    const Word *z = (const Word *)(const void *)(chars + c * 64);
                    int k = 0;
                    while (k < 16 && !z[k]) k++;
                    t->empty[c] = k < 16 ? 2 : 1;
                    if (k == 16) none = c * 0x01010101u, some = 1;
                }
                if (t->empty[c] == 1) continue;
                if (first > x + i) first = x + i;
                end = x + i + 1;
            }
        }
        t->first[y] = (uint8_t)first, t->end[y] = (uint8_t)end;
        if (!end) continue;
        if (first < t->x0) t->x0 = first;
        if (end > t->x1) t->x1 = end;
        if (y < t->y0) t->y0 = y;
        t->y1 = y + 1;
    }
    t->upright = !(cnt & 0x2000) && !in->pc && !in->pb && in->pa > 0;
    if (t->upright) {
        int32_t cx = in->x, next = 0;
        int n = 0;
        for (int x = 0; x < PPU_W && n <= cells; x++, cx += in->pa)
            while (n <= cells && cx >= next) t->edge[n++] = (int16_t)x, next += 8 << 8;
        while (n <= cells) t->edge[n++] = PPU_W;
    }
}

// The steps n from *from to *to - 1 for which 0 <= c + n * d < size.
static void within(int32_t c, int32_t d, int32_t size, int *from, int *to) {
    int a = *from, b = *to;
    if (d < 0) c = size - 1 - c, d = -d; // from the other end
    if (!d || c >= size) {
        if (c < 0 || c >= size) *to = a;
        return;
    }
    if (c < 0) {
        int n = (-c + d - 1) / d;
        if (n > a) a = n;
    }
    int n = (size - c + d - 1) / d;
    if (n < b) b = n;
    *from = a, *to = b < a ? a : b;
}

INLINE void turned_bg(int kind, const PpuFrame *f, uint32_t cnt, const PpuScreenTurned *in, const Turned *t, int y, int x0,
                      int x1, const Paint *p) {
    const uint8_t *chars = f->vram + (cnt >> 2 & 3) * 0x4000, *map = f->vram + (cnt >> 8 & 31) * 0x800;
    uint32_t shift = 4 + (cnt >> 14), mask = (128u << (cnt >> 14)) - 1;
    int32_t pa = in->pa, pc = in->pc, cx = in->x + in->pb * y + pa * x0, cy = in->y + in->pd * y + pc * x0;
    Spot at = spot(kind, p, 0);
    if (cnt & 0x2000) { // goes round
        for (int x = x0; x < x1; x++, cx += pa, cy += pc) {
            uint32_t tx = (uint32_t)(cx >> 8) & mask, ty = (uint32_t)(cy >> 8) & mask;
            uint32_t i = chars[map[(ty >> 3 << shift) + (tx >> 3)] * 64u + (ty & 7) * 8 + (tx & 7)];
            if (i) put(kind, p, at, x, p->pal, i * 2, p->deep);
        }
        return;
    }
    if (t->upright) { // only enlarged, as the maps are: one row of the background for the whole line
        uint32_t ty = (uint32_t)(cy >> 8);
        if (ty > mask) return;
        const uint8_t *cells = map + (ty >> 3 << shift), *row = chars + (ty & 7) * 8;
        for (int c = t->first[ty >> 3], end = t->end[ty >> 3]; c < end; c++) {
            const uint8_t *z = row + cells[c] * 64u;
            const Word *all = (const Word *)(const void *)z;
            if (!(all[0] | all[1])) continue;
            int x = t->edge[c], stop = t->edge[c + 1];
            if (x < x0) x = x0;
            if (stop > x1) stop = x1;
            int32_t from = in->x + pa * x;
            for (; x < stop; x++, from += pa) {
                uint32_t i = z[from >> 8 & 7];
                if (i) put(kind, p, at, x, p->pal, i * 2, p->deep);
            }
        }
        return;
    }
    // Only the part of the line where something of the background is.
    int from = 0, to = x1 - x0;
    within(cx - (t->x0 << 11), pa, (t->x1 - t->x0) << 11, &from, &to);
    within(cy - (t->y0 << 11), pc, (t->y1 - t->y0) << 11, &from, &to);
    if (from >= to) return;
    cx += pa * from, cy += pc * from;
    for (int x = x0 + from, stop = x0 + to; x < stop; x++, cx += pa, cy += pc) {
        uint32_t tx = (uint32_t)cx >> 8, ty = (uint32_t)cy >> 8;
        uint32_t i = chars[map[(ty >> 3 << shift) + (tx >> 3)] * 64u + (ty & 7) * 8 + (tx & 7)];
        if (i) put(kind, p, at, x, p->pal, i * 2, p->deep);
    }
}

#define SCREEN_FN(name, kind, call) \
    static __attribute__((noinline)) void name(const PpuFrame *f, uint32_t cnt, const PpuScreen *s, int bg, int y, \
                                               int x0, int x1, const Paint *p) { call; }
#define CELLS(kind, is256) \
    if (s->fill.px && s->fill.bg == bg) fill_bg(kind, &s->fill, s->tiles[bg].shift ? s->tiles[bg].shift[y] : 0, y, x0, x1, p); \
    cells_bg(kind, is256, f, cnt, &s->tiles[bg], y, x0, x1, p)
#define TURNED(kind) turned_bg(kind, f, cnt, &s->turn[bg - 2], &sTurned[bg - 2], y, x0, x1, p)
SCREEN_FN(cells4_plain, PLAIN, CELLS(PLAIN, 0))
SCREEN_FN(cells4_mix, MIX, CELLS(MIX, 0))
SCREEN_FN(cells4_deep, DEEP, CELLS(DEEP, 0))
SCREEN_FN(cells8_plain, PLAIN, CELLS(PLAIN, 1))
SCREEN_FN(cells8_mix, MIX, CELLS(MIX, 1))
SCREEN_FN(cells8_deep, DEEP, CELLS(DEEP, 1))
SCREEN_FN(turned_plain, PLAIN, TURNED(PLAIN))
SCREEN_FN(turned_mix, MIX, TURNED(MIX))
SCREEN_FN(turned_deep, DEEP, TURNED(DEEP))

typedef void ScreenFn(const PpuFrame *, uint32_t, const PpuScreen *, int, int, int, int, const Paint *);
static ScreenFn *const screen_fn[3][3] = { // [4 bit, 8 bit, turned][kind]
    {cells4_plain, cells4_mix, cells4_deep},
    {cells8_plain, cells8_mix, cells8_deep},
    {turned_plain, turned_mix, turned_deep},
};

// --- lines --------------------------------------------------------------------

// piece() of ppu_fast.c for these backgrounds.
static void part(PpuWork *w, Plan *plan, uint32_t control, int x0, int x1) {
    LinePlan *lp = &plan->lp;
    const PpuFrame *f = lp->f;
    uint32_t layers = lp->layers & control, t1 = 0, t2 = 0;
    Blocks semi = 0;
    int fading = 0, kind = PLAIN;
    if (x0 >= x1) return;

    if (control & 0x20) {
        semi = layers & 16 ? lp->o.semi_blocks & blocks_of(x0, x1) : 0;
        t2 = lp->bldcnt >> 8 & (layers | 0x20);
        if (lp->effect == 1 || (lp->effect >= 2 && lp->evy)) t1 = lp->bldcnt & layers;
        fading = lp->effect >= 2 && t1;
        if (t2 && ((lp->effect == 1 && t1) || semi)) kind = t2 & (semi ? t1 | 16 : t1) ? DEEP : MIX;
        if (kind == PLAIN) t2 = 0;
    }
    if (fading) need_fade(w, lp->effect, lp->evy);
    if (kind != PLAIN) lp->kind = kind;

    Paint p = {.kind = kind, .eva = lp->eva, .evb = lp->evb, .line = lp->line, .deep_line = w->deep[0] + PPU_EDGE};
    if (kind == DEEP) {
        uint32_t v = t2 & 0x20 ? DEEP_T2 : 0;
        for (int x = x0; x < x1; x++) p.deep_line[x] = v;
    } else {
        fill(p.line, x0, x1, f->pal[0] | (t2 & 0x20 ? MARK : 0));
    }
    for (int prio = 3; prio >= 0; prio--) {
        for (const uint8_t *b = lp->order[prio]; *b != 0xFF; b++) {
            int bg = *b;
            if (!(layers >> bg & 1)) continue;
            int marked = t2 >> bg & 1, first = t1 >> bg & 1, k = kind;
            if (kind == DEEP) {
                p.deep = (first ? DEEP_T1 : 0) | (marked ? DEEP_T2 : 0);
                p.pal = f->pal;
            } else {
                p.pal = fading && first ? w->fade_pal[marked] : marked ? w->mark_pal : f->pal;
                if (kind == MIX && !(lp->effect == 1 && first)) k = PLAIN;
            }
            screen_fn[lp->fn[bg]][k](f, lp->l->io[R_BGCNT + bg], plan->s, bg, lp->y, x0, x1, &p);
        }
        if ((layers & 16) && lp->o.blocks[prio]) {
            int marked = t2 >> 4 & 1, first = t1 >> 4 & 1;
            int mixes = kind == DEEP || (kind == MIX && (semi || (lp->effect == 1 && first)));
            int direct = lp->direct && !(f->sheens && (marked || (fading && first))); // a sheen has only its own colours
            if (mixes || !direct) obj_own(w, f, &lp->o, lp->y, lp->one_d);
            if (kind == DEEP) {
                p.deep = 0x100 | (first ? DEEP_T1 : 0) | (marked ? DEEP_T2 : 0);
                if (UNLIKELY(f->sheens)) obj_merge_sheen(DEEP, 0, 0, 0, w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
                else obj_merge_deep(w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
            } else {
                p.pal = (fading && first ? w->fade_pal[marked] : marked ? w->mark_pal : f->pal) + 256;
                p.deep = lp->effect == 1 && first;
                if (!mixes && direct) obj_direct(p.line, p.pal, f, &lp->o, prio, lp->y, lp->one_d);
                else if (UNLIKELY(f->sheens))
                    obj_merge_sheen(mixes ? MIX : PLAIN, fading && first, lp->evy, lp->effect == 2, w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
                else if (mixes) obj_merge_mix(w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
                else obj_merge_plain(w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
            }
        }
    }
    if (kind == DEEP) deep_finish(w, lp, p.deep_line, p.line, x0, x1);
}

// A window on this line, cut to x0 and x1.
static void cut(const PpuScreenWindow *in, int on, int y, int x0, int x1, int *a, int *b) {
    *a = *b = x1;
    if (!on || y < in->top || y >= in->bottom) return;
    *a = in->left < x0 ? x0 : in->left > x1 ? x1 : in->left;
    *b = in->right < *a ? *a : in->right > x1 ? x1 : in->right;
}

// What may be drawn on the whole line if no window ends within it. -1: one does.
static int whole_line(const Plan *plan, int windows, int y) {
    const uint16_t *io = plan->lp.l->io;
    for (int i = 0; i < 2; i++) {
        int a, b;
        cut(&plan->s->window[i], windows >> i & 1, y, 0, PPU_W, &a, &b);
        if (a == 0 && b == PPU_W) return io[R_WININ] >> i * 8 & 63;
        if (a < b) return -1;
    }
    return io[R_WINOUT] & 63;
}

static void line(PpuWork *w, Plan *plan, int y, uint16_t *out, int free) {
    LinePlan *lp = &plan->lp;
    const uint16_t *io = lp->l->io;
    uint32_t dispcnt = io[R_DISPCNT];
    lp->y = y;
    lp->layers = plan->s->layers;
    lp->o.count = lp->o.window = lp->o.clash = lp->o.drawn = 0;
    lp->o.semi_blocks = 0;
    for (int p = 0; p < 4; p++) lp->o.blocks[p] = 0;
    uint32_t any = 0;
    for (int k = 0; k < PPU_SPRITES / 32; k++) any |= lp->f->line_sprites[y][k];
    if ((dispcnt & 0x1000) && any) {
        obj_scan(lp->f, y, 0, &lp->o);
        if (lp->o.blocks[0] | lp->o.blocks[1] | lp->o.blocks[2] | lp->o.blocks[3]) lp->layers |= 16;
    }
    int windows = dispcnt >> 13 & 3, control = 63;
    if (windows && (control = whole_line(plan, windows, y)) >= 0) windows = 0;
    lp->direct = !lp->o.clash && !windows;
    // Straight into the picture where the lines before and after hide what hangs over the ends.
    int straight = free && !windows && PPU_FORMAT != PPU_FMT_RGBA5551;
    Word *q = (Word *)(void *)out;
    uint32_t before[4];
    if (straight) for (int i = 0; i < 4; i++) before[i] = q[i - 4];
    lp->line = straight ? out : w->line[0] + 8;
    lp->kind = PLAIN;
    if (!windows) {
        part(w, plan, (uint32_t)control, 0, PPU_W);
    } else {
        int a, b, spans[2][2];
        cut(&plan->s->window[0], windows & 1, y, 0, PPU_W, &a, &b);
        if (a < b) part(w, plan, io[R_WININ] & 63, a, b);
        spans[0][0] = 0, spans[0][1] = a, spans[1][0] = b, spans[1][1] = PPU_W;
        for (int i = 0; i < 2; i++) {
            int c, d, x0 = spans[i][0], x1 = spans[i][1];
            cut(&plan->s->window[1], windows >> 1, y, x0, x1, &c, &d);
            part(w, plan, io[R_WINOUT] & 63, x0, c);
            part(w, plan, io[R_WININ] >> 8 & 63, c, d);
            part(w, plan, io[R_WINOUT] & 63, d, x1);
        }
    }

    // Leave the sprite line empty for the next line.
    Blocks used = !lp->o.drawn ? 0 : lp->o.blocks[0] | lp->o.blocks[1] | lp->o.blocks[2] | lp->o.blocks[3];
    while (used) {
        int b = FIRST_BLOCK(used);
        used &= used - 1;
        Word *z = (Word *)(void *)(w->obj + 8 + b * 8);
        z[0] = z[1] = z[2] = z[3] = 0;
    }
    const Word *s = (const Word *)(const void *)lp->line;
    if (straight) for (int i = 0; i < 4; i++) q[i - 4] = before[i];
    if ((lp->kind == MIX && (!MARKS_STAY || plan->s->compared)) || PPU_FORMAT == PPU_FMT_RGBA5551) { // marker bits
        for (int i = 0; i < PPU_W / 2; i += 4) {
            uint32_t a = s[i], b = s[i + 1], c = s[i + 2], d = s[i + 3];
            q[i] = FINAL(a), q[i + 1] = FINAL(b), q[i + 2] = FINAL(c), q[i + 3] = FINAL(d);
        }
    } else if (!straight) {
        copy_words(q, w->line[0] + 8, PPU_W / 2);
    }
}

void ppu_screen_draw(const PpuWideScene *in, const PpuScreen *s, uint16_t *out, size_t stride) {
    static PpuLine registers; // only io is used
    PpuFrame *f = &sFrame;
    Plan plan;
    LinePlan *lp = &plan.lp;
    const uint16_t *io = in->io;
    int n[4] = {0, 0, 0, 0};
    if (io[R_DISPCNT] & 0x80) { // forced blank
        for (int y = 0; y < PPU_H; y++) fill(out + (size_t)y * stride, 0, PPU_W, WHITE);
        return;
    }
    f->vram = in->vram;
    f->fix = 0;
    f->sheens = NULL;
    f->scene = in;
    for (int i = 0; i < 512; i++) f->pal[i] = (uint16_t)encode(in->pal[i]);
    take_sprites(f, in);
    screen_work_begin(&sWork, f);
    fill(sWork.far_line + 8, 0, PPU_W, f->pal[0]); // what deep_finish shows behind all layers

    memcpy(registers.io, io, sizeof registers.io);
    plan.s = s;
    lp->f = f;
    lp->l = &registers;
    for (int bg = 3; bg >= 0; bg--) {
        uint32_t cnt = io[R_BGCNT + bg];
        if (!(s->layers >> bg & 1)) continue;
        lp->order[cnt & 3][n[cnt & 3]++] = (uint8_t)bg;
        lp->fn[bg] = s->turned >> bg & 1 ? 2 : cnt >> 7 & 1;
    }
    for (int p = 0; p < 4; p++) lp->order[p][n[p]] = 0xFF;
    lp->bldcnt = io[R_BLDCNT];
    lp->effect = lp->bldcnt >> 6 & 3;
    lp->eva = io[R_BLDALPHA] & 31;
    lp->evb = io[R_BLDALPHA] >> 8 & 31;
    lp->evy = io[R_BLDY] & 31;
    if (lp->eva > 16) lp->eva = 16;
    if (lp->evb > 16) lp->evb = 16;
    if (lp->evy > 16) lp->evy = 16;
    lp->one_d = io[R_DISPCNT] >> 6 & 1;
    sPairSets = sPairTables = 0;
    for (int bg = 2; bg < 4; bg++)
        if (s->layers & s->turned & 1u << bg && !(io[R_BGCNT + bg] & 0x2000)) look_at_turned(&sTurned[bg - 2], f, io[R_BGCNT + bg], &s->turn[bg - 2]);
    for (int y = 0; y < PPU_H; y++) line(&sWork, &plan, y, out + (size_t)y * stride, STRAIGHT(y, 0, PPU_H, stride));
}

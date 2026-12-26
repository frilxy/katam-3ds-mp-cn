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
}

// --- backgrounds ------------------------------------------------------------

typedef struct {
    LinePlan lp;
    const PpuScreen *s;
} Plan;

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
    for (x += col * 8; e < stop; e++, x += 8) {
        if (*e == PPU_SCREEN_NO_TILE) continue;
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

INLINE void fill_bg(int kind, const PpuScreenFill *in, int shift, int y, int x0, int x1, const Paint *p) {
    int row = y - in->y, x = in->x + shift, from = x0, to = x1;
    if (in->round_y) row &= in->h - 1;
    if ((unsigned)row >= (unsigned)in->h) return;
    int inside = (unsigned)(row - in->hole_y) < (unsigned)in->hole_h, a = x + in->hole_x, b = a + in->hole_w;
    if (inside && in->round_x) return; // the tiles go round, too
    const uint8_t *px = in->px + row * in->w;
    Spot at = spot(kind, p, 0);
    if (!in->round_x) {
        if (from < x) from = x;
        if (to > x + in->w) to = x + in->w;
    }
    for (int part = 0; part < 2; part++) {
        int c = part ? (inside && b > from ? b : from) : from, end = !part ? (inside ? (a < to ? a : to) : to) : to;
        if (part && !inside) break;
        if (in->round_x) {
            for (; c < end; c++) {
                uint32_t i = px[(c - x) & (in->w - 1)];
                if (i) put(kind, p, at, c, p->pal, i * 2, p->deep);
            }
        } else {
            for (const uint8_t *q = px + (c - x); c < end; c++) {
                uint32_t i = *q++;
                if (i) put(kind, p, at, c, p->pal, i * 2, p->deep);
            }
        }
    }
}

INLINE void turned_bg(int kind, const PpuFrame *f, uint32_t cnt, const PpuScreenTurned *in, int y, int x0, int x1,
                      const Paint *p) {
    const uint8_t *chars = f->vram + (cnt >> 2 & 3) * 0x4000, *map = f->vram + (cnt >> 8 & 31) * 0x800;
    uint32_t shift = 4 + (cnt >> 14), mask = (128u << (cnt >> 14)) - 1, outside = cnt & 0x2000 ? 0 : ~mask;
    int32_t pa = in->pa, pc = in->pc, cx = in->x + in->pb * y + pa * x0, cy = in->y + in->pd * y + pc * x0;
    Spot at = spot(kind, p, 0);
    if (!pc) { // only enlarged, as the maps are: one row of the background for the whole line
        uint32_t ty = (uint32_t)(cy >> 8);
        if (ty & outside) return;
        ty &= mask;
        const uint8_t *cells = map + (ty >> 3 << shift), *row = chars + (ty & 7) * 8;
        for (int x = x0; x < x1; x++, cx += pa) {
            uint32_t tx = (uint32_t)(cx >> 8);
            if (tx & outside) continue;
            tx &= mask;
            uint32_t i = row[cells[tx >> 3] * 64u + (tx & 7)];
            if (i) put(kind, p, at, x, p->pal, i * 2, p->deep);
        }
        return;
    }
    for (int x = x0; x < x1; x++, cx += pa, cy += pc) {
        uint32_t tx = (uint32_t)(cx >> 8), ty = (uint32_t)(cy >> 8);
        if ((tx | ty) & outside) continue;
        tx &= mask;
        ty &= mask;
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
#define TURNED(kind) turned_bg(kind, f, cnt, &s->turn[bg - 2], y, x0, x1, p)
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
            if (mixes || !lp->direct) obj_own(w, f, &lp->o, lp->y, lp->one_d);
            if (kind == DEEP) {
                p.deep = 0x100 | (first ? DEEP_T1 : 0) | (marked ? DEEP_T2 : 0);
                obj_merge_deep(w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
            } else {
                p.pal = (fading && first ? w->fade_pal[marked] : marked ? w->mark_pal : f->pal) + 256;
                p.deep = lp->effect == 1 && first;
                if (!mixes && lp->direct) obj_direct(p.line, p.pal, f, &lp->o, prio, lp->y, lp->one_d);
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

static void line(PpuWork *w, Plan *plan, int y, uint16_t *out, int last) {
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
    int windows = dispcnt >> 13 & 3;
    lp->direct = !lp->o.clash && !windows;
    // Straight into the picture where the lines before and after hide what hangs over the ends.
    int straight = y > 0 && !last && !windows && PPU_FORMAT != PPU_FMT_RGBA5551;
    Word *q = (Word *)(void *)out;
    uint32_t before[4];
    if (straight) for (int i = 0; i < 4; i++) before[i] = q[i - 4];
    lp->line = straight ? out : w->line[0] + 8;
    lp->kind = PLAIN;
    if (!windows) {
        part(w, plan, 63, 0, PPU_W);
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
    if (lp->kind == MIX || PPU_FORMAT == PPU_FMT_RGBA5551) { // marker bits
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
    for (int y = 0; y < PPU_H; y++) line(&sWork, &plan, y, out + (size_t)y * stride, y == PPU_H - 1 || stride != PPU_W);
}

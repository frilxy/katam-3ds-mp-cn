// See ppu_fast.h.
//
// A line is painted from back to front into a scratch line that stays in the L1 cache, so
// there is no per-pixel search for the visible layer. Three painters share the tile code:
//
//   PLAIN  writes colours. Also used for fades: a faded layer just has a faded palette.
//   MIX    PLAIN, plus layers that mix with what is already there. The marker bit of a
//          painted pixel says "second target". Right as long as no second target can
//          itself be mixed or faded.
//   DEEP   keeps the two topmost pixels with their layer flags and mixes at the end. Always
//          right, slowest, and only used when MIX is not enough.
//
// Windows cut the line into at most five pieces with one layer mask each. Where the object
// window matters, the piece is painted twice and picked per pixel.
//
// ppu_wide.c includes this file with PPU_WIDE set: a larger picture, its own backgrounds and
// sprite list, no windows. Everything else is the same code.
#include "ppu_fast.h"

#include <string.h>

#define INLINE static inline __attribute__((always_inline))
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

// Keeps a mask in a register. ARM can then shift and mask in one instruction, but gcc prefers
// two with a constant.
#ifdef __arm__
#define IN_REGISTER(v) __asm__("" : "+r"(v))
#else
#define IN_REGISTER(v) (void)0
#endif

typedef uint32_t __attribute__((may_alias)) Word;
typedef uint16_t __attribute__((may_alias)) Half;

enum { R_DISPCNT = 0, R_BGCNT = 4, R_HOFS = 8, R_VOFS = 9, R_PA = 16, R_PC = 18,
       R_WINH = 32, R_WINV = 34, R_WININ = 36, R_WINOUT = 37, R_MOSAIC = 38,
       R_BLDCNT = 40, R_BLDALPHA = 41, R_BLDY = 42 };

enum { PLAIN, MIX, DEEP };

// A set of 8-pixel blocks of a line, and the lowest one in it.
#ifdef PPU_WIDE
typedef uint64_t Blocks;
#define FIRST_BLOCK(b) __builtin_ctzll(b)
#define OBJ_TILES(f, s) ((s)->tiles)
#define OBJ_TILE_COUNT(s) ((s)->tile_count)
#else
typedef uint32_t Blocks;
#define FIRST_BLOCK(b) __builtin_ctz(b)
#define OBJ_TILES(f, s) ((f)->vram + 0x10000)
#define OBJ_TILE_COUNT(s) 0x400u
#endif
_Static_assert(PPU_W / 8 < sizeof(Blocks) * 8, "a line has more blocks than Blocks has bits");

// Sprite line pixel: palette index in bits 0-7, then:
#define OBJ_PRIO_SHIFT 8
#define OBJ_SEMI 0x0400u
#define OBJ_SOLID 0x8000u
// Deep pixel: palette index in bits 0-8, then:
#define DEEP_T1 0x0200u
#define DEEP_T2 0x0400u
#define DEEP_SEMI 0x0800u

#if PPU_FORMAT != PPU_FMT_BGR555
#define MARK 0x0001u
#define SPREAD 0x07C0F83Eu       // B at bit 1, R at 11, G at 22 of c | c << 16
#if PPU_FORMAT == PPU_FMT_RGBA5551
#define WHITE 0xFFFFu
#define FINAL(w) ((w) | 0x00010001u)
#else
#define WHITE 0xFFFEu
#define FINAL(w) ((w) & 0xFFFEFFFEu)
#endif
// Whether the finished picture may still have marker bits: nobody looks at the spare bit of these colours.
#define MARKS_STAY (PPU_FORMAT == PPU_FMT_RGBX5551)
INLINE uint32_t encode(uint32_t c) {
    return (c & 0x1F) << 11 | (c & 0x3E0) << 1 | (c & 0x7C00) >> 9;
}
INLINE uint32_t pack5(uint32_t r, uint32_t g, uint32_t b) { return r << 11 | g << 6 | b << 1; }
#define HALVES 0xF7BCu           // all but the lowest bit of each channel
#define CH_R(c) ((c) >> 11 & 31)
#define CH_G(c) ((c) >> 6 & 31)
#define CH_B(c) ((c) >> 1 & 31)
#define SPREAD_LSB (1u << 1 | 1u << 11 | 1u << 22)
#else
#define MARK 0x8000u
#define MARKS_STAY 0
#define SPREAD 0x03E07C1Fu       // R at bit 0, B at 10, G at 21
#define WHITE 0x7FFFu
#define FINAL(w) ((w) & 0x7FFF7FFFu)
INLINE uint32_t encode(uint32_t c) { return c & 0x7FFF; }
INLINE uint32_t pack5(uint32_t r, uint32_t g, uint32_t b) { return r | g << 5 | b << 10; }
#define HALVES 0x7BDEu           // all but the lowest bit of each channel
#define CH_R(c) ((c) & 31)
#define CH_G(c) ((c) >> 5 & 31)
#define CH_B(c) ((c) >> 10 & 31)
#define SPREAD_LSB (1u << 0 | 1u << 10 | 1u << 21)
#endif

// min(31, (a * eva + b * evb) / 16) on all three channels at once. Marker bits are ignored
// and come out clear.
INLINE uint32_t mix(uint32_t a, uint32_t b, uint32_t eva, uint32_t evb) {
    a = (a | a << 16) & SPREAD;
    b = (b | b << 16) & SPREAD;
    uint32_t s = (a * eva + b * evb) >> 4;
    uint32_t over = s & SPREAD_LSB << 5;
    s = (s | (over - (over >> 5))) & SPREAD;
    return (s | s >> 16) & 0xFFFF;
}

static uint32_t fade(uint32_t c, uint32_t evy, int up) {
    uint32_t r = CH_R(c), g = CH_G(c), b = CH_B(c);
    if (up) {
        r += (31 - r) * evy >> 4;
        g += (31 - g) * evy >> 4;
        b += (31 - b) * evy >> 4;
    } else {
        r -= r * evy >> 4;
        g -= g * evy >> 4;
        b -= b * evy >> 4;
    }
    return pack5(r, g, b);
}

// --- once per picture -----------------------------------------------------

static const uint8_t obj_w[4][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}, {8, 8, 8, 8}};
static const uint8_t obj_h[4][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}, {8, 8, 8, 8}};

static void add_lines(PpuFrame *f, int i, int y0, int y1) {
    if (y0 < 0) y0 = 0;
    if (y1 > PPU_H) y1 = PPU_H;
    for (int y = y0; y < y1; y++) f->line_sprites[y][i >> 5] |= 1u << (i & 31);
}

// sprites: how many of f->sprite are filled in. middle: of each of them, x and y one after the other, step half-words from
// one to the next; or NULL, then it is that of the sprite's box.
static __attribute__((noinline)) void take_sheens(PpuFrame *f, const PpuSheens *in, int sprites, const int16_t *middle, size_t step) {
    f->sheens = in;
    memset(f->sheen_set, 0xFF, sizeof f->sheen_set);
    for (int k = 0; k < in->sets; k++) {
        f->sheen_set[in->bank[k]] = (uint8_t)k;
        for (int r = 0; r < in->rows[k]; r++)
            for (int i = 0; i < 16; i++) f->sheen_pal[k][r * 16 + i] = (uint16_t)encode(in->pal[k][r][i]);
    }
    for (int i = 0; i < sprites; i++) {
        PpuSprite *s = &f->sprite[i];
        uint32_t set = f->sheen_set[s->attr >> 4 & 15];
        s->sheen = 0;
        if (set == 0xFF || s->is256) continue;
        for (int k = 0; k < in->count; k++) {
            const PpuSheen *g = &in->sheen[k];
            if (g->set != set || (g->tiles && (uint32_t)(s->tile - g->tile) >= g->tiles)) continue;
            int x = middle ? middle[(size_t)i * step] : s->x + s->box_w / 2, y = middle ? middle[(size_t)i * step + 1] : s->y + s->box_h / 2;
            int far = x - g->x > PPU_SHEEN_NEAR || g->x - x > PPU_SHEEN_NEAR || y - g->y > PPU_SHEEN_NEAR || g->y - y > PPU_SHEEN_NEAR;
            s->sheen = (uint8_t)(k + 1);
            s->sheen_x = (int16_t)(far ? x : g->x);
            s->sheen_y = (int16_t)(far ? y : g->y);
            break;
        }
    }
}

#ifndef PPU_WIDE
void ppu_begin_sheens(PpuFrame *f, const PpuSheens *sheens) { take_sheens(f, sheens, PPU_SPRITES, NULL, 0); }

void ppu_begin(PpuFrame *f, const void *vram, const uint16_t *pal, const uint16_t *oam, uint32_t fix) {
    f->vram = vram;
    f->fix = fix;
    f->sheens = NULL;
    for (int i = 0; i < 512; i++) f->pal[i] = (uint16_t)encode(pal[i]);
    memset(f->line_sprites, 0, sizeof f->line_sprites);

    for (int i = 0; i < 128; i++) {
        PpuSprite *s = &f->sprite[i];
        s->sheen = 0;
        uint32_t a0 = oam[i * 4], a1 = oam[i * 4 + 1], a2 = oam[i * 4 + 2];
        uint32_t mode = a0 >> 10 & 3, shape = a0 >> 14, size = a1 >> 14;
        int affine = a0 >> 8 & 1, twice = a0 >> 9 & 1;
        if ((!affine && twice) || mode == 3) continue; // hidden

        int y = a0 & 0xFF, x = a1 & 0x1FF;
        s->x = (int16_t)(x >= PPU_W ? x - 512 : x);
        s->y = (int16_t)(y >= PPU_H ? y - 256 : y);
        s->w = obj_w[shape][size];
        s->h = obj_h[shape][size];
        s->box_w = (uint8_t)(s->w << (affine & twice));
        s->box_h = (uint8_t)(s->h << (affine & twice));
        if (s->x + s->box_w <= 0) continue;
        s->tile = a2 & 0x3FF;
        s->mode = (uint8_t)mode;
        s->affine = (uint8_t)affine;
        s->is256 = a0 >> 13 & 1;
        s->flip = affine ? 0 : a1 >> 12 & 3;
        s->attr = (uint16_t)(OBJ_SOLID | (a2 >> 10 & 3) << OBJ_PRIO_SHIFT | (mode == 1 ? OBJ_SEMI : 0) |
                             (s->is256 ? 0 : (a2 >> 12) << 4));
        if (affine) {
            const uint16_t *m = oam + (a1 >> 9 & 31) * 16;
            s->pa = (int16_t)m[3];
            s->pb = (int16_t)m[7];
            s->pc = (int16_t)m[11];
            s->pd = (int16_t)m[15];
        }
        add_lines(f, i, s->y, s->y + s->box_h);
        if ((fix & PPU_FIX_OBJ_Y_WRAP) && s->y + s->box_h > 256) add_lines(f, i, 0, s->y + s->box_h - 256);
    }
}
#endif

void ppu_work_begin(PpuWork *w, const PpuFrame *f) {
    for (int i = 0; i < 512; i++) w->mark_pal[i] = (uint16_t)(f->pal[i] | MARK);
    w->fade_key = ~0u;
    memset(w->obj, 0, sizeof w->obj);
    memset(w->obj_window, 0, sizeof w->obj_window);
    w->pal_owner = f;
}

// Palettes for one fade strength, [0] unmarked and [1] marked. Rebuilt when the strength changes.
static void need_fade(PpuWork *w, uint32_t effect, uint32_t evy) {
    uint32_t key = effect << 8 | evy;
    if (w->fade_key == key) return;
    w->fade_key = key;
    for (int i = 0; i < 512; i++) {
        uint32_t c = fade(w->pal_owner->pal[i], evy, effect == 2);
        w->fade_pal[0][i] = (uint16_t)c;
        w->fade_pal[1][i] = (uint16_t)(c | MARK);
    }
}

// --- painting one pixel ---------------------------------------------------

typedef struct {
    int kind;            // PLAIN, MIX or DEEP
    const uint16_t *pal; // colours of this layer, for the drawing kinds
    uint32_t deep;       // flags of this layer, for DEEP
    uint32_t eva, evb;
    uint16_t *line;
    uint32_t *deep_line;
} Paint;

// Where the leftmost pixel of a tile goes, looked up once per tile.
typedef struct { uint16_t *line; uint32_t *deep; } Spot;

INLINE Spot spot(int kind, const Paint *p, int x) {
    return (Spot){kind == DEEP ? NULL : p->line + x, kind == DEEP ? p->deep_line + x : NULL};
}

// p2: palette index times two, which saves the ARM an instruction. Never a transparent one.
INLINE void put(int kind, const Paint *p, Spot at, int i, const uint16_t *pal, uint32_t p2, uint32_t deep) {
    if (kind == DEEP) {
        at.deep[i] = at.deep[i] << 16 | (p2 >> 1) | deep;
        return;
    }
    uint32_t c = *(const Half *)(const void *)((const uint8_t *)pal + p2);
    if (kind == MIX) {
        uint32_t d = at.line[i];
        if (d & MARK) c = mix(c, d, p->eva, p->evb);
    }
    at.line[i] = (uint16_t)c;
}

// Eight 4-bit pixels, leftmost in the low bits.
INLINE void row4(int kind, const Paint *p, Spot at, uint32_t w, const uint16_t *pal, uint32_t deep) {
    uint32_t m = 0x1E;
    IN_REGISTER(m);
#define PX(i, v) { uint32_t q = (v) & m; if (q) put(kind, p, at, i, pal, q, deep); }
    PX(0, w << 1) PX(1, w >> 3) PX(2, w >> 7) PX(3, w >> 11)
    PX(4, w >> 15) PX(5, w >> 19) PX(6, w >> 23) PX(7, w >> 27)
#undef PX
}

// Four 8-bit pixels.
INLINE void row8(int kind, const Paint *p, Spot at, int i, uint32_t w, const uint16_t *pal, uint32_t deep) {
    uint32_t m = 0x1FE;
    IN_REGISTER(m);
#define PX(k, v) { uint32_t q = (v) & m; if (q) put(kind, p, at, i + k, pal, q, deep); }
    PX(0, w << 1) PX(1, w >> 7) PX(2, w >> 15) PX(3, w >> 23)
#undef PX
}

// --- text backgrounds -----------------------------------------------------

INLINE uint32_t flip4(uint32_t w) {
    w = __builtin_bswap32(w);
    return (w >> 4 & 0x0F0F0F0F) | (w & 0x0F0F0F0F) << 4;
}

// What stays the same along one line of one text background.
typedef struct {
    const uint8_t *chars;
    uint32_t row;   // byte offset of the line inside a tile
    uint32_t limit; // first tile offset past the end of VRAM
} TextLine;

// One tile. mask: which of its bits may be drawn, for tiles that hang over an edge.
INLINE void text_tile(int kind, int is256, const Paint *p, const TextLine *t, int x, uint32_t e, uint64_t mask) {
    if (!is256) {
        uint32_t off = (e & 0x3FF) * 32 + t->row;
        if (e & 0x800) off ^= 7 * 4;
        uint32_t w = *(const Word *)(const void *)(t->chars + off);
        if (!w) return;
        if (e & 0x400) w = flip4(w);
        w &= (uint32_t)mask;
        const uint16_t *pal = p->pal + (e >> 12) * 16;
        uint32_t deep = p->deep | (e >> 12) << 4;
        row4(kind, p, spot(kind, p, x), w, pal, deep);
    } else {
        uint32_t off = (e & 0x3FF) * 64 + t->row;
        if (UNLIKELY(off >= t->limit)) return;
        if (e & 0x800) off ^= 7 * 8;
        const Word *r = (const Word *)(const void *)(t->chars + off);
        uint32_t a = r[0], b = r[1];
        if (!(a | b)) return;
        if (e & 0x400) {
            uint32_t s = __builtin_bswap32(a);
            a = __builtin_bswap32(b);
            b = s;
        }
        a &= (uint32_t)mask;
        b &= (uint32_t)(mask >> 32);
        row8(kind, p, spot(kind, p, x), 0, a, p->pal, p->deep);
        row8(kind, p, spot(kind, p, x), 4, b, p->pal, p->deep);
    }
}

#ifndef PPU_WIDE
INLINE void text_bg(int kind, int is256, const PpuFrame *f, const PpuLine *l, int bg, int y,
                    int x0, int x1, const Paint *p) {
    uint32_t cnt = l->io[R_BGCNT + bg];
    uint32_t hofs = l->io[R_HOFS + bg * 2], vofs = l->io[R_VOFS + bg * 2];
    int wide = cnt >> 14 & 1, tall = cnt >> 15 & 1;
    uint32_t bits = is256 ? 8 : 4; // per pixel, and also bytes per tile row
    uint32_t sy = (uint32_t)y;
    if (cnt & 0x40) sy -= sy % ((l->io[R_MOSAIC] >> 4 & 15) + 1);
    sy += vofs;

    TextLine t;
    uint32_t chars = (cnt >> 2 & 3) * 0x4000;
    t.chars = f->vram + chars;
    t.row = (sy & 7) * bits;
    t.limit = PPU_VRAM_SIZE - chars;

    const uint8_t *map = f->vram + (cnt >> 8 & 31) * 0x800 + (sy >> 3 & 31) * 64;
    if (tall && (sy & 256)) map += wide ? 0x1000 : 0x800;
    const Half *half[2]; // map row under the even and the odd 256 pixels
    half[0] = (const Half *)(const void *)map;
    half[1] = (const Half *)(const void *)(map + (wide ? 0x800 : 0));

    uint32_t sx = (uint32_t)x0 + hofs, col = sx >> 3;
    int x = x0 - (int)(sx & 7);       // where the first tile starts
    int n = (x1 - x + 7) >> 3;        // tiles touched
    uint64_t first = ~0ull << (sx & 7) * bits;
    uint32_t over = (uint32_t)(x + n * 8 - x1);
    uint64_t last = is256 ? ~0ull >> over * 8 : ~0u >> over * 4;

#define ENTRY() (half[col >> 5 & 1][col & 31])
    text_tile(kind, is256, p, &t, x, ENTRY(), n == 1 ? first & last : first);
    if (n == 1) return;
    x += 8;
    col++;
    n -= 2;
    while (n > 0) { // whole tiles, up to the map's edge at a time
        const Half *m = &ENTRY();
        int run = 32 - (int)(col & 31);
        if (run > n) run = n;
        n -= run;
        col += (uint32_t)run;
        do {
            text_tile(kind, is256, p, &t, x, *m++, ~0ull);
            x += 8;
        } while (--run);
    }
    text_tile(kind, is256, p, &t, x, ENTRY(), last);
#undef ENTRY
}

// --- affine backgrounds ---------------------------------------------------

INLINE void affine_bg(int kind, const PpuFrame *f, const PpuLine *l, int bg, int x0, int x1,
                      const Paint *p) {
    uint32_t cnt = l->io[R_BGCNT + bg];
    const uint8_t *chars = f->vram + (cnt >> 2 & 3) * 0x4000;
    const uint8_t *map = f->vram + (cnt >> 8 & 31) * 0x800;
    uint32_t shift = 4 + (cnt >> 14);         // tiles per row, as a power of two
    uint32_t mask = (128u << (cnt >> 14)) - 1;
    uint32_t outside = cnt & 0x2000 ? 0 : ~mask;
    int slot = bg - 2;
    int32_t pa = (int16_t)l->io[R_PA + slot * 8], pc = (int16_t)l->io[R_PC + slot * 8];
    int32_t cx = l->ax[slot] + pa * x0, cy = l->ay[slot] + pc * x0;
    const uint16_t *pal = p->pal;
    uint32_t deep = p->deep;
    Spot at = spot(kind, p, 0);

    for (int x = x0; x < x1; x++, cx += pa, cy += pc) {
        uint32_t tx = (uint32_t)(cx >> 8), ty = (uint32_t)(cy >> 8);
        if ((tx | ty) & outside) continue;
        tx &= mask;
        ty &= mask;
        uint32_t tile = map[(ty >> 3 << shift) + (tx >> 3)];
        uint32_t i = chars[tile * 64 + (ty & 7) * 8 + (tx & 7)];
        if (i) put(kind, p, at, x, pal, i * 2, deep);
    }
}

// One function for each loop, so that every loop gets the registers to itself.
#define BG_FN(name, kind, call) \
    static __attribute__((noinline)) void name(const PpuFrame *f, const PpuLine *l, int bg, int y, \
                                               int x0, int x1, const Paint *p) { \
        (void)y; call; }
BG_FN(text4_plain, PLAIN, text_bg(PLAIN, 0, f, l, bg, y, x0, x1, p))
BG_FN(text4_mix, MIX, text_bg(MIX, 0, f, l, bg, y, x0, x1, p))
BG_FN(text4_deep, DEEP, text_bg(DEEP, 0, f, l, bg, y, x0, x1, p))
BG_FN(text8_plain, PLAIN, text_bg(PLAIN, 1, f, l, bg, y, x0, x1, p))
BG_FN(text8_mix, MIX, text_bg(MIX, 1, f, l, bg, y, x0, x1, p))
BG_FN(text8_deep, DEEP, text_bg(DEEP, 1, f, l, bg, y, x0, x1, p))
BG_FN(affine_plain, PLAIN, affine_bg(PLAIN, f, l, bg, x0, x1, p))
BG_FN(affine_mix, MIX, affine_bg(MIX, f, l, bg, x0, x1, p))
BG_FN(affine_deep, DEEP, affine_bg(DEEP, f, l, bg, x0, x1, p))

typedef void BgFn(const PpuFrame *, const PpuLine *, int, int, int, int, const Paint *);
static BgFn *const bg_fn[3][3] = { // [text 4 bit, text 8 bit, affine][kind]
    {text4_plain, text4_mix, text4_deep},
    {text8_plain, text8_mix, text8_deep},
    {affine_plain, affine_mix, affine_deep},
};
#else
#include "ppu_wide_bg.h"
#endif

// --- sprites --------------------------------------------------------------
//
// Where sprites overlap, the lowest OAM number wins whatever its priority, and only then does
// the winner's priority count against the backgrounds. So in general they go into a line of
// their own first (OWN) and are merged into the picture afterwards. If no sprite has to hide
// another one of better priority, painting them by priority gives the same picture, and they
// go straight into it (DIRECT).

enum { OWN, SHAPE, DIRECT }; // SHAPE: the object window, which has no colours

typedef struct {
    uint8_t order[PPU_SPRITES]; // sprites on this line, back to front
    int count, window;    // window: some of them are for the object window
    Blocks blocks[4];     // 8-pixel blocks that may hold pixels of each priority
    Blocks semi_blocks;   // blocks that may hold semi-transparent pixels
    int clash;            // DIRECT would be wrong
    int drawn;            // the sprites' own line has been filled
} ObjLine;

INLINE Blocks blocks_of(int x0, int x1) { // blocks touched by pixels x0 to x1 - 1, on screen
    if (x0 < 0) x0 = 0;
    if (x1 > PPU_W) x1 = PPU_W;
    if (x0 >= x1) return 0;
    return ((Blocks)2 << ((x1 - 1) >> 3)) - ((Blocks)1 << (x0 >> 3));
}

INLINE void obj_px(int to, void *at, int i, uint32_t index, uint32_t attr) {
    if (to == SHAPE) ((uint8_t *)at)[i] = 1;
    else ((uint16_t *)at)[i] = (uint16_t)(attr | index);
}

INLINE void obj_plain(int to, void *line, const uint16_t *pal, const PpuFrame *f, const PpuSprite *s, int row, int one_d) {
    const uint8_t *vram = OBJ_TILES(f, s);
    uint32_t count = OBJ_TILE_COUNT(s);
    int ty = s->flip & 2 ? s->h - 1 - row : row;
    uint32_t wide = s->is256;
    uint32_t tile = s->tile + (uint32_t)(ty >> 3) * (one_d ? (uint32_t)(s->w >> 3) << wide : 32);
    uint32_t wrap = f->fix & PPU_FIX_OBJ_TILE_WRAP ? 0x3FF : ~0u;
    int n = s->w >> 3, x = s->x, step = 1 << wide;
    uint32_t attr = s->attr;
    if (to == DIRECT) pal += attr & 0xF0;
    if (s->flip & 1) {
        tile += (uint32_t)(n - 1) << wide;
        step = -step;
    }
    // Lines have room for one tile past each edge, so only whole tiles need to be skipped.
    for (; n > 0; n--, x += 8, tile += (uint32_t)step) {
        if (x <= -8) continue;
        if (x >= PPU_W) break;
        uint32_t t = tile & wrap;
        if (wide) t &= ~1u;
        if (t + wide >= count) continue;
        Spot colours = {to == DIRECT ? (uint16_t *)line + x : NULL, NULL};
        void *at = to == SHAPE ? (void *)((uint8_t *)line + x) : (void *)((uint16_t *)line + x);
        const Word *r = (const Word *)(const void *)(vram + t * 32 + (uint32_t)(ty & 7) * (wide ? 8 : 4));
        if (!wide) {
            uint32_t v = r[0];
            if (!v) continue;
            if (s->flip & 1) v = flip4(v);
            if (to == DIRECT) {
                row4(PLAIN, NULL, colours, v, pal, 0);
                continue;
            }
            uint32_t m = 15;
            IN_REGISTER(m);
#define PX(i, e) { uint32_t q = (e) & m; if (q) obj_px(to, at, i, q, attr); }
            PX(0, v) PX(1, v >> 4) PX(2, v >> 8) PX(3, v >> 12)
            PX(4, v >> 16) PX(5, v >> 20) PX(6, v >> 24) PX(7, v >> 28)
#undef PX
        } else {
            uint32_t a = r[0], b = r[1];
            if (!(a | b)) continue;
            if (s->flip & 1) {
                uint32_t c = __builtin_bswap32(a);
                a = __builtin_bswap32(b);
                b = c;
            }
            if (to == DIRECT) {
                row8(PLAIN, NULL, colours, 0, a, pal, 0);
                row8(PLAIN, NULL, colours, 4, b, pal, 0);
                continue;
            }
#define PX(i, e) { uint32_t q = (e) & 255; if (q) obj_px(to, at, i, q, attr); }
            PX(0, a) PX(1, a >> 8) PX(2, a >> 16) PX(3, a >> 24)
            PX(4, b) PX(5, b >> 8) PX(6, b >> 16) PX(7, b >> 24)
#undef PX
        }
    }
}

INLINE void obj_affine(int to, void *line, const uint16_t *pal, const PpuFrame *f, const PpuSprite *s, int row, int one_d) {
    const uint8_t *vram = OBJ_TILES(f, s);
    uint32_t count = OBJ_TILE_COUNT(s);
    uint32_t wide = s->is256, attr = s->attr, tile = s->tile;
    uint32_t w8 = (uint32_t)s->w << 8, h8 = (uint32_t)s->h << 8;
    uint32_t wrap = f->fix & PPU_FIX_OBJ_TILE_WRAP ? 0x3FF : ~0u;
    uint32_t pitch = one_d ? (uint32_t)s->w >> 3 << wide : 32;
    int x = s->x, end = x + s->box_w;
    int dx = -(s->box_w / 2), dy = row - s->box_h / 2;
    if (x < 0) dx -= x, x = 0;
    if (end > PPU_W) end = PPU_W;
    int32_t pa = s->pa, pc = s->pc;
    // Texture position, 8 fraction bits. As unsigned numbers, one compare checks both ends.
    uint32_t u = (uint32_t)(pa * dx + s->pb * dy) + w8 / 2;
    uint32_t v = (uint32_t)(pc * dx + s->pd * dy) + h8 / 2;
    if (to == DIRECT) pal += attr & 0xF0;
    while (x < end && (u >= w8 || v >= h8)) x++, u += (uint32_t)pa, v += (uint32_t)pc;
    // The sprite is convex: once the line has left it, it does not come back.
    for (; x < end && u < w8 && v < h8; x++, u += (uint32_t)pa, v += (uint32_t)pc) {
        uint32_t t = (tile + (v >> 11) * pitch + (u >> 11 << wide)) & wrap;
        uint32_t i;
        if (wide) t &= ~1u;
        if (t + wide >= count) continue;
        const uint8_t *in = vram + t * 32;
        if (wide) {
            i = in[(v >> 8 & 7) * 8 + (u >> 8 & 7)];
        } else {
            i = in[(v >> 8 & 7) * 4 + (u >> 9 & 3)];
            i = u & 0x100 ? i >> 4 : i & 15;
        }
        if (!i) continue;
        if (to == DIRECT) ((uint16_t *)line)[x] = pal[i];
        else obj_px(to, line, x, i, attr);
    }
}

// One sprite. line: element for x = 0. pal: object colours, for DIRECT.
// A sprite with a sheen. The row goes along: into the line of the sprites in bits 11 to 14.
#define ROW_SHIFT 11
#define DEEP_ROW_SHIFT 12
static __attribute__((noinline)) void obj_sheen(int to, uint16_t *line, const PpuFrame *f, const PpuSprite *s, int row, int one_d) {
    const uint8_t *vram = OBJ_TILES(f, s), *rows = f->sheens->sheen[s->sheen - 1].row;
    const uint32_t count = OBJ_TILE_COUNT(s), wrap = f->fix & PPU_FIX_OBJ_TILE_WRAP ? 0x3FF : ~0u, attr = s->attr;
    const uint16_t *pal = f->sheen_pal[f->sheen_set[attr >> 4 & 15]];
    const int far = s->y + row - s->sheen_y - s->sheen_x + 128;
#define PX(at, e) { uint32_t q = (e); if (q) { int u = far + (at); uint32_t r = rows[u < 0 ? 0 : u > 255 ? 255 : u]; \
        line[at] = to == DIRECT ? pal[r << 4 | q] : (uint16_t)(attr | q | r << ROW_SHIFT); } }
    if (!s->affine) {
        int ty = s->flip & 2 ? s->h - 1 - row : row, n = s->w >> 3, x = s->x;
        uint32_t tile = s->tile + (uint32_t)(ty >> 3) * (one_d ? (uint32_t)n : 32), step = 1;
        if (s->flip & 1) tile += (uint32_t)n - 1, step = ~0u;
        for (; n > 0; n--, x += 8, tile += step) {
            if (x <= -8) continue;
            if (x >= PPU_W) break;
            uint32_t t = tile & wrap, v;
            if (t >= count || !(v = *(const Word *)(const void *)(vram + t * 32 + (uint32_t)(ty & 7) * 4))) continue;
            if (s->flip & 1) v = flip4(v);
            for (int i = x; v; i++, v >>= 4) PX(i, v & 15)
        }
        return;
    }
    uint32_t w8 = (uint32_t)s->w << 8, h8 = (uint32_t)s->h << 8, pitch = one_d ? (uint32_t)s->w >> 3 : 32;
    int x = s->x, end = x + s->box_w, dx = -(s->box_w / 2), dy = row - s->box_h / 2;
    if (x < 0) dx -= x, x = 0;
    if (end > PPU_W) end = PPU_W;
    uint32_t pa = (uint32_t)s->pa, pc = (uint32_t)s->pc;
    uint32_t u = pa * (uint32_t)dx + (uint32_t)(s->pb * dy) + w8 / 2, v = pc * (uint32_t)dx + (uint32_t)(s->pd * dy) + h8 / 2;
    for (; x < end; x++, u += pa, v += pc) {
        if (u >= w8 || v >= h8) continue;
        uint32_t t = (s->tile + (v >> 11) * pitch + (u >> 11)) & wrap;
        if (t >= count) continue;
        uint32_t two = vram[t * 32 + (v >> 8 & 7) * 4 + (u >> 9 & 3)];
        PX(x, u & 0x100 ? two >> 4 : two & 15)
    }
#undef PX
}
// i: palette * 16 + colour
#define SHEEN_COLOUR(f, i, row) (f)->sheen_pal[(f)->sheen_set[(i) >> 4 & 15]][(row) << 4 | ((i) & 15)]

INLINE void obj_draw(int to, void *line, const uint16_t *pal, const PpuFrame *f, int i, int y, int one_d) {
    const PpuSprite *s = &f->sprite[i];
    int row = y - s->y;
    if (UNLIKELY(row < 0)) row += 256; // only with PPU_FIX_OBJ_Y_WRAP
    if (UNLIKELY(s->sheen) && to != SHAPE) { obj_sheen(to, line, f, s, row, one_d); return; }
    if (s->affine) obj_affine(to, line, pal, f, s, row, one_d);
    else obj_plain(to, line, pal, f, s, row, one_d);
}

// Which sprites are on this line, and where.
static void obj_scan(const PpuFrame *f, int y, int want_window, ObjLine *o) {
    for (int k = PPU_SPRITES / 32 - 1; k >= 0; k--) {
        uint32_t bits = f->line_sprites[y][k];
        while (bits) {
            int i = 31 - __builtin_clz(bits);
            bits &= ~(1u << i);
            i += k * 32;
            const PpuSprite *s = &f->sprite[i];
            if (UNLIKELY(s->mode == 2)) {
                if (!want_window) continue;
                o->window = 1;
            } else {
                Blocks blocks = blocks_of(s->x, s->x + s->box_w), better = 0;
                int prio = s->attr >> OBJ_PRIO_SHIFT & 3;
                for (int q = 0; q < prio; q++) better |= o->blocks[q];
                if (blocks & better) o->clash = 1;
                o->blocks[prio] |= blocks;
                if (s->mode == 1) o->semi_blocks |= blocks;
            }
            o->order[o->count++] = (uint8_t)i;
        }
    }
}

static __attribute__((noinline)) void obj_shapes(PpuWork *w, const PpuFrame *f, const ObjLine *o, int y, int one_d) {
    for (int n = 0; n < o->count; n++)
        if (f->sprite[o->order[n]].mode == 2) obj_draw(SHAPE, w->obj_window + 8, NULL, f, o->order[n], y, one_d);
}

static __attribute__((noinline)) void obj_own(PpuWork *w, const PpuFrame *f, ObjLine *o, int y, int one_d) {
    if (o->drawn) return;
    o->drawn = 1;
    for (int n = 0; n < o->count; n++)
        if (f->sprite[o->order[n]].mode != 2) obj_draw(OWN, w->obj + 8, NULL, f, o->order[n], y, one_d);
}

static __attribute__((noinline)) void obj_direct(uint16_t *line, const uint16_t *pal, const PpuFrame *f,
                                                 const ObjLine *o, int prio, int y, int one_d) {
    for (int n = 0; n < o->count; n++)
        if ((f->sprite[o->order[n]].attr >> OBJ_PRIO_SHIFT & 3) == prio)
            obj_draw(DIRECT, line, pal, f, o->order[n], y, one_d);
}

// Move the sprite pixels of one priority into the picture.
// sheens: some may have one. fading, evy, up: what p->pal has been through; the colours of a sheen have not.
INLINE void obj_merge(int kind, int sheens, int fading, uint32_t evy, int up, const PpuWork *w, Blocks blocks, uint32_t prio,
                      int x0, int x1, const Paint *p) {
    const uint16_t *obj = w->obj + 8, *pal = p->pal;
    uint16_t *line = p->line;
    uint32_t *deep = p->deep_line;
    uint32_t flags = p->deep;
    uint32_t want = (OBJ_SOLID | prio << OBJ_PRIO_SHIFT) >> OBJ_PRIO_SHIFT;
    const uint32_t care = (OBJ_SOLID | 3u << OBJ_PRIO_SHIFT) >> OBJ_PRIO_SHIFT;
    blocks &= blocks_of(x0, x1);
    while (blocks) {
        int b = FIRST_BLOCK(blocks);
        blocks &= blocks - 1;
        int x = b * 8, end = x + 8;
        if (x < x0) x = x0;
        if (end > x1) end = x1;
        for (; x < end; x++) {
            uint32_t e = obj[x];
            if ((e >> OBJ_PRIO_SHIFT & care) != want) continue;
            uint32_t i = e & 255;
            uint32_t row = sheens ? e >> ROW_SHIFT & 15 : 0;
            if (kind == DEEP) {
                deep[x] = deep[x] << 16 | flags | i | (e & OBJ_SEMI) << 1 | row << DEEP_ROW_SHIFT;
                continue;
            }
            uint32_t c = pal[i], own = 0;
            if (row) {
                own = SHEEN_COLOUR(w->pal_owner, i, row);
                c = (fading ? fade(own, evy, up) : own) | (c & MARK);
            }
            if (kind == PLAIN) {
                line[x] = (uint16_t)c;
            } else {
                // Only semi-transparent pixels, or all of them if sprites are a first target.
                uint32_t d = line[x];
                if ((d & MARK) && ((e & OBJ_SEMI) || flags))
                    c = mix(row ? own : w->pal_owner->pal[256 + i], d, p->eva, p->evb);
                line[x] = (uint16_t)c;
            }
        }
    }
}

static __attribute__((noinline)) void obj_merge_plain(const PpuWork *w, Blocks b, uint32_t pr, int x0, int x1, const Paint *p) {
    obj_merge(PLAIN, 0, 0, 0, 0, w, b, pr, x0, x1, p);
}
static __attribute__((noinline)) void obj_merge_mix(const PpuWork *w, Blocks b, uint32_t pr, int x0, int x1, const Paint *p) {
    obj_merge(MIX, 0, 0, 0, 0, w, b, pr, x0, x1, p);
}
static __attribute__((noinline)) void obj_merge_deep(const PpuWork *w, Blocks b, uint32_t pr, int x0, int x1, const Paint *p) {
    obj_merge(DEEP, 0, 0, 0, 0, w, b, pr, x0, x1, p);
}

static __attribute__((noinline)) void obj_merge_sheen(int kind, int fading, uint32_t evy, int up, const PpuWork *w, Blocks b,
                                                      uint32_t pr, int x0, int x1, const Paint *p) {
    if (kind == PLAIN) obj_merge(PLAIN, 1, fading, evy, up, w, b, pr, x0, x1, p);
    else if (kind == MIX) obj_merge(MIX, 1, fading, evy, up, w, b, pr, x0, x1, p);
    else obj_merge(DEEP, 1, 0, 0, 0, w, b, pr, x0, x1, p);
}

// --- one piece of a line --------------------------------------------------

typedef struct {
    const PpuFrame *f;
    const PpuLine *l;
    int y;
    uint32_t layers;           // enabled backgrounds, bit 4 = sprites with pixels here
    uint8_t order[4][5];       // backgrounds by priority, back to front, 0xFF ends the list
    uint8_t fn[4];             // first index into bg_fn
    int one_d;                 // sprite tile layout
    int direct;                // sprites may go straight into the picture
    ObjLine o;
    uint32_t bldcnt, effect, eva, evb, evy;
    int kind;                  // of the last piece
    uint16_t *line;            // where to paint if no marker bits have to be cleared, or NULL
} LinePlan;

static void fill(uint16_t *line, int x0, int x1, uint32_t c) {
    int x = x0;
    if (x < x1 && (x & 1)) line[x++] = (uint16_t)c;
    Word *q = (Word *)(void *)(line + x);
    uint32_t cc = c | c << 16;
    int n = (x1 - x) >> 1;
    for (; n >= 4; n -= 4, q += 4) q[0] = q[1] = q[2] = q[3] = cc;
    while (n-- > 0) *q++ = cc;
    if (x < x1 && (x1 & 1)) line[x1 - 1] = (uint16_t)c;
}

// The colour of a deep pixel. Index 0 is what lies behind all layers.
#define HAS_ROW(e) (sheens && (e) >> DEEP_ROW_SHIFT & 15)
#define ROW_COLOUR(e) (uint32_t)SHEEN_COLOUR(lp->f, e, (e) >> DEEP_ROW_SHIFT & 15)
#ifdef PPU_WIDE
#define COLOUR(e) (HAS_ROW(e) ? ROW_COLOUR(e) : (e) & 0x1FF ? pal[(e) & 0x1FF] : w->far_line[8 + x])
#define FADED(e) (HAS_ROW(e) ? fade(ROW_COLOUR(e), lp->evy, effect == 2) : (e) & 0x1FF ? faded[(e) & 0x1FF] : fade(w->far_line[8 + x], lp->evy, effect == 2))
#else
#define COLOUR(e) (HAS_ROW(e) ? ROW_COLOUR(e) : pal[(e) & 0x1FF])
#define FADED(e) (HAS_ROW(e) ? fade(ROW_COLOUR(e), lp->evy, effect == 2) : faded[(e) & 0x1FF])
#endif
INLINE void deep_colours(int sheens, const PpuWork *w, const LinePlan *lp, uint32_t *deep, uint16_t *line, int x0, int x1) {
    const uint16_t *pal = lp->f->pal, *faded = w->fade_pal[0];
    uint32_t effect = lp->effect, eva = lp->eva, evb = lp->evb;
    uint32_t alpha_flags = DEEP_SEMI | (effect == 1 ? DEEP_T1 : 0);
    for (int x = x0; x < x1; x++) {
        uint32_t e = deep[x], c;
        if ((e & alpha_flags) && (e & DEEP_T2 << 16)) c = mix(COLOUR(e), COLOUR(e >> 16), eva, evb);
        else if (effect >= 2 && (e & DEEP_T1)) c = FADED(e);
        else c = COLOUR(e);
        line[x] = (uint16_t)c;
    }
}
static __attribute__((noinline)) void deep_plain(const PpuWork *w, const LinePlan *lp, uint32_t *deep, uint16_t *line, int x0, int x1) {
    deep_colours(0, w, lp, deep, line, x0, x1);
}
static __attribute__((noinline)) void deep_sheens(const PpuWork *w, const LinePlan *lp, uint32_t *deep, uint16_t *line, int x0, int x1) {
    deep_colours(1, w, lp, deep, line, x0, x1);
}
static void deep_finish(const PpuWork *w, const LinePlan *lp, uint32_t *deep, uint16_t *line, int x0, int x1) {
    (UNLIKELY(lp->f->sheens) ? deep_sheens : deep_plain)(w, lp, deep, line, x0, x1);
}

#ifdef PPU_WIDE
#define LINE(own) ((kind != MIX || MARKS_STAY) && lp->line ? lp->line : (own))
#else
#define LINE(own) (own)
#endif
// Paint pixels x0 to x1 - 1 with the given layers (window mask, bit 5 = effects allowed).
static void piece(PpuWork *w, LinePlan *lp, int which, uint32_t control, int x0, int x1) {
    const PpuFrame *f = lp->f;
    uint32_t layers = lp->layers & control;
    uint32_t t1 = 0, t2 = 0;
    Blocks semi = 0;
    int fading = 0, kind = PLAIN;

    if (control & 0x20) {
        uint32_t back_t1 = f->fix & PPU_FIX_BACKDROP_FADE ? 0x20 : 0;
        semi = layers & 16 ? lp->o.semi_blocks & blocks_of(x0, x1) : 0;
        t2 = lp->bldcnt >> 8 & (layers | 0x20);
        if (lp->effect == 1 || (lp->effect >= 2 && lp->evy)) t1 = lp->bldcnt & (layers | back_t1);
        fading = lp->effect >= 2 && t1;
        int alpha = t2 && ((lp->effect == 1 && t1) || semi);
        if (alpha) {
            uint32_t touched = semi ? t1 | 16 : t1;
            kind = t2 & touched ? DEEP : MIX;
        }
        if (kind == PLAIN) t2 = 0;
    }
    if (fading) need_fade(w, lp->effect, lp->evy);
    lp->kind = kind;

    Paint p = {.kind = kind, .eva = lp->eva, .evb = lp->evb, .line = LINE(w->line[which] + 8), .deep_line = w->deep[which] + PPU_EDGE};
#ifdef PPU_WIDE
    if (layers & FAR_LAYER) far_begin(w, f, &p, lp->y, layers, t1 & FAR_LAYER, t2 & FAR_LAYER, fading);
    else
#endif
    if (kind == DEEP) {
        uint32_t v = t2 & 0x20 ? DEEP_T2 : 0;
        if (t1 & 0x20) v |= DEEP_T1;
#ifdef PPU_WIDE
        fill(w->far_line + 8, x0, x1, f->pal[0]); // COLOUR reads it
#endif
        for (int x = x0; x < x1; x++) p.deep_line[x] = v;
    } else {
        fill(p.line, x0, x1, (fading && (t1 & 0x20) ? w->fade_pal[0] : f->pal)[0] | (t2 & 0x20 ? MARK : 0));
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
                if (fading && first) p.pal = w->fade_pal[marked];
                else p.pal = marked ? w->mark_pal : f->pal;
                if (kind == MIX && !(lp->effect == 1 && first)) k = PLAIN;
            }
            bg_fn[lp->fn[bg]][k](f, lp->l, bg, lp->y, x0, x1, &p);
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
                if (!mixes && direct)
                    obj_direct(p.line, p.pal, f, &lp->o, prio, lp->y, lp->one_d);
                else if (UNLIKELY(f->sheens))
                    obj_merge_sheen(mixes ? MIX : PLAIN, fading && first, lp->evy, lp->effect == 2, w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
                else if (mixes)
                    obj_merge_mix(w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
                else
                    obj_merge_plain(w, lp->o.blocks[prio], (uint32_t)prio, x0, x1, &p);
            }
        }
    }
    if (kind == DEEP) deep_finish(w, lp, p.deep_line, p.line, x0, x1);
}

#ifndef PPU_WIDE
// --- windows --------------------------------------------------------------

typedef struct { int left, right; uint32_t control; } Window;

// Returns 0 if the window does not touch this line.
static int window_on(const PpuLine *l, int n, int y, Window *v) {
    if (!(l->io[R_DISPCNT] & 0x2000u << n)) return 0;
    int left = l->io[R_WINH + n] >> 8, right = l->io[R_WINH + n] & 255;
    int top = l->io[R_WINV + n] >> 8, bottom = l->io[R_WINV + n] & 255;
    if (right > PPU_W || right < left) right = PPU_W;
    if (bottom > PPU_H || bottom < top) bottom = PPU_H;
    if (y < top || y >= bottom || left >= right) return 0;
    v->left = left;
    v->right = right;
    v->control = l->io[R_WININ] >> n * 8 & 63;
    return 1;
}

// What may be drawn on the whole line if no window ends within it. -1: one does.
static int whole_line(const LinePlan *lp) {
    Window v;
    if (lp->o.window) return -1;
    for (int n = 0; n < 2; n++)
        if (window_on(lp->l, n, lp->y, &v)) return v.left == 0 && v.right == PPU_W ? (int)v.control : -1;
    return lp->l->io[R_WINOUT] & 63;
}

static void outside(PpuWork *w, LinePlan *lp, int x0, int x1) {
    if (x0 >= x1) return;
    uint32_t out = lp->l->io[R_WINOUT] & 63, in = lp->l->io[R_WINOUT] >> 8 & 63;
    piece(w, lp, 0, out, x0, x1);
    if (!lp->o.window || in == out) return;
    piece(w, lp, 1, in, x0, x1);
    const uint8_t *win = w->obj_window + 8;
    for (int x = x0; x < x1; x++)
        if (win[x]) w->line[0][8 + x] = w->line[1][8 + x];
}

// Everything in x0 to x1 that window 0 does not own.
static void below_win0(PpuWork *w, LinePlan *lp, const Window *w1, int x0, int x1) {
    if (x0 >= x1) return;
    int a = x1, b = x1;
    if (w1) {
        a = w1->left < x0 ? x0 : w1->left > x1 ? x1 : w1->left;
        b = w1->right < a ? a : w1->right > x1 ? x1 : w1->right;
    }
    outside(w, lp, x0, a);
    if (a < b) piece(w, lp, 0, w1->control, a, b);
    outside(w, lp, b, x1);
}

#endif
// --- one line -------------------------------------------------------------

int ppu_line(PpuWork *w, const PpuFrame *f, const PpuLine *l, int y, uint16_t *out) {
    uint32_t dispcnt = l->io[R_DISPCNT];
    Word *q = (Word *)(void *)out;
    if (dispcnt & 0x80) { // forced blank
        for (int i = 0; i < PPU_W / 2; i++) q[i] = WHITE << 16 | WHITE;
        return 0;
    }

    static const uint8_t mode_layers[8] = {15, 7, 12, 0, 0, 0, 0, 0};
    uint32_t mode = dispcnt & 7;
    LinePlan lp;
    lp.f = f;
    lp.l = l;
    lp.y = y;
    lp.layers = dispcnt >> 8 & mode_layers[mode];
#ifdef PPU_WIDE
    lp.layers &= f->layers;
    // Straight into the picture. That spills over both ends of the line: the line before gets its
    // pixels back, and the next one is painted later.
    lp.line = NULL;
#if PPU_FORMAT != PPU_FMT_RGBA5551
    uint32_t before[4] = {0};
    if (w->between) {
        lp.line = out;
        for (int i = 0; i < 4; i++) before[i] = q[i - 4];
    }
#endif
#endif

    int n[4] = {0, 0, 0, 0};
    for (int bg = 3; bg >= 0; bg--) {
        if (!(lp.layers >> bg & 1)) continue;
#ifdef PPU_WIDE
        if (1 << bg == FAR_LAYER) continue; // always behind the others
#endif
        uint32_t cnt = l->io[R_BGCNT + bg];
        lp.order[cnt & 3][n[cnt & 3]++] = (uint8_t)bg;
        lp.fn[bg] = mode != 0 && bg >= 2 ? 2 : cnt >> 7 & 1;
    }
    for (int p = 0; p < 4; p++) lp.order[p][n[p]] = 0xFF;

    lp.bldcnt = l->io[R_BLDCNT];
    lp.effect = lp.bldcnt >> 6 & 3;
    lp.eva = l->io[R_BLDALPHA] & 31;
    lp.evb = l->io[R_BLDALPHA] >> 8 & 31;
    lp.evy = l->io[R_BLDY] & 31;
    if (lp.eva > 16) lp.eva = 16;
    if (lp.evb > 16) lp.evb = 16;
    if (lp.evy > 16) lp.evy = 16;

    lp.one_d = dispcnt >> 6 & 1;
    lp.o.count = lp.o.window = lp.o.clash = lp.o.drawn = 0;
    lp.o.semi_blocks = 0;
    for (int p = 0; p < 4; p++) lp.o.blocks[p] = 0;
    const uint32_t *ls = f->line_sprites[y];
    uint32_t any = 0;
    for (int k = 0; k < PPU_SPRITES / 32; k++) any |= ls[k];
    if ((dispcnt & 0x1000) && any) {
        obj_scan(f, y, dispcnt >> 15 & 1, &lp.o);
        if (lp.o.window) obj_shapes(w, f, &lp.o, y, lp.one_d);
        if (lp.o.blocks[0] | lp.o.blocks[1] | lp.o.blocks[2] | lp.o.blocks[3]) lp.layers |= 16;
    }

    int windows = !!(dispcnt & 0xE000), control = 63;
#ifndef PPU_WIDE
    if (windows && (control = whole_line(&lp)) >= 0) windows = 0;
#endif
    lp.direct = !lp.o.clash && !windows;
    if (!windows) {
        piece(w, &lp, 0, (uint32_t)control, 0, PPU_W);
    }
#ifndef PPU_WIDE
    else {
        Window w0, w1;
        int on0 = window_on(l, 0, y, &w0), on1 = window_on(l, 1, y, &w1);
        if (!on0) {
            below_win0(w, &lp, on1 ? &w1 : NULL, 0, PPU_W);
        } else {
            below_win0(w, &lp, on1 ? &w1 : NULL, 0, w0.left);
            piece(w, &lp, 0, w0.control, w0.left, w0.right);
            below_win0(w, &lp, on1 ? &w1 : NULL, w0.right, PPU_W);
        }
    }
#endif

    // Leave the sprite line empty for the next line.
    Blocks used = !lp.o.drawn ? 0 : lp.o.blocks[0] | lp.o.blocks[1] | lp.o.blocks[2] | lp.o.blocks[3];
    while (used) {
        int b = FIRST_BLOCK(used);
        used &= used - 1;
        Word *z = (Word *)(void *)(w->obj + 8 + b * 8);
        z[0] = z[1] = z[2] = z[3] = 0;
    }
    if (lp.o.window) memset(w->obj_window, 0, sizeof w->obj_window);

    const Word *s = (const Word *)(const void *)(w->line[0] + 8);
#if defined PPU_WIDE && PPU_FORMAT != PPU_FMT_RGBA5551
    if ((lp.kind != MIX || MARKS_STAY) && lp.line) {
        for (int i = 0; i < 4; i++) q[i - 4] = before[i];
        return 0;
    }
    if (lp.kind != MIX || MARKS_STAY) { // no marker bits to clear
        copy_words(q, w->line[0] + 8, PPU_W / 2);
        return 0;
    }
#endif
    for (int i = 0; i < PPU_W / 2; i += 4) {
        uint32_t a = s[i], b = s[i + 1], c = s[i + 2], d = s[i + 3];
        q[i] = FINAL(a);
        q[i + 1] = FINAL(b);
        q[i + 2] = FINAL(c);
        q[i + 3] = FINAL(d);
    }
    return mode > 2;
}

int ppu_lines(PpuWork *w, const PpuFrame *f, const PpuLine lines[PPU_H], int y0, int y1,
              uint16_t *out, size_t stride) {
    int bitmap = 0;
    for (int y = y0; y < y1; y++) bitmap |= ppu_line(w, f, &lines[y], y, out + (size_t)y * stride);
    return bitmap;
}

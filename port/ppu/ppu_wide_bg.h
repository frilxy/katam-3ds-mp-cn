// The backgrounds of the wide picture. Part of ppu_fast.c when PPU_WIDE is set.

// n words. from may be one pixel past a word; then the pixel before it is read, too.
INLINE void copy_words(Word *o, const uint16_t *from, int n) {
    if (!((uintptr_t)from & 2)) {
        const Word *s = (const Word *)(const void *)from;
#ifdef __arm__
        for (; n >= 8; n -= 8)
            // The line after next is asked for in time: the Old 3DS has no second cache that would have it.
            __asm__ volatile("pld [%0, #64]\n\tldmia %0!, {r3, r4, r5, r6, r8, r9, r10, r12}\n\tstmia %1!, {r3, r4, r5, r6, r8, r9, r10, r12}"
                             : "+r"(s), "+r"(o) : : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "memory");
#endif
        for (; n >= 8; n -= 8, o += 8, s += 8) {
            uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
            o[0] = a, o[1] = b, o[2] = c, o[3] = d;
            a = s[4], b = s[5], c = s[6], d = s[7];
            o[4] = a, o[5] = b, o[6] = c, o[7] = d;
        }
        while (n-- > 0) *o++ = *s++;
    } else {
        const Word *s = (const Word *)(const void *)(from - 1);
        uint32_t old = *s++;
        for (; n >= 4; n -= 4, o += 4, s += 4) {
            uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
            o[0] = old >> 16 | a << 16;
            o[1] = a >> 16 | b << 16;
            o[2] = b >> 16 | c << 16;
            o[3] = c >> 16 | d << 16;
            old = d;
        }
        for (; n > 0; n--) {
            uint32_t a = *s++;
            *o++ = old >> 16 | a << 16;
            old = a;
        }
    }
}

// Whether line y may be painted straight into the picture, over both of its ends: into the gap between long lines, or over
// the lines before and after it, which hide that.
#define SPILL 24 // pixels at most behind a line; before it 8
#define STRAIGHT(y, y0, y1, stride) ((stride) >= PPU_W + SPILL ? (y) > 0 : (stride) == PPU_W && (y) > (y0) && (y) < (y1) - 1)

// Kept tiles are for ppu_wide.c alone, and only for a format with a spare value for HOLE.
#if defined PPU_WIDE_ROOMS && PPU_FORMAT != PPU_FMT_RGBA5551
#define KEEPS_ROOM
// --- two pixels at once -----------------------------------------------------

#define HOLE (MARK << 16 | MARK) // marks pixels without a colour, two at once; not a colour of these formats

// For every byte of a tile of 16 colours both pixels. One table for each of the 32 palettes, made in
// ppu_wide_begin when enough tiles use it, and then right for as long as its colours stay the same.
typedef struct {
    uint32_t two[256];
    uint16_t colour[16]; // it was made from these
    uint32_t made;
} __attribute__((aligned(32))) WidePairs;

INLINE int same_colours(const uint16_t *a, const uint16_t *b) {
    const Word *p = (const Word *)(const void *)a, *q = (const Word *)(const void *)b;
    return !((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]) | (p[4] ^ q[4]) | (p[5] ^ q[5]) | (p[6] ^ q[6]) |
             (p[7] ^ q[7]));
}

static __attribute__((noinline)) const uint32_t *wide_pairs(WidePairs *t, const uint16_t *pal) {
    uint32_t left[16], *o = t->two;
    if (t->made && same_colours(t->colour, pal)) return t->two;
    memcpy(t->colour, pal, sizeof t->colour);
    t->made = 1;
    for (int i = 0; i < 16; i++) left[i] = i ? pal[i] : MARK;
    for (int b = 0; b < 16; b++) {
        uint32_t right = left[b] << 16;
        for (const uint32_t *l = left; l < left + 16; l += 4, o += 4) {
            uint32_t p = l[0], q = l[1], r = l[2], v = l[3];
            o[0] = right | p, o[1] = right | q, o[2] = right | r, o[3] = right | v;
        }
    }
    return t->two;
}

// --- kept tiles of the room -----------------------------------------------

// What the kept tiles make of the cells of the last picture, and still of this one if neither the cells nor
// the tiles have changed. Like the kept tiles it is only written in ppu_wide_begin.
enum { RUN_NONE = 0, RUN_FULL = 0x40, RUN_SOME = 0x80, RUN_LENGTH = 0x3F };
typedef struct {
    const PpuWideTileCache *cache; // whose, and at which picture
    uint32_t now;
    const uint8_t *tiles;          // in video memory, of the picture that is being made
    uint32_t slots;
    uint16_t slot[PPU_WIDE_KEPT];  // the tiles that were in use, each once
    PpuWideTiles room;
    uint16_t kept[PPU_WIDE_ROWS][PPU_WIDE_COLS];   // slot of each cell
    uint8_t run[PPU_WIDE_ROWS][PPU_WIDE_COLS + 1]; // cells of a kind next to each other, ends with 0
    uint64_t hidden[PPU_WIDE_ROWS];                // cells that hide the background
    int16_t open[PPU_WIDE_ROWS][2 * PPU_WIDE_SPANS]; // where it can be seen, in pixels
    uint8_t opens[PPU_WIDE_ROWS];
} KeptRoom;
static KeptRoom sRoom __attribute__((aligned(32)));
static WidePairs sWidePairs[32]; // backgrounds, then sprites

static __attribute__((noinline)) void keep_tile(PpuWideTileCache *c, const PpuFrame *f, uint32_t slot, uint32_t e, const Word *in) {
    const uint32_t *two = wide_pairs(&sWidePairs[e >> 12], f->pal + (e >> 12) * 16);
    uint32_t full = 0, none = 0, turn = e & 0x800 ? 7 : 0, ones = 0x11111111u;
    Word *o = (Word *)(void *)c->pixel[slot];
    IN_REGISTER(ones);
    for (uint32_t y = 0; y < 8; y++) {
        uint32_t w = in[y], bit = 1u << (y ^ turn);
        c->from[slot][y] = w;
        if (!w) none |= bit;
        if (!((w - ones) & ~w & ones << 3)) full |= bit;
        if (e & 0x400) w = flip4(w);
        Word *q = o + (y ^ turn) * 4;
        q[0] = two[w & 255], q[1] = two[w >> 8 & 255], q[2] = two[w >> 16 & 255], q[3] = two[w >> 24];
    }
    c->cell[slot] = (uint16_t)e;
    c->lines[slot] = (uint16_t)(full | none << 8);
    c->colours[slot] = c->bank[e >> 12];
}

// Whether a kept tile is still what the video memory and the palette have.
INLINE int still_right(const PpuWideTileCache *c, uint32_t slot, uint32_t e, const Word *in) {
    const uint32_t *was = c->from[slot];
    return c->colours[slot] == c->bank[e >> 12] &&
           !((in[0] ^ was[0]) | (in[1] ^ was[1]) | (in[2] ^ was[2]) | (in[3] ^ was[3]) | (in[4] ^ was[4]) | (in[5] ^ was[5]) |
             (in[6] ^ was[6]) | (in[7] ^ was[7]));
}

// Brings the tiles of the last picture up to date. Returns 0 if one of them has other full or empty lines now.
static int same_tiles(PpuWideTileCache *c, const PpuFrame *f) {
    uint32_t now = c->now, moved = 0;
    for (uint32_t i = 0; i < sRoom.slots; i++) {
        uint32_t slot = sRoom.slot[i], e = c->cell[slot];
        const Word *in = (const Word *)(const void *)(sRoom.tiles + (e & 0x3FF) * 32);
        c->seen[slot] = now;
        if (LIKELY(still_right(c, slot, e, in))) continue;
        uint32_t lines = c->lines[slot];
        keep_tile(c, f, slot, e, in);
        moved |= lines ^ c->lines[slot];
    }
    return !moved;
}

INLINE int same_row(const PpuWideTiles *a, const PpuWideTiles *b, int r) {
    const Word *p = (const Word *)(const void *)a->cell[r], *q = (const Word *)(const void *)b->cell[r];
    if (a->first[r] != b->first[r] || a->end[r] != b->end[r]) return 0;
    for (int i = 0; i < (PPU_WIDE_COLS + 1) / 2; i += 2)
        if ((p[i] ^ q[i]) | (p[i + 1] ^ q[i + 1])) return 0;
    return 1;
}

// The kept tiles of one row of cells.
static __attribute__((noinline)) void keep_row(PpuWideTileCache *c, const PpuFrame *f, const PpuWideTiles *t, int r) {
    uint32_t now = c->now, last = ~0u, slot = 0, kind = 0, was = 0, n = 0;
    const uint16_t *cell = &t->cell[r][t->first[r]], *end = &t->cell[r][t->end[r]];
    uint16_t *kept = &sRoom.kept[r][t->first[r]];
    uint8_t *run = sRoom.run[r];
    uint64_t hidden = 0;
    int at = t->first[r];
    for (; cell < end; kept++) {
        uint32_t e = *cell++;
        if (e != last) { // often the same tile again
            last = e;
            slot = c->slot[e];
            if (c->cell[slot] != e || c->seen[slot] != now) {
                const Word *in = (const Word *)(const void *)(sRoom.tiles + (e & 0x3FF) * 32);
                if (c->cell[slot] != e || !c->seen[slot]) {
                    do {
                        if (++c->next == PPU_WIDE_KEPT) c->next = 0;
                    } while (c->seen[c->next] == now);
                    slot = c->next;
                    c->slot[e] = (uint16_t)slot;
                    keep_tile(c, f, slot, e, in);
                } else if (!still_right(c, slot, e, in)) {
                    keep_tile(c, f, slot, e, in);
                }
                c->seen[slot] = now;
                sRoom.slot[sRoom.slots++] = (uint16_t)slot;
            }
            uint32_t lines = c->lines[slot];
            kind = lines == 0x00FF ? RUN_FULL : lines == 0xFF00 ? RUN_NONE : RUN_SOME;
        }
        *kept = (uint16_t)slot;
        if (kind != was && n) {
            *run++ = (uint8_t)(was | n);
            if (was == RUN_FULL) hidden |= ((1ull << n) - 1) << at;
            at += (int)n;
            n = 0;
        }
        was = kind;
        n++;
    }
    if (n) {
        *run++ = (uint8_t)(was | n);
        if (was == RUN_FULL) hidden |= ((1ull << n) - 1) << at;
    }
    *run = 0;
    sRoom.hidden[r] = hidden;
}

// Finds or makes the kept tile of every cell in the picture, and where tiles hide the background.
static int keep_room(PpuFrame *f, const PpuWideScene *s) {
    PpuWideTileCache *c = s->tiles;
    const PpuWideTiles *t = &s->room;
    uint32_t cnt = s->io[R_BGCNT + 3];
    if (!c || cnt & 0x80) return 0;
    const uint8_t *tiles = f->vram + (cnt >> 2 & 3) * 0x4000u;
    // Too many tiles that are no longer in the picture: once without the last picture.
    int steady = sRoom.cache == c && sRoom.now == c->now && sRoom.slots < PPU_WIDE_KEPT / 2;
    int narrow = steady && sRoom.room.fine_x == t->fine_x;
    c->now++;
    for (int b = 0; b < 16; b++) {
        if (same_colours(f->pal + b * 16, c->pal + b * 16)) continue;
        memcpy(c->pal + b * 16, f->pal + b * 16, 32);
        c->bank[b] = c->now;
    }
    sRoom.tiles = tiles;
    if (steady) steady = same_tiles(c, f);
    else sRoom.slots = 0;
    for (int r = 0; r < PPU_WIDE_ROWS; r++) {
        int same = steady && same_row(t, &sRoom.room, r);
        if (same && narrow) continue;
        if (!same) {
            if (sRoom.slots > PPU_WIDE_KEPT - PPU_WIDE_COLS) { // no room for the tiles of a row: from the start
                c->now++;
                sRoom.slots = 0;
                steady = narrow = 0;
                r = -1;
                continue;
            }
            keep_row(c, f, t, r);
        }
        // The spans of pixels that are not hidden, in pairs. Short breaks between them do not pay.
        int n = 0;
        int16_t *open = sRoom.open[r];
        for (uint64_t shown = ~sRoom.hidden[r] & ((1ull << PPU_WIDE_COLS) - 1); shown;) {
            int i = __builtin_ctzll(shown), end = i + __builtin_ctzll(~(shown >> i));
            int x0 = (i * 8 - t->fine_x) & ~1, x1 = (end * 8 - t->fine_x + 1) & ~1;
            shown &= ~0ull << end;
            if (x0 < 0) x0 = 0;
            if (x1 > PPU_W) x1 = PPU_W;
            if (x0 >= x1) continue;
            if (n && (x0 - open[n * 2 - 1] < 40 || n == PPU_WIDE_SPANS)) open[n * 2 - 1] = (int16_t)x1;
            else open[n * 2] = (int16_t)x0, open[n * 2 + 1] = (int16_t)x1, n++;
        }
        sRoom.opens[r] = (uint8_t)n;
    }
    memcpy(&sRoom.room, t, sizeof sRoom.room);
    sRoom.cache = c;
    sRoom.now = c->now;
    return 1;
}

// n whole tiles. odd: o is one pixel past a word.
INLINE uint16_t *full_tiles(int odd, uint16_t *o, const uint16_t *pixel, const uint16_t *cell, uint32_t n) {
    if (!odd) {
#ifdef __arm__
        const uint16_t *a, *b;
        uint32_t two = n >> 1;
        if (two)
            __asm__ volatile("1:\n\tldrh %[a], [%[cell]], #2\n\tldrh %[b], [%[cell]], #2\n\tsubs %[two], %[two], #1\n\t"
                             "add %[a], %[px], %[a], lsl #7\n\tldmia %[a], {r4, r5, r6, r7}\n\t"
                             "add %[b], %[px], %[b], lsl #7\n\tstmia %[o]!, {r4, r5, r6, r7}\n\t"
                             "ldmia %[b], {r4, r5, r6, r7}\n\tstmia %[o]!, {r4, r5, r6, r7}\n\tbne 1b"
                             : [a] "=&r"(a), [b] "=&r"(b), [cell] "+&r"(cell), [two] "+&r"(two), [o] "+&r"(o)
                             : [px] "r"(pixel) : "r4", "r5", "r6", "r7", "cc", "memory");
        n &= 1;
#endif
        for (; n > 0; n--, o += 8) {
            const Word *s = (const Word *)(const void *)(pixel + *cell++ * 64u);
            Word *q = (Word *)(void *)o;
            uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
            q[0] = a, q[1] = b, q[2] = c, q[3] = d;
        }
        return o;
    }
    const Word *s = (const Word *)(const void *)(pixel + *cell++ * 64u);
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    *o = (uint16_t)a;
    Word *q = (Word *)(void *)(o + 1);
    for (;; q += 4) {
        q[0] = a >> 16 | b << 16;
        q[1] = b >> 16 | c << 16;
        q[2] = c >> 16 | d << 16;
        b = d >> 16;
        if (--n == 0) break;
        s = (const Word *)(const void *)(pixel + *cell++ * 64u);
        a = s[0];
        q[3] = b | a << 16;
        b = s[1], c = s[2], d = s[3];
    }
    o = (uint16_t *)(void *)q;
    o[6] = (uint16_t)b;
    return o + 7;
}

INLINE void kept_line(int odd, uint16_t *o, const PpuWideTileCache *c, uint32_t row, uint32_t line) {
    const uint16_t *cell = &sRoom.kept[row][sRoom.room.first[row]], *pixel = c->pixel[0] + line * 8, *lines = c->lines;
    uint32_t full = 1u << line, none = 0x100u << line;
    for (const uint8_t *run = sRoom.run[row]; *run; run++) {
        uint32_t n = *run & RUN_LENGTH, kind = *run & ~RUN_LENGTH;
        if (kind == RUN_NONE) {
            cell += n, o += n * 8;
            continue;
        }
        if (kind == RUN_FULL) {
            o = full_tiles(odd, o, pixel, cell, n);
            cell += n;
            continue;
        }
        for (; n > 0; n--, o += 8) {
            uint32_t slot = *cell++, l = lines[slot];
            if (l & none) continue;
            const Word *s = (const Word *)(const void *)(pixel + slot * 64);
            uint32_t a = s[0], b = s[1], d = s[2], e = s[3];
            if (l & full) {
                if (!odd) {
                    Word *q = (Word *)(void *)o;
                    q[0] = a, q[1] = b, q[2] = d, q[3] = e;
                } else {
                    Word *q = (Word *)(void *)(o + 1);
                    o[0] = (uint16_t)a;
                    q[0] = a >> 16 | b << 16;
                    q[1] = b >> 16 | d << 16;
                    q[2] = d >> 16 | e << 16;
                    o[7] = (uint16_t)(e >> 16);
                }
                continue;
            }
#define TWO(i, v) { \
            if (!((v) & MARK)) o[i] = (uint16_t)(v); \
            if (!((v) & MARK << 16)) o[i + 1] = (uint16_t)((v) >> 16); }
            TWO(0, a) TWO(2, b) TWO(4, d) TWO(6, e)
#undef TWO
        }
    }
}

static __attribute__((noinline)) void kept_room(const PpuFrame *f, int y, const Paint *p) {
    const PpuWideTiles *in = &f->scene->room;
    uint32_t sy = (uint32_t)y + in->fine_y, row = sy >> 3;
    uint16_t *o = p->line + in->first[row] * 8 - in->fine_x;
    if (in->fine_x & 1) kept_line(1, o, f->scene->tiles, row, sy & 7);
    else kept_line(0, o, f->scene->tiles, row, sy & 7);
}

#else
static int keep_room(PpuFrame *f, const PpuWideScene *s) { (void)f; (void)s; return 0; }
static void kept_room(const PpuFrame *f, int y, const Paint *p) { (void)f; (void)y; (void)p; }
#endif

INLINE void tiles_bg(int kind, int is256, const PpuFrame *f, const PpuLine *l, int bg, int y, const Paint *p) {
    const PpuWideTiles *in = bg == 1 ? &f->scene->front : &f->scene->room;
    uint32_t sy = (uint32_t)y + in->fine_y, row = sy >> 3;
    uint32_t chars = (l->io[R_BGCNT + bg] >> 2 & 3) * 0x4000u;
    TextLine t = {f->vram + chars, (sy & 7) * (is256 ? 8 : 4), PPU_VRAM_SIZE - chars};
    int col = in->first[row], n = in->end[row] - col;
    int x = col * 8 - in->fine_x;
    // Lines have room for a tile past each edge, so nothing needs to be cut off.
    for (const uint16_t *e = &in->cell[row][col]; n > 0; n--, x += 8)
        text_tile(kind, is256, p, &t, x, *e++, ~0ull);
}

#define BG_FN(name, kind, is256) \
    static __attribute__((noinline)) void name(const PpuFrame *f, const PpuLine *l, int bg, int y, \
                                               int x0, int x1, const Paint *p) { \
        (void)x0; (void)x1; \
        if (kind == PLAIN && !is256 && bg == 3 && f->keeps && p->pal == f->pal) kept_room(f, y, p); \
        else tiles_bg(kind, is256, f, l, bg, y, p); }
BG_FN(tiles4_plain, PLAIN, 0)
BG_FN(tiles4_mix, MIX, 0)
BG_FN(tiles4_deep, DEEP, 0)
BG_FN(tiles8_plain, PLAIN, 1)
BG_FN(tiles8_mix, MIX, 1)
BG_FN(tiles8_deep, DEEP, 1)

typedef void BgFn(const PpuFrame *, const PpuLine *, int, int, int, int, const Paint *);
static BgFn *const bg_fn[2][3] = { // [4 bit, 8 bit][kind]
    {tiles4_plain, tiles4_mix, tiles4_deep},
    {tiles8_plain, tiles8_mix, tiles8_deep},
};

// --- the background behind everything -------------------------------------
//
// Enlarged by 3:2 or 5:3. Pixels that fall between two pixels of the artwork get the colour
// half way between them, the others are exact:
//   3:2   a  ab  b      5:3   a  ab  b  bc  c
// A pattern that repeats every 3 or 5 pixels needs no multiplication and does not shimmer
// when it scrolls. Enlarged rows are kept from one picture to the next, see PpuWideFarCache.

#define FAR_LAYER 1u

static const struct { uint8_t in, out, first[5], second[5]; } far_step[3] = {
    [PPU_FAR_1_1] = {1, 1, {0}, {0}},
    [PPU_FAR_3_2] = {2, 3, {0, 0, 1}, {0, 1, 1}},
    [PPU_FAR_5_3] = {3, 5, {0, 0, 1, 1, 2}, {0, 1, 1, 2, 2}},
};

INLINE uint32_t halfway2(uint32_t a, uint32_t b) { // two pixels at once
    return (a & b) + (((a ^ b) & (HALVES | HALVES << 16)) >> 1);
}

// Row sy of the artwork from pixel sx on, as colours. sx: a multiple of 8. filled: pal with the
// backdrop as the first colour of each 16, for tiles of 16 colours.
static __attribute__((noinline)) void far_decode(uint16_t *out, const PpuFrame *f, uint32_t sx, uint32_t sy,
                                                 int n, const uint16_t *pal, const uint16_t *filled) {
    const PpuWideFar *in = &f->scene->far;
    uint32_t cnt = f->scene->io[R_BGCNT], chars = (cnt >> 2 & 3) * 0x4000u;
    int is256 = cnt >> 7 & 1, down = 0, right = 0, col = (int)(sx >> 3), w = in->w;
    uint32_t row = sy >> 3, line = (sy & 7) * 4, flip = 0;
    while (row >= in->h) row -= in->h, down ^= 1;
    while (col >= w) col -= w, right ^= 1;
    if (down && in->flags & PPU_FAR_MIRROR_Y) row = in->h - 1 - row, flip = 0x800;
    const uint8_t *tiles = f->vram + chars;
    const uint16_t *map = in->map + row * in->w;
    uint32_t m = 0x1E, add = in->add;
    IN_REGISTER(m);
    for (n = (n + 7) >> 3; n > 0; col = 0, right ^= 1) { // up to the end of a copy of the artwork
        int mirror = right && in->flags & PPU_FAR_MIRROR_X, step = mirror ? -1 : 1, some = w - col < n ? w - col : n;
        const uint16_t *cell = map + (mirror ? w - 1 - col : col);
        uint32_t turn = flip | (mirror ? 0x400 : 0);
        n -= some;
        if (is256) {
            for (; some > 0; some--, cell += step, out += 8) {
                uint32_t e = (uint16_t)(*cell + add) ^ turn, at = (e & 0x3FF) * 64 + (e & 0x800 ? 7 * 8 - line * 2 : line * 2);
                for (uint32_t i = 0; i < 8; i++)
                    out[i] = at >= PPU_VRAM_SIZE - chars ? pal[0] : pal[tiles[at + (e & 0x400 ? 7 - i : i)]];
            }
            continue;
        }
        for (; some > 0; some--, cell += step, out += 8) {
            uint32_t e = (uint16_t)(*cell + add) ^ turn, at = (e & 0x3FF) * 32 + line;
            if (e & 0x800) at ^= 7 * 4;
            uint32_t v = *(const Word *)(const void *)(tiles + at);
            Word *o = (Word *)(void *)out;
            if (e & 0x400) v = flip4(v);
            const uint8_t *c = (const uint8_t *)filled + (e >> 12) * 32;
#define COL(v) *(const Half *)(const void *)(c + ((v) & m))
            uint32_t p = COL(v << 1), q = COL(v >> 3), r = COL(v >> 7), t = COL(v >> 11);
            o[0] = p | q << 16;
            o[1] = r | t << 16;
            p = COL(v >> 15), q = COL(v >> 19), r = COL(v >> 23), t = COL(v >> 27);
            o[2] = p | q << 16;
            o[3] = r | t << 16;
#undef COL
        }
    }
}

// The lower half of a below the lower half of b, and the upper half of a below the upper half of b.
#ifdef __arm__
INLINE uint32_t lows(uint32_t a, uint32_t b) { __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(a) : "r"(a), "r"(b)); return a; }
INLINE uint32_t highs(uint32_t a, uint32_t b) { __asm__("pkhtb %0, %1, %2, asr #16" : "=r"(a) : "r"(b), "r"(a)); return a; }
#else
INLINE uint32_t lows(uint32_t a, uint32_t b) { return (a & 0xFFFF) | b << 16; }
INLINE uint32_t highs(uint32_t a, uint32_t b) { return a >> 16 | (b & 0xFFFF0000); }
#endif

// Enlarges whole double steps up to end. odd: o is one pixel past a word.
INLINE void far_steps(int scale, int odd, uint16_t *to, const uint16_t *end, const Word *s) {
    Word *o = (Word *)(void *)(to - odd);
    uint32_t old = odd ? to[-1] : 0;
#define PUT(i, v) { uint32_t v_ = (v); if (odd) o[i] = old | v_ << 16, old = v_ >> 16; else o[i] = v_; }
    if (scale == PPU_FAR_3_2) { // ab cd  ->  a ab | b c | cd d
        for (; (const uint16_t *)(const void *)o + odd < end; o += 3, s += 2) {
            uint32_t ab = s[0], cd = s[1], m = halfway2(lows(ab, cd), highs(ab, cd));
            PUT(0, lows(ab, m))
            PUT(1, ab >> 16 | cd << 16)
            PUT(2, highs(m, cd))
        }
    } else { // ab cd ef  ->  a ab | b bc | c d | de e | ef f
        for (; (const uint16_t *)(const void *)o + odd < end; o += 5, s += 3) {
            uint32_t ab = s[0], cd = s[1], ef = s[2];
            uint32_t m = halfway2(lows(ab, cd), highs(ab, ab)); // ab, cb
            uint32_t k = halfway2(highs(cd, ef), lows(ef, ef)); // de, fe
            PUT(0, lows(ab, m))
            PUT(1, highs(ab, m))
            PUT(2, cd)
            PUT(3, lows(k, ef))
            PUT(4, highs(k, ef))
        }
    }
    if (odd) *(uint16_t *)(void *)o = (uint16_t)old;
#undef PUT
}

// Division by the length of a step, which is a constant in each case.
INLINE uint32_t far_div(uint32_t v, int scale) { return scale == PPU_FAR_3_2 ? v / 3 : scale == PPU_FAR_5_3 ? v / 5 : v; }

// Row r of the artwork, enlarged sideways only: n pixels from pixel u on. n is even. The two last
// used rows are kept for the next lines.
static const uint16_t *far_row(PpuWork *w, const PpuFrame *f, uint32_t r, uint32_t u, int n, const uint16_t *pal) {
    int scale = f->scene->far.scale;
    uint32_t si = far_step[scale].in, so = far_step[scale].out, slot = r & 1, faded = pal != f->pal, key = r << 1 | faded;
    if (w->far_key[slot] == key && w->far_from[slot] <= u && w->far_from[slot] + (uint32_t)w->far_count[slot] >= u + (uint32_t)n)
        return w->far_row[slot] + 8 + (u - w->far_from[slot]);
    if (w->far_filled_key != faded) {
        w->far_filled_key = faded;
        for (int i = 0; i < 256; i++) w->far_filled[i] = pal[i & 15 ? i : 0];
    }
    w->far_key[slot] = key;
    w->far_from[slot] = u;
    w->far_count[slot] = n;
    // Two steps are whole words.
    uint32_t two = far_div(u, scale) >> 1, skip = u - two * so * 2, sx = two * si * 2;
    uint32_t need = (sx & 7) + (far_div((uint32_t)n + skip + so * 2 - 1, scale) >> 1) * si * 2;
    uint16_t *to = w->far_row[slot] + 8, *end = to + n;
    far_decode(w->far_mix, f, sx & ~7u, r, (int)need, pal, w->far_filled);
    const Word *s = (const Word *)(const void *)(w->far_mix + (sx & 7));
    if (scale == PPU_FAR_1_1) {
        copy_words((Word *)(void *)to, w->far_mix + (sx & 7) + skip, n / 2);
        return w->far_row[slot] + 8;
    }
    if (skip == 9) { // the last pixel of a double step of 5:3
        *to++ = (uint16_t)(s[2] >> 16);
        skip = 0;
        s += si;
    }
    to -= skip;
    if ((uintptr_t)to & 2) scale == PPU_FAR_3_2 ? far_steps(PPU_FAR_3_2, 1, to, end, s) : far_steps(PPU_FAR_5_3, 1, to, end, s);
    else scale == PPU_FAR_3_2 ? far_steps(PPU_FAR_3_2, 0, to, end, s) : far_steps(PPU_FAR_5_3, 0, to, end, s);
    return w->far_row[slot] + 8;
}

// n / 2 words of a, or half way between a and b if they are different rows.
INLINE void far_put(Word *o, const uint16_t *a, const uint16_t *b, int n, uint32_t mark) {
    if (a == b) {
        copy_words(o, a, n / 2);
        if (mark) for (int i = 0; i < n / 2; i++) o[i] |= mark << 16 | mark;
        return;
    }
    const Word *p = (const Word *)(const void *)a, *q = (const Word *)(const void *)b;
    uint32_t m = HALVES | HALVES << 16;
    IN_REGISTER(m);
    mark |= mark << 16;
#define TWO(i) { uint32_t c = p[i], d = q[i], e = (c ^ d) & m; o[i] = ((c & d) + (e >> 1)) | mark; }
    for (n /= 2; n >= 4; n -= 4, p += 4, q += 4, o += 4) { TWO(0) TWO(1) TWO(2) TWO(3) }
    for (; n > 0; n--, p++, q++, o++) TWO(0)
#undef TWO
}

// One line of the enlarged background to out, only the given spans (pairs of start and end, even).
// mark: added to every pixel.
static __attribute__((noinline)) void far_paint(PpuWork *w, const PpuFrame *f, uint16_t *out, int y,
                                                const uint16_t *pal, uint32_t mark, const int16_t *span, int spans) {
    const PpuWideFar *in = &f->scene->far;
    PpuWideFarCache *c = in->cache;
    int scale = in->scale;
    uint32_t u = in->x, v = in->y + (uint32_t)y, slot = v % PPU_WIDE_CACHE_H, key = c ? c->version << 16 | v : 0;
    if (!spans) return;
    uint32_t whole = far_div(v, scale), step = v - whole * far_step[scale].out;
    uint32_t r0 = whole * far_step[scale].in + far_step[scale].first[step], r1 = whole * far_step[scale].in + far_step[scale].second[step];
    if (c && pal == f->pal && u + PPU_W <= in->cache_w) {
        // Not all rows in the same picture, which would cost more than it saves.
        if (c->key[slot] != key && v % PPU_WIDE_CACHE_TURNS == c->turn) {
            const uint16_t *a = far_row(w, f, r0, 0, (int)in->cache_w, pal), *b = r0 == r1 ? a : far_row(w, f, r1, 0, (int)in->cache_w, pal);
            far_put((Word *)(void *)(c->row[slot] + 8), a, b, (int)in->cache_w, 0);
            c->key[slot] = key;
        }
        if (c->key[slot] == key) {
            for (; spans > 0; spans--, span += 2) {
                const uint16_t *a = c->row[slot] + 8 + u + span[0];
                far_put((Word *)(void *)(out + span[0]), a, a, span[1] - span[0], mark);
            }
            return;
        }
    }
    int x0 = span[0], n = span[spans * 2 - 1] - x0;
    const uint16_t *a = far_row(w, f, r0, u + (uint32_t)x0, n, pal), *b = r0 == r1 ? a : far_row(w, f, r1, u + (uint32_t)x0, n, pal);
    if ((uintptr_t)a & 2 || (uintptr_t)b & 2) { // kept from another line, at an odd place: once more
        w->far_key[0] = w->far_key[1] = ~0u;
        a = far_row(w, f, r0, u + (uint32_t)x0, n, pal), b = r0 == r1 ? a : far_row(w, f, r1, u + (uint32_t)x0, n, pal);
    }
    for (; spans > 0; spans--, span += 2)
        far_put((Word *)(void *)(out + span[0]), a + (span[0] - x0), b + (span[0] - x0), span[1] - span[0], mark);
}

// Starts a line with the background instead of the backdrop.
static void far_begin(PpuWork *w, const PpuFrame *f, const Paint *p, int y, uint32_t layers, uint32_t first, uint32_t second,
                      int fading) {
    static const int16_t all[2] = {0, PPU_W};
    if (p->kind == DEEP) {
        uint32_t v = (second ? DEEP_T2 : 0) | (first ? DEEP_T1 : 0);
        for (int x = 0; x < PPU_W; x++) p->deep_line[x] = v;
        far_paint(w, f, w->far_line + 8, y, f->pal, 0, all, 1);
    } else {
        const int16_t *span = all;
        int spans = 1;
        (void)layers;
#ifdef KEEPS_ROOM
        // Nothing shines through the room in this case, so only the rest is needed.
        if (f->keeps && p->kind == PLAIN && layers & 8) {
            uint32_t row = ((uint32_t)y + f->scene->room.fine_y) >> 3;
            span = sRoom.open[row], spans = sRoom.opens[row];
        }
#endif
        far_paint(w, f, p->line, y, fading && first ? w->fade_pal[0] : f->pal, second ? MARK : 0, span, spans);
    }
}

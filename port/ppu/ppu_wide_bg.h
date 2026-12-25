// The backgrounds of the wide picture. Part of ppu_fast.c when PPU_WIDE is set.

// n words. from may be one pixel past a word; then the pixel before it is read, too.
INLINE void copy_words(Word *o, const uint16_t *from, int n) {
    if (!((uintptr_t)from & 2)) {
        const Word *s = (const Word *)(const void *)from;
#ifdef __arm__
        for (; n >= 8; n -= 8)
            __asm__ volatile("ldmia %0!, {r3, r4, r5, r6, r8, r9, r10, r12}\n\tstmia %1!, {r3, r4, r5, r6, r8, r9, r10, r12}"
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

// --- kept tiles of the room -----------------------------------------------

#define HOLE 0x80008000u // marks pixels without a colour, two at once; not a colour of BGR555

static void keep_tile(PpuWideTileCache *c, const PpuFrame *f, uint32_t slot, uint32_t e, const Word *in) {
    const uint16_t *pal = f->pal + (e >> 12) * 16;
    uint16_t *px = c->pixel[slot];
    uint32_t full = 0, none = 0;
    for (uint32_t y = 0; y < 8; y++) {
        uint32_t w = in[y], some;
        c->from[slot][y] = w;
        uint16_t *o = px + (e & 0x800 ? 7 - y : y) * 8;
        some = w | w >> 1;
        some |= some >> 2;
        uint32_t bit = 1u << (e & 0x800 ? 7 - y : y);
        if (!w) none |= bit;
        if (!(~some & 0x11111111)) full |= bit;
        if (e & 0x400) w = flip4(w);
        for (int x = 0; x < 8; x++, w >>= 4) o[x] = w & 15 ? pal[w & 15] : 0x8000;
    }
    c->cell[slot] = (uint16_t)e;
    c->lines[slot] = (uint16_t)(full | none << 8);
    c->colours[slot] = c->bank[e >> 12];
}

// Finds or makes the kept tile of every cell in the picture, and where tiles hide the background.
static int keep_room(PpuFrame *f, const PpuWideScene *s) {
#if PPU_FORMAT == PPU_FMT_RGBA5551
    (void)f; (void)s;
    return 0;
#else
    PpuWideTileCache *c = s->tiles;
    uint32_t cnt = s->io[R_BGCNT + 3];
    if (!c || cnt & 0x80) return 0;
    const uint8_t *tiles = f->vram + (cnt >> 2 & 3) * 0x4000u;
    uint32_t now = ++c->now;
    for (int b = 0; b < 16; b++) {
        const Word *a = (const Word *)(const void *)(f->pal + b * 16);
        Word *was = (Word *)(void *)(c->pal + b * 16);
        uint32_t d = 0;
        for (int i = 0; i < 8; i++) d |= a[i] ^ was[i], was[i] = a[i];
        if (d) c->bank[b] = now;
    }
    for (int r = 0; r < PPU_WIDE_ROWS; r++) {
        const PpuWideTiles *t = &s->room;
        uint64_t hidden = 0;
        uint32_t last = ~0u, slot = 0;
        for (int i = t->first[r], end = t->end[r]; i < end; i++) {
            uint32_t e = t->cell[r][i];
            if (e == last) { // often the same tile again
                f->kept[r][i] = (uint16_t)slot;
                hidden |= (hidden >> (i - 1) & 1) << i;
                continue;
            }
            last = e;
            slot = c->slot[e];
            if (c->cell[slot] != e || c->seen[slot] != now) {
                const Word *in = (const Word *)(const void *)(tiles + (e & 0x3FF) * 32);
                if (c->cell[slot] != e || !c->seen[slot]) {
                    do {
                        if (++c->next == PPU_WIDE_KEPT) c->next = 0;
                    } while (c->seen[c->next] == now);
                    slot = c->next;
                    c->slot[e] = (uint16_t)slot;
                    keep_tile(c, f, slot, e, in);
                } else {
                    const uint32_t *was = c->from[slot];
                    if (c->colours[slot] != c->bank[e >> 12] || (in[0] ^ was[0]) | (in[1] ^ was[1]) | (in[2] ^ was[2]) |
                        (in[3] ^ was[3]) | (in[4] ^ was[4]) | (in[5] ^ was[5]) | (in[6] ^ was[6]) | (in[7] ^ was[7]))
                        keep_tile(c, f, slot, e, in);
                }
                c->seen[slot] = now;
            }
            f->kept[r][i] = (uint16_t)slot;
            if (c->lines[slot] == 0x00FF) hidden |= 1ull << i;
        }
        // The spans of pixels that are not hidden, in pairs. Short breaks between them do not pay.
        int n = 0;
        for (uint64_t shown = ~hidden & ((1ull << PPU_WIDE_COLS) - 1); shown;) {
            int i = __builtin_ctzll(shown), end = i + __builtin_ctzll(~(shown >> i));
            int x0 = (i * 8 - t->fine_x) & ~1, x1 = (end * 8 - t->fine_x + 1) & ~1;
            shown &= ~0ull << end;
            if (x0 < 0) x0 = 0;
            if (x1 > PPU_W) x1 = PPU_W;
            if (x0 >= x1) continue;
            if (n && (x0 - f->open[r][n * 2 - 1] < 40 || n == PPU_WIDE_SPANS)) f->open[r][n * 2 - 1] = (int16_t)x1;
            else f->open[r][n * 2] = (int16_t)x0, f->open[r][n * 2 + 1] = (int16_t)x1, n++;
        }
        f->opens[r] = (uint8_t)n;
    }
    return 1;
#endif
}

static __attribute__((noinline)) void kept_room(const PpuFrame *f, int y, const Paint *p) {
    const PpuWideTiles *in = &f->scene->room;
    const PpuWideTileCache *c = f->scene->tiles;
    uint32_t sy = (uint32_t)y + in->fine_y, row = sy >> 3, line = sy & 7, full = 1u << line, none = 0x100u << line;
    const uint16_t *cell = &f->kept[row][in->first[row]], *end = &f->kept[row][in->end[row]];
    const uint16_t *pixel = c->pixel[0] + line * 8, *lines = c->lines;
    uint16_t *o = p->line + in->first[row] * 8 - in->fine_x;
    int odd = in->fine_x & 1;
    for (; cell < end; o += 8) {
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
        if (!((v) & 0x8000)) o[i] = (uint16_t)(v); \
        if (!((v) & 0x80000000)) o[i + 1] = (uint16_t)((v) >> 16); }
        TWO(0, a) TWO(2, b) TWO(4, d) TWO(6, e)
#undef TWO
    }
}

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

// Enlarges whole double steps up to end. odd: o is one pixel past a word.
INLINE void far_steps(int scale, int odd, uint16_t *to, const uint16_t *end, const Word *s) {
    Word *o = (Word *)(void *)(to - odd);
    uint32_t old = odd ? to[-1] : 0;
#define LOW 0xFFFFu
#define PUT(i, v) { uint32_t v_ = (v); if (odd) o[i] = old | v_ << 16, old = v_ >> 16; else o[i] = v_; }
    if (scale == PPU_FAR_3_2) { // ab cd  ->  a ab | b c | cd d
        for (; (const uint16_t *)(const void *)o + odd < end; o += 3, s += 2) {
            uint32_t ab = s[0], cd = s[1], m = halfway2((ab & LOW) | cd << 16, ab >> 16 | (cd & ~LOW));
            PUT(0, (ab & LOW) | m << 16)
            PUT(1, ab >> 16 | cd << 16)
            PUT(2, m >> 16 | (cd & ~LOW))
        }
    } else { // ab cd ef  ->  a ab | b bc | c d | de e | ef f
        for (; (const uint16_t *)(const void *)o + odd < end; o += 5, s += 3) {
            uint32_t ab = s[0], cd = s[1], ef = s[2];
            uint32_t m = halfway2((ab & LOW) | cd << 16, ab >> 16 | (ab & ~LOW)); // ab, cb
            uint32_t k = halfway2(cd >> 16 | (ef & ~LOW), (ef & LOW) | ef << 16); // de, fe
            PUT(0, (ab & LOW) | m << 16)
            PUT(1, ab >> 16 | (m & ~LOW))
            PUT(2, cd)
            PUT(3, (k & LOW) | ef << 16)
            PUT(4, k >> 16 | (ef & ~LOW))
        }
    }
    if (odd) *(uint16_t *)(void *)o = (uint16_t)old;
#undef PUT
#undef LOW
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
        // Nothing shines through the room in this case, so only the rest is needed.
        uint32_t row = ((uint32_t)y + f->scene->room.fine_y) >> 3;
        int some = f->keeps && p->kind == PLAIN && layers & 8;
        far_paint(w, f, p->line, y, fading && first ? w->fade_pal[0] : f->pal, second ? MARK : 0,
                  some ? f->open[row] : all, some ? f->opens[row] : 1);
    }
}

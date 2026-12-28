// Reading the game's ROM and work RAM, and unpacking its graphics.
#include "map_int.h"
#include "../../../port/core/paints.h"
#include <string.h>

static MapMemory mem;

void rom_use(const MapMemory *m) { mem = *m; }

const uint8_t *rom_span(uint32_t a, uint32_t len) {
    uint32_t at = a - 0x08000000;
    return at <= mem.rom_size && len <= mem.rom_size - at ? mem.rom + at : NULL;
}

static const uint8_t *span(uint32_t a, uint32_t len) {
    if (a - 0x02000000 <= 0x40000 - len) return mem.ewram + (a - 0x02000000);
    if (a - 0x03000000 <= 0x8000 - len) return mem.iwram + (a - 0x03000000);
    return rom_span(a, len);
}

uint8_t rd8(uint32_t a) {
    const uint8_t *p = span(a, 1);
    return p ? p[0] : 0;
}

uint16_t rd16(uint32_t a) {
    const uint8_t *p = span(a, 2);
    return p ? (uint16_t)(p[0] | p[1] << 8) : 0;
}

uint32_t rd32(uint32_t a) {
    const uint8_t *p = span(a, 4);
    return p ? p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : 0;
}

// --- Packed data. A damaged stream ends early and leaves the rest zero. -------

bool lz_begin(Lz *z, uint32_t src, uint8_t *dst, uint32_t cap) {
    uint32_t head = rd32(src);
    *z = (Lz){src + 4, dst, 0, head >> 8};
    if ((head & 0xFF) != 0x10 || z->size > cap) z->size = 0;
    memset(dst, 0, cap);
    return z->size != 0;
}

bool lz_step(Lz *z, uint32_t bytes) {
    uint32_t stop = z->size - z->at < bytes ? z->size : z->at + bytes;
    while (z->at < stop) {
        const uint8_t *p = rom_span(z->src, 17); // the longest group: flags and 8 pairs
        if (!p) {
            z->at = z->size;
            break;
        }
        const uint8_t *start = p;
        unsigned flags = *p++;
        for (int i = 0; i < 8 && z->at < z->size; i++, flags <<= 1) {
            if (!(flags & 0x80)) {
                z->dst[z->at++] = *p++;
                continue;
            }
            uint32_t n = (p[0] >> 4) + 3u, back = ((p[0] & 15u) << 8 | p[1]) + 1;
            p += 2;
            if (back > z->at) back = z->at ? z->at : 1;
            for (; n && z->at < z->size; n--, z->at++) z->dst[z->at] = z->at ? z->dst[z->at - back] : 0;
        }
        z->src += (uint32_t)(p - start);
    }
    return z->at >= z->size;
}

uint32_t rl_all(uint32_t src, uint8_t *dst, uint32_t cap) {
    uint32_t head = rd32(src), size = head >> 8, at = 0;
    memset(dst, 0, cap);
    if ((head & 0xFF) != 0x30 || size > cap) return 0;
    for (src += 4; at < size;) {
        unsigned flag = rd8(src++);
        uint32_t n = flag & 0x80 ? (flag & 0x7F) + 3 : flag + 1, room = size - at < n ? size - at : n;
        if (flag & 0x80) {
            memset(dst + at, rd8(src++), room);
        } else {
            const uint8_t *p = rom_span(src, n);
            if (!p) return at;
            memcpy(dst + at, p, room);
            src += n;
        }
        at += room;
    }
    return at;
}

// --- Sprites ------------------------------------------------------------------

#define ANIMS 0x083B909C // tables: animations, frames, objects, palettes, tiles
#define ANIM_COUNT 0x400

Anim rd_anim(uint32_t a) { return (Anim){rd16(a), rd8(a + 2)}; }

typedef struct {
    int32_t frame, tile, tiles;
} First;

// Runs an animation up to its first picture. Colours go to pal, tiles to *f.
static bool first_picture(Anim a, First *f, uint16_t pal[16]) {
    static const uint8_t words[] = {0, 3, 3, 2, 1, 2, 3, 2, 3, 2, 4, 2, 2}; // length of command -n
    uint32_t p = rd32(rd32(rd32(ANIMS) + 4u * a.anim) + 4u * a.variant);
    *f = (First){-1, 0, 0};
    if (a.anim >= ANIM_COUNT) return false;
    for (int i = 0; i < 16; i++) {
        int32_t c = (int32_t)rd32(p);
        if (c >= 0) {
            f->frame = (int32_t)rd32(p + 4);
            return f->frame >= 0;
        }
        if (c < -12) return false;
        if (c == -1) {
            f->tile = (int32_t)rd32(p + 4);
            f->tiles = (int32_t)rd32(p + 8);
        } else if (c == -2 && pal) {
            uint32_t from = rd32(ANIMS + 12) + 32 * rd32(p + 4), n = rd16(p + 8), to = rd16(p + 10);
            for (uint32_t k = 0; k < n && k < 16; k++) pal[(to + k) & 15] = rd16(from + 2 * k);
        } else if (c == -3 || c == -4) {
            return false;
        }
        p += 4u * words[-c];
    }
    return false;
}

void sprite_palette(Anim a, uint16_t pal[16]) {
    First f;
    first_picture(a, &f, pal);
}

void kirby_still(uint8_t colour, bool ufo, StillKirby *k) {
    enum { WIDEST = 56, OUTSIDE = 100 }; // where the colours of RAINBOW on a small head are the furthest apart; the white band is not there
    _Static_assert(PAINT_ROWS <= sizeof k->pal / sizeof *k->pal, "all rows of a sheen");
    const PaintSheen *sheen = paint_sheen(colour);
    *k = (StillKirby){.rows = 1};
    if (sheen) {
        const uint32_t frame = sheen->around ? WIDEST : OUTSIDE;
        k->rows = sheen->rows;
        memcpy(k->pal, ufo ? sheen->ufo : sheen->body, (size_t)k->rows * sizeof *k->pal);
        for (int i = 0; i < 128; i++) k->row[i] = (uint8_t)paint_sheen_row(sheen, frame, i - STILL_AT, 0);
    } else if (paint_is_ours(colour)) {
        memcpy(k->pal[0], (ufo ? kPaintUfo : kPaintBody)[colour - PAINT_OURS], sizeof k->pal[0]);
    } else {
        sprite_palette((Anim){ufo ? 0x1A0 : 0x15, colour}, k->pal[0]);
    }
}

static void draw(Anim a, const uint16_t *pal, const StillKirby *still, Box clip, int x, int y) {
    static const uint8_t size[3][4][2] = {
        {{1, 1}, {2, 2}, {4, 4}, {8, 8}}, {{2, 1}, {4, 1}, {4, 2}, {8, 4}}, {{1, 2}, {1, 4}, {2, 4}, {4, 8}}};
    uint16_t own[16] = {0};
    First f;
    if (!first_picture(a, &f, own) || f.frame >> 28 || f.tile < 0) return;
    if (!pal) pal = own;
    uint32_t at = rd32(rd32(ANIMS + 4) + 4u * a.anim) + 12u * (uint32_t)f.frame;
    uint32_t oam = rd32(rd32(ANIMS + 8) + 4u * a.anim) + 6u * (rd16(at) & 0x3FFFu);
    int objects = rd16(at + 2), ox = (int16_t)rd16(at + 8), oy = (int16_t)rd16(at + 10);
    if (objects > 32) return;
    for (int o = objects - 1; o >= 0; o--) {
        unsigned a0 = rd16(oam + 6u * (unsigned)o), a1 = rd16(oam + 6u * (unsigned)o + 2), a2 = rd16(oam + 6u * (unsigned)o + 4);
        if (a0 >> 14 == 3) continue;
        const uint8_t *wh = size[a0 >> 14][a1 >> 14];
        int left = x - ox + ((int)(a1 & 0x1FF) ^ 0x100) - 0x100, top = y - oy + ((int)(a0 & 0xFF) ^ 0x80) - 0x80;
        for (int ty = 0; ty < wh[1]; ty++) {
            for (int tx = 0; tx < wh[0]; tx++) {
                int t = (int)(a2 & 0x3FF) + ty * wh[0] + tx;
                const uint8_t *px = t < f.tiles ? rom_span(rd32(ANIMS + 16) + 32u * (uint32_t)(f.tile + t), 32) : NULL;
                if (!px) continue;
                for (int i = 0; i < 64; i++) {
                    int v = px[i / 2] >> (i % 2 * 4) & 15, dx = tx * 8 + i % 8, dy = ty * 8 + i / 8;
                    if (a1 & 0x1000) dx = wh[0] * 8 - 1 - dx;
                    if (a1 & 0x2000) dy = wh[1] * 8 - 1 - dy;
                    dx += left, dy += top;
                    if (v && dx >= clip.x && dx < clip.x + clip.w && dy >= clip.y && dy < clip.y + clip.h)
                        atlas_put(dx, dy, still ? still->pal[still->row[(dx - x + dy - y + STILL_AT) & 127]][v] : pal[v]);
                }
            }
        }
    }
}

void sprite_draw(Anim a, const uint16_t *pal, Box clip, int x, int y) { draw(a, pal, NULL, clip, x, y); }
void sprite_draw_still(Anim a, const StillKirby *k, Box clip, int x, int y) { draw(a, NULL, k, clip, x, y); }

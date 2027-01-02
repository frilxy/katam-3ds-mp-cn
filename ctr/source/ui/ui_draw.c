// Pixels in the textures, which are kept in the layout of the graphics chip.
#include "ui_int.h"
#include <string.h>

static uint16_t *texels[DRAW_COUNT];
static Box clip = {0, 0, 512, 256};
#ifndef __3DS__
unsigned ui_count; // texels written, for the test
#endif
static const uint16_t wide[DRAW_COUNT] = {512, 512, 256, 512, 512};
const uint16_t ui_tex_w[UI_TEX_COUNT] = {512, 512, 256}, ui_tex_h[UI_TEX_COUNT] = {256, 256, 256};

void draw_use(uint16_t *const t[UI_TEX_COUNT], uint16_t *spare) {
    memcpy(texels, t, UI_TEX_COUNT * sizeof *t);
    texels[CLEAN_TOP] = spare, texels[CLEAN_LOW] = spare + 512 * 256;
}

void draw_only(int tex, uint16_t *to, Box b) { texels[tex] = to, clip = b; }

Box draw_cut(Box b) {
    int right = b.x + b.w < clip.x + clip.w ? b.x + b.w : clip.x + clip.w, bottom = b.y + b.h < clip.y + clip.h ? b.y + b.h : clip.y + clip.h;
    int x = b.x > clip.x ? b.x : clip.x, y = b.y > clip.y ? b.y : clip.y;
    return right > x && bottom > y ? (Box){x, y, right - x, bottom - y} : (Box){x, y, 0, 0};
}

static uint16_t *texel(int tex, int x, int y) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return texels[tex] + ((y >> 3) * (wide[tex] >> 3) + (x >> 3)) * 64 + spread[x & 7] + 2 * spread[y & 7];
}

static bool inside(int tex, int x, int y) { return x >= clip.x && y >= clip.y && x < clip.x + clip.w && y < clip.y + clip.h && x < wide[tex]; }

void put(int tex, int x, int y, uint16_t c) {
#ifndef __3DS__
    ui_count += inside(tex, x, y);
#endif
    if (inside(tex, x, y)) *texel(tex, x, y) = (uint16_t)(c << 11 | (c & 0x3E0) << 1 | (c >> 9 & 0x3E) | 1);
}

void put_row(int tex, int x, int y, const uint16_t *c, int n) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    const Box b = draw_cut((Box){x, y, n, 1});
    if (b.w <= 0 || b.x + b.w > wide[tex]) return;
#ifndef __3DS__
    ui_count += (unsigned)b.w;
#endif
    uint16_t *row = texel(tex, 0, y);
    c += b.x - x;
    for (int i = b.x; i < b.x + b.w; i++, c++) row[(i >> 3) * 64 + spread[i & 7]] = (uint16_t)(*c << 11 | (*c & 0x3E0) << 1 | (*c >> 9 & 0x3E) | 1);
}

void fill(int tex, Box b, uint16_t c) {
    b = draw_cut(b);
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++) put(tex, x, y, c);
}

void wipe(int tex, Box b) {
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++)
            if (inside(tex, x, y)) *texel(tex, x, y) = 0;
}

void blit(int tex, const Pic *p, Box from, int x, int y, const uint16_t *pal) {
    const Box b = draw_cut((Box){x, y, from.w, from.h});
    for (int j = b.y - y; j < b.y - y + b.h; j++)
        for (int i = b.x - x; i < b.x - x + b.w; i++) {
            uint8_t v = p->px[(from.y + j) * p->w + from.x + i];
            if (v) put(tex, x + i, y + j, pal[v]);
        }
}

// For pictures that often change their colours: colour numbers in the order of the texture, tile by tile.
void to_tiles(uint8_t *to, const Pic *p) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    for (int y = 0; y < p->h; y++)
        for (int x = 0; x < p->w; x++) to[(y / 8 * (p->w / 8) + x / 8) * 64 + spread[x & 7] + 2 * spread[y & 7]] = p->px[y * p->w + x];
}

void lay_tiles(int tex, Box b, const uint8_t *px, const uint16_t pal[16]) { // b on the borders of tiles; also the see-through parts
    uint16_t c[16] = {0};
    for (int i = 1; i < 16; i++) c[i] = (uint16_t)(pal[i] << 11 | (pal[i] & 0x3E0) << 1 | (pal[i] >> 9 & 0x3E) | 1);
#ifndef __3DS__
    ui_count += (unsigned)(b.w * b.h);
#endif
    for (int y = b.y; y < b.y + b.h; y += 8) {
        uint16_t *to = texel(tex, b.x, y);
        for (int i = 0; i < b.w * 8; i++) *to++ = c[*px++];
    }
}

void lay_tiles_rows(int tex, Box b, const uint8_t *px, const uint16_t (*pal)[16], int rows, const uint8_t *row, bool turned) {
    uint16_t c[16][16] = {{0}};
    for (int r = 0; r < rows; r++)
        for (int i = 1; i < 16; i++) c[r][i] = (uint16_t)(pal[r][i] << 11 | (pal[r][i] & 0x3E0) << 1 | (pal[r][i] >> 9 & 0x3E) | 1);
#ifndef __3DS__
    ui_count += (unsigned)(b.w * b.h);
#endif
    for (int y = 0; y < b.h; y += 8) {
        uint16_t *to = texel(tex, b.x, b.y + y);
        for (int x = 0; x < b.w; x += 8)
            for (int i = 0; i < 64; i++) {
                static const uint8_t across[4] = {0, 1, 0, 1}, down[4] = {0, 0, 1, 1};
                const int in = x + across[i & 3] + 2 * across[i >> 2 & 3] + 4 * across[i >> 4], dy = down[i & 3] + 2 * down[i >> 2 & 3] + 4 * down[i >> 4];
                *to++ = c[row[(turned ? b.w - 1 - in : in) + y + dy]][*px++];
            }
    }
}

// Repeat the column after the left cap. Taller menu rows keep both rims at their original thickness.
void stretch_bar(int tex, const Pic *p, int cap, int end, Box to, const uint16_t *pal) {
    enum { RIM = 4 };
    const Box b = draw_cut(to);
    for (int j = b.y - to.y; j < b.y - to.y + b.h; j++) {
        int v = j;
        if (to.h != p->h && j >= RIM)
            v = j >= to.h - RIM ? p->h - (to.h - j) : RIM + (j - RIM) * (p->h - 2 * RIM) / (to.h - 2 * RIM);
        for (int i = b.x - to.x; i < b.x - to.x + b.w; i++) {
            int u = i < cap ? i : i >= to.w - end ? p->w - (to.w - i) : cap;
            uint8_t c = p->px[v * p->w + u];
            if (c) put(tex, to.x + i, to.y + j, pal[c]);
        }
    }
}

// The same in both directions: sides, top and bottom as they are, the middle repeated.
void stretch_box(int tex, const Pic *p, int side, int top, int bottom, Box to, const uint16_t *pal) {
    const Box b = draw_cut(to);
    for (int j = b.y - to.y; j < b.y - to.y + b.h; j++) {
        int v = j < top ? j : j >= to.h - bottom ? p->h - (to.h - j) : top;
        for (int i = b.x - to.x; i < b.x - to.x + b.w; i++) {
            int u = i < side ? i : i >= to.w - side ? p->w - (to.w - i) : side;
            uint8_t c = p->px[v * p->w + u];
            if (c) put(tex, to.x + i, to.y + j, pal[c]);
        }
    }
}

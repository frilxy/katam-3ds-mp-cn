// Pixels in the textures, which are kept in the layout of the graphics chip.
#include "ui_int.h"
#include <string.h>

static uint16_t *texels[DRAW_COUNT];
static const uint16_t wide[DRAW_COUNT] = {512, 512, 256, 512, 512};
const uint16_t ui_tex_w[UI_TEX_COUNT] = {512, 512, 256}, ui_tex_h[UI_TEX_COUNT] = {256, 256, 256};

void draw_use(uint16_t *const t[UI_TEX_COUNT], uint16_t *spare) {
    memcpy(texels, t, UI_TEX_COUNT * sizeof *t);
    texels[CLEAN_TOP] = spare, texels[CLEAN_LOW] = spare + 512 * 256;
}

static uint16_t *texel(int tex, int x, int y) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return texels[tex] + ((y >> 3) * (wide[tex] >> 3) + (x >> 3)) * 64 + spread[x & 7] + 2 * spread[y & 7];
}

static bool inside(int tex, int x, int y) { return x >= 0 && y >= 0 && x < wide[tex] && y < 256; }

void put(int tex, int x, int y, uint16_t c) {
    if (inside(tex, x, y)) *texel(tex, x, y) = (uint16_t)(c << 11 | (c & 0x3E0) << 1 | (c >> 9 & 0x3E) | 1);
}

void fill(int tex, Box b, uint16_t c) {
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++) put(tex, x, y, c);
}

void wipe(int tex, Box b) {
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++)
            if (inside(tex, x, y)) *texel(tex, x, y) = 0;
}

void shade(int tex, Box b) {
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++)
            if (inside(tex, x, y)) *texel(tex, x, y) = (uint16_t)((*texel(tex, x, y) >> 1 & 0x7BDE) | 1);
}

void blit(int tex, const Pic *p, Box from, int x, int y, const uint16_t *pal) {
    for (int j = 0; j < from.h; j++)
        for (int i = 0; i < from.w; i++) {
            uint8_t v = p->px[(from.y + j) * p->w + from.x + i];
            if (v) put(tex, x + i, y + j, pal[v]);
        }
}

// Both ends as they are and the column after the left end repeated between them.
void stretch_bar(int tex, const Pic *p, int cap, int end, int x, int y, int w, const uint16_t *pal) {
    blit(tex, p, (Box){0, 0, cap, p->h}, x, y, pal);
    for (int i = cap; i < w - end; i++) blit(tex, p, (Box){cap, 0, 1, p->h}, x + i, y, pal);
    blit(tex, p, (Box){p->w - end, 0, end, p->h}, x + w - end, y, pal);
}

// The same in both directions: sides, top and bottom as they are, the middle repeated.
void stretch_box(int tex, const Pic *p, int side, int top, int bottom, Box to, const uint16_t *pal) {
    for (int j = 0; j < to.h; j++) {
        int v = j < top ? j : j >= to.h - bottom ? p->h - (to.h - j) : top;
        for (int i = 0; i < to.w; i++) {
            int u = i < side ? i : i >= to.w - side ? p->w - (to.w - i) : side;
            uint8_t c = p->px[v * p->w + u];
            if (c) put(tex, to.x + i, to.y + j, pal[c]);
        }
    }
}

#include "retry_cn.h"
#include "game_select_cn.h"
#include "zh.h"
#include <string.h>

// All three USA result menus use these 4bpp OBJ slots. The labels are
// assembled at runtime, so match their rendered tiles rather than ROM data.
enum { OBJ = 0x10000, AGAIN = 0x3a0, QUIT = 0x3b4, TILE = 32 };

static uint32_t signature(const uint8_t *p, int bytes) {
    uint32_t hash = 2166136261u;
    while (bytes--) hash = (hash ^ *p++) * 16777619u;
    return hash;
}

// The front tab overlaps the first four rows of the other label. Fit the
// entire rear caption into its nine visible rows (MSB on the left).
static const uint16_t small[6][9] = {
    {0x1ff, 0x010, 0x0fe, 0x092, 0x0fe, 0x092, 0x1ff, 0x082, 0x086}, // 再
    {0x010, 0x0fe, 0x054, 0x010, 0x1ff, 0x038, 0x054, 0x092, 0x111}, // 来
    {0, 0, 0, 0, 0x1ff}, // 一
    {0x110, 0x090, 0x03f, 0x049, 0x08a, 0x088, 0x114, 0x122, 0x041}, // 次
    {0x13e, 0x0a2, 0x03e, 0x1a2, 0x0be, 0x0aa, 0x0b1, 0x140, 0x03f}, // 退
    {0x010, 0x092, 0x092, 0x0fe, 0x010, 0x111, 0x111, 0x1ff, 0x101}, // 出
};

static void label(uint8_t *tiles, int quit, int front) {
    const char *s = quit ? "退出" : "再来一次";
    int count = quit ? 2 : 4, ink = quit ? 11 : 9;
    int size = front ? 12 : 9, step = front ? 12 : 11;
    int left = (quit ? 20 : 32) - count * step / 2;
    memset(tiles, 0, (quit ? 12 : 16) * TILE);
    for (int i = 0; i < count; i++, left += step) {
        const uint16_t *g = front ? zh_columns(s + 3*i, 3) : small[(quit ? 4 : 0) + i];
        if (!g) continue;
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                if (!((front ? g[x] >> y : g[y] >> (8-x)) & 1)) continue;
                int px = left+x, py = front ? y : y+4;
                // Two 32x16 objects for CONTINUE, 32x16 + 16x16 for QUIT.
                int width = quit && px >= 32 ? 2 : 4;
                int tile = px/32*8 + py/8*width + px%32/8;
                tiles[tile*TILE + py%8*4 + px%8/2] |= ink << ((px & 1)*4);
            }
        }
    }
}

const uint8_t *retry_cn_tiles(const uint8_t *vram, const uint16_t *oam) {
    const uint8_t *obj = vram + OBJ;
    if (obj[AGAIN*TILE] != 0x90 || obj[QUIT*TILE] != 0xb0) return vram;
    // Selection swaps the two labels between palette 13 (blinking) and 14.
    // During a swap the palettes change before the stacking order does.
    // The lower OAM index is still in front until the animation finishes.
    int again = 0, quit = 0, front = 0;
    for (int i = 0; i < 128; i++, oam += 4) {
        if ((oam[0] & 0xff00) != 0x4000 || (oam[1] >> 14) != 2) continue;
        int tile = oam[2] & 1023;
        if (tile != AGAIN && tile != QUIT) continue;
        if (!front) front = tile;
        if (tile == AGAIN) again = oam[2] >> 12;
        else quit = oam[2] >> 12;
    }
    if (!((again == 13 && quit == 14) || (again == 14 && quit == 13))) return vram;
    if (signature(obj + AGAIN*TILE, 16*TILE) != 0x0c1b01acu ||
        signature(obj + QUIT*TILE, 12*TILE) != 0xf84c0f96u) return vram;
    uint8_t *copy = game_select_cn_copy(vram);
    label(copy + OBJ + AGAIN*TILE, 0, front == AGAIN);
    label(copy + OBJ + QUIT*TILE, 1, front == QUIT);
    return copy;
}

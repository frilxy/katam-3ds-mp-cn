// What stands around the artwork of the game's own screens in the wide view: for each pixel a place in
// the same artwork, so that it goes on without a visible join. Made by test/screens_fill.js; numbers only.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { // the jobs in test/screens_fill.js; after a change: node port/ppu/test/screens_fill.js --table
    FILL_LAKE, FILL_SKY, FILL_TUNNEL, FILL_CLOUDS, FILL_MEADOW, FILL_AIR, FILL_GATE, FILL_END, FILL_WORLD, FILL_HACK, FILL_RIDE, FILL_FIGHT,
    FILL_AREA1, FILL_AREA9 = FILL_AREA1 + 8, FILLS
};

typedef struct {
    int16_t w, h, ox, oy;       // size of the canvas; where 0, 0 of the artwork is on it
    int16_t fx, fy, fw, fh;     // the part that is the artwork itself (piece 0): whole tiles; it may leave out some at the sides
    int16_t sx, sy, sw, sh;     // the artwork in its map, in pixels
    int16_t cx, cy;             // see PPU_FILL_ABOUT
    uint8_t wrapx, wrapy;       // the artwork goes round
    int16_t pieces, runs;       // how many of each
    // {how, dx, dy}: canvas pixel x, y shows x - dx, y - dy of the artwork. how: bit 0: that is mirrored,
    // bit 1: upside down, from bit 2 on, if not 0: beyond the artwork back into it, so many 16ths of a pixel for
    // each pixel; PPU_FILL_ABOUT: turned around cx, cy, dx and dy are cosine and sine;
    // PPU_FILL_DRAWN: not from the artwork, but drawn in palette number dx.
    const int16_t (*piece)[3];
    // Row by row: 0x8000 + n: n pixels with the same piece as above them; otherwise piece * 32 + n - 1.
    const uint16_t *run;
} PpuWideFill;
#define PPU_FILL_ABOUT 255
#define PPU_FILL_DRAWN 254

#ifdef __cplusplus
}
#endif

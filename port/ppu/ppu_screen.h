// Draws a screen without a room at 400x240: up to four backgrounds of tiles or one turned and
// enlarged background, windows, sprites, blending and fades. The painters are those of ppu_fast.c.
//
// Pure like ppu_wide.h: it only reads what it is given, VRAM and ROM. ppu_wide_screens.c decides
// what goes where; it takes sprites, palettes, registers and matrices from a PpuWideScene.
#pragma once
#include <stdint.h>
#include "ppu_wide.h"

#ifdef __cplusplus
extern "C" {
#endif

// One tile more than the picture needs at each side, so that lines can be shifted a little.
#define PPU_SCREEN_COLS 54
#define PPU_SCREEN_ROWS 31
#define PPU_SCREEN_SHIFT 15     // the most that a line can be shifted
#define PPU_SCREEN_NO_TILE 0xFFFF

typedef struct {
    uint16_t cell[PPU_SCREEN_ROWS][PPU_SCREEN_COLS]; // map entries, or PPU_SCREEN_NO_TILE
    uint8_t first[PPU_SCREEN_ROWS], end[PPU_SCREEN_ROWS]; // columns in use
    int x, y;                   // of the first cell: -23 to -16, and -7 to 0
    const int8_t *shift;        // for each line, to the right; or NULL
} PpuScreenTiles;

typedef struct {                // backgrounds 2 and 3 in mode 1 and 2
    int32_t x, y;               // what the corner of the picture shows, in 1/256 pixels
    int16_t pa, pb, pc, pd;
} PpuScreenTurned;

// A picture of palette numbers around the tiles of one background, in the same layer. 0: nothing there.
typedef struct {
    const uint8_t *px;          // w * h, both a power of two if it goes round
    int bg, w, h, x, y;         // where its corner is in the picture
    int round_x, round_y;
    int hole_x, hole_y, hole_w, hole_h; // the tiles stand here, on it: nothing is drawn
} PpuScreenFill;

typedef struct { int left, right, top, bottom; } PpuScreenWindow; // empty if right <= left

typedef struct {
    uint32_t layers;            // backgrounds to draw, bit 0 to 3
    uint32_t turned;            // those that use turned[] instead of tiles[]
    PpuScreenTiles tiles[4];
    PpuScreenFill fill;         // px: NULL if there is none
    PpuScreenTurned turn[2];    // backgrounds 2 and 3
    PpuScreenWindow window[2];  // used if they are on in register 0
    int compared;               // the caller compares finished pixels: the spare bit must not differ
} PpuScreen;

// scene: vram, io, pal, affine and the sprites are used. out: 4-byte aligned, stride: as for ppu_wide_lines().
void ppu_screen_draw(const PpuWideScene *scene, const PpuScreen *s, uint16_t *out, size_t stride);

#ifdef __cplusplus
}
#endif

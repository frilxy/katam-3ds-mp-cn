// For ppu_fast.h and ppu_wide.h.
#pragma once
#include <stdint.h>

// Sprites whose colours depend on where a pixel is: it takes them from one of up to 16 rows, and the row goes by
// (x - middle x) + (y - middle y), as they are on the screen, whatever way the sprite is turned. For the spray paints of
// port/core/paints.h, filled in by ppu_paints.c. Without any, nothing here is read and everything is as on the GBA.
#define PPU_SHEENS 4
#define PPU_SHEEN_NEAR 64
typedef struct {
    int16_t x, y;          // the middle. A sprite that belongs to something further away than PPU_SHEEN_NEAR has its own
    uint8_t set;           // which of the colours below
    uint16_t tile, tiles;  // only sprites with their first tile among these; tiles is 0 for all with that palette
    uint8_t row[256];      // by the distance + 128
} PpuSheen;
typedef struct {
    int count, sets;
    PpuSheen sheen[PPU_SHEENS];
    uint8_t bank[PPU_SHEENS];           // of each set: the sprite palette that it stands for
    uint8_t rows[PPU_SHEENS];           // in use
    uint16_t pal[PPU_SHEENS][16][16];   // BGR555. Row 0 is the palette itself
} PpuSheens;

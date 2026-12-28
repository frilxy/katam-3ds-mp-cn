// The game drawn at 400x240 in original pixel size.
//
// Not a screen of the GBA any more: the room comes straight from the unpacked room map, sprites
// have real coordinates, and the background is enlarged to cover the larger picture. Tiles,
// palettes, priorities, blending and fades are the GBA's, painted by the code of ppu_fast.c.
//
// Pure like ppu_fast.h: draws a PpuWideScene, which ppu_wide_game.c fills from the game.
// Once a scene is built, drawing it only reads the scene, VRAM and ROM. So several cores can
// share the lines, or another core can draw all of them while VRAM stays unchanged; see
// ppu_capture.h, ways A and B.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "ppu_sheen.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PPU_WIDE_W 400
#define PPU_WIDE_H 240
#define PPU_WIDE_SPRITES 256
#define PPU_WIDE_ARENA 0x6000 // tiles that VRAM does not have

// A layer of tiles that is as large as the picture: background 1 (display) and 3 (room).
#define PPU_WIDE_ROWS 31
#define PPU_WIDE_COLS 51
typedef struct {
    uint16_t cell[PPU_WIDE_ROWS][PPU_WIDE_COLS + 1];
    uint8_t first[PPU_WIDE_ROWS], end[PPU_WIDE_ROWS]; // columns in use
    uint8_t fine_x, fine_y;                           // 0 to 7
} PpuWideTiles;

// Tiles of background 3 as colours, kept from one picture to the next. All zero at first. Every tile in
// the picture is compared with VRAM and its palette in ppu_wide_begin, which needs no help from outside.
#define PPU_WIDE_KEPT 1600 // more than there are cells
typedef struct {
    uint32_t now, next;
    uint32_t bank[16];                  // when the palettes last changed
    uint16_t pal[256];
    uint16_t cell[PPU_WIDE_KEPT];       // map entry of each kept tile
    uint16_t lines[PPU_WIDE_KEPT];      // full lines in bits 0 to 7, empty ones in 8 to 15
    uint32_t seen[PPU_WIDE_KEPT], colours[PPU_WIDE_KEPT]; // when it was last used, and its palette's bank[]
    uint32_t from[PPU_WIDE_KEPT][8];
    uint16_t pixel[PPU_WIDE_KEPT][64] __attribute__((aligned(32)));
    uint16_t slot[0x10000];             // for each map entry
} PpuWideTileCache;

// Background 0, behind everything.
enum { PPU_FAR_1_1, PPU_FAR_3_2, PPU_FAR_5_3 }; // enlargement
enum { PPU_FAR_MIRROR_X = 1, PPU_FAR_MIRROR_Y = 2 }; // every second copy is mirrored
// Rows of it that are drawn already. The caller starts with zeroes and version 1, raises version
// when tiles, map, palette or enlargement change (1 to 65535, then start again), and turn, 0 to
// PPU_WIDE_CACHE_TURNS - 1,
// for each picture: a missing row is added when its turn comes, and none with
// PPU_WIDE_CACHE_TURNS itself. Cores that share the lines of a
// picture write different rows.
#define PPU_WIDE_CACHE_W 624
#define PPU_WIDE_CACHE_H 256
#define PPU_WIDE_CACHE_TURNS 16
typedef struct {
    uint32_t version, turn;
    uint32_t key[PPU_WIDE_CACHE_H];
    uint16_t row[PPU_WIDE_CACHE_H][8 + PPU_WIDE_CACHE_W + 24];
} PpuWideFarCache;
typedef struct {
    const uint16_t *map; // w * h cells, repeated in both directions
    uint16_t w, h;
    uint16_t add;        // to every cell
    uint8_t scale, flags;
    uint32_t x, y;       // of the picture's corner, in enlarged pixels
    PpuWideFarCache *cache; // may be NULL
    uint32_t cache_w;    // length of its rows, even: the enlarged artwork from its left edge
} PpuWideFar;

// Like an OAM entry, but with a position of its own and its own tiles.
typedef struct {
    int16_t x, y;           // top left
    uint16_t a0, a1, a2;    // as in OAM; the positions in a0 and a1 are ignored
    uint16_t tile_count;
    const uint8_t *tiles;   // tile 0 of the numbering in a2
    int16_t middle_x, middle_y; // where the whole figure is, for PpuSheen
} PpuWideSprite;

typedef struct PpuWideScene {
    const uint8_t *vram;
    uint16_t io[44];        // I/O registers 0x00 to 0x57, the same for all lines
    uint16_t pal[512];
    int16_t affine[32][4];
    const PpuSheens *sheens; // may be NULL
    PpuWideTiles room, front;
    PpuWideFar far;
    PpuWideTileCache *tiles; // may be NULL
    int sprites;
    PpuWideSprite sprite[PPU_WIDE_SPRITES]; // the first one is in front
    uint32_t arena_used;
    uint32_t arena[PPU_WIDE_ARENA / 4];
} PpuWideScene;

typedef struct PpuWideFrame PpuWideFrame;
typedef struct PpuWideWork PpuWideWork;
extern const size_t ppu_wide_frame_size, ppu_wide_work_size; // both need 8-byte alignment
#define PPU_WIDE_FRAME_MAX 36864
#define PPU_WIDE_WORK_MAX 16384

// Once per picture. The scene must stay as it is until the last line is drawn.
void ppu_wide_begin(PpuWideFrame *f, const PpuWideScene *s);
// Once per picture on each core that draws, with its own work.
void ppu_wide_work_begin(PpuWideWork *w, const PpuWideFrame *f);
// Lines y0 to y1 - 1, to out + y * stride (in pixels, even). out: 4-byte aligned. With a stride of 424 or more, what lies
// behind the 400 pixels of a line is written over.
void ppu_wide_lines(PpuWideWork *w, const PpuWideFrame *f, int y0, int y1, uint16_t *out, size_t stride);

#ifdef __cplusplus
}
#endif

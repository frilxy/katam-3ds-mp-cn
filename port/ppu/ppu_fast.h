// Fast software renderer for GBA graphics (modes 0 to 2, all sprites).
//
// Pure: a line of pixels depends only on VRAM, palette, OAM and one PpuLine. Nothing is read
// from fixed addresses, there are no globals, and nothing the game can see is written. The
// scanline side effects (VCOUNT, DISPSTAT, HBlank DMA, interrupts) live in ppu_port.c.
//
// Pixel-identical to katam-port's platform/ppu.c unless PPU_FIX_* flags are set.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "ppu_sheen.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PPU_WIDE // ppu_wide.c sets its own
#define PPU_W 240
#define PPU_H 160
#define PPU_SPRITES 128
#define PPU_SPARE 8 // spare pixels after a line
#define PPU_EDGE 0 // spare pixels at each end of a deep line
#else
#define PPU_EDGE 8
#endif
#define PPU_VRAM_SIZE 0x18000

// Output format, chosen when compiling.
//
// RGBA5551 (default): R in bits 15-11, G 10-6, B 5-1, bit 0 = 1. It is GPU_RGBA5551 /
// GX_TRANSFER_FMT_RGB5A1 / GSP_RGB5_A1_OES, so the picture goes to the GPU as it is. It keeps
// exactly the GBA's 5 bits per channel; RGB565 would add a green bit that has no source.
// The spare bit also serves as a marker while a line is being blended.
//
// BGR555: the GBA's own order, bit 15 = 0. For the tests; the app uses RGBX5551, see COLOURS in port/ctr/Makefile.
#define PPU_FMT_RGBA5551 0
#define PPU_FMT_BGR555 1
// RGBX5551: as RGBA5551, but bit 0 is only the marker and may stay in the finished picture. For a texture that is drawn without its alpha.
#define PPU_FMT_RGBX5551 2
#ifndef PPU_FORMAT
#define PPU_FORMAT PPU_FMT_RGBA5551
#endif

// Everything that can differ between two scanlines, 104 bytes.
typedef struct {
    uint16_t io[44];   // I/O registers 0x00 to 0x57, index = offset / 2
    int32_t ax[2];     // internal X and Y of BG2 and BG3 on this line, 20.8 fixed point
    int32_t ay[2];
} PpuLine;

// Corrections of the reference towards real GBA behaviour. Off by default.
enum {
    PPU_FIX_BACKDROP_FADE = 1, // BLDCNT bit 5: the backdrop fades with everything else
    PPU_FIX_OBJ_TILE_WRAP = 2, // sprite tile numbers wrap at 1024 instead of vanishing
    PPU_FIX_OBJ_Y_WRAP = 4,    // 128-line sprites below y = 128 come back in at the top
};

typedef struct {
    int16_t x, y;       // top left of the box on screen
    uint8_t w, h;       // sprite size in pixels
    uint8_t box_w, box_h; // twice that for double-size affine sprites
    uint16_t attr;      // what a pixel of this sprite looks like in the sprite line
    uint16_t tile;
    uint8_t mode, affine, is256, flip; // flip: 1 = horizontal, 2 = vertical
    int16_t pa, pb, pc, pd;
    int16_t sheen_x, sheen_y; // its middle
    uint8_t sheen;      // number in PpuSheens + 1, or 0
#ifdef PPU_WIDE
    const uint8_t *tiles; // tile 0 of this sprite's numbering
    uint32_t tile_count;
#endif
} PpuSprite;

// Built once per picture, then only read, so several cores can share it.
typedef struct {
    const uint8_t *vram; // 4-byte aligned. Must not change until the last line is drawn
    uint32_t fix;
    uint16_t pal[512];   // output format, marker bit clear
    uint32_t line_sprites[PPU_H][PPU_SPRITES / 32]; // bit i = sprite i covers this line
    PpuSprite sprite[PPU_SPRITES];
    const PpuSheens *sheens;         // NULL: none, and the next two are not set
    uint8_t sheen_set[16];           // by sprite palette
    uint16_t sheen_pal[PPU_SHEENS][256]; // output format: row * 16 + colour
#ifdef PPU_WIDE
    uint32_t layers; // backgrounds that can be drawn
    const struct PpuWideScene *scene;
    int keeps;               // the room is drawn from the tiles kept in sRoom, see ppu_wide_bg.h
    // Only for the painters of version 9, which the tests wide_fuzz.sh and screens_fuzz.sh build with this header.
    uint16_t kept[31][51];
    int16_t open[31][2 * PPU_WIDE_SPANS];
    uint8_t opens[31];
#endif
} PpuFrame;

// Scratch memory for one line at a time. One per core.
typedef struct {
    // Lines have room for a tile past each edge.
    uint16_t line[2][8 + PPU_W + PPU_SPARE];
    uint32_t deep[2][PPU_EDGE + PPU_W + PPU_EDGE];
    uint16_t obj[8 + PPU_W + 8];
    uint8_t obj_window[8 + PPU_W + 8];
    uint16_t fade_pal[2][512];
    uint16_t mark_pal[512];
    const PpuFrame *pal_owner;
    uint32_t fade_key;
#ifdef PPU_WIDE
    uint16_t far_line[8 + PPU_W + PPU_SPARE]; // the background, without fade or marker
    uint16_t far_row[2][656];         // two rows of it, enlarged sideways
    uint16_t far_mix[648];
    uint32_t far_key[2], far_from[2];
    int far_count[2];
    uint16_t far_filled[256];         // its palette, transparent colours replaced
    uint32_t far_filled_key;
    int between;                      // the lines before and after are drawn by the same core
#endif
} PpuWork;

// vram: 96 KB. pal, oam: 512 half-words each. pal and oam are not needed after this returns.
void ppu_begin(PpuFrame *f, const void *vram, const uint16_t *pal, const uint16_t *oam, uint32_t fix);

// After ppu_begin(), if there are any. They must stay until the last line is drawn.
void ppu_begin_sheens(PpuFrame *f, const PpuSheens *sheens);

// Call before the first line of each picture, on the core that owns w.
void ppu_work_begin(PpuWork *w, const PpuFrame *f);

// Draw line y (0 to 159). out: 240 pixels, 4-byte aligned. Returns 1 if the line asks for a
// bitmap mode (3 to 7), which draws sprites only, as the reference does.
int ppu_line(PpuWork *w, const PpuFrame *f, const PpuLine *l, int y, uint16_t *out);

// Draw lines y0 to y1 - 1 to out + y * stride (stride in pixels, even).
int ppu_lines(PpuWork *w, const PpuFrame *f, const PpuLine lines[PPU_H], int y0, int y1,
              uint16_t *out, size_t stride);

#ifdef __cplusplus
}
#endif

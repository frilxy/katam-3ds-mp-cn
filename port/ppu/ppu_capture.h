// One frame's picture inputs, recorded by the scanline loop and drawn afterwards.
//
// Why this is possible: the scanline loop must run in order on the simulation core, because
// HBlank DMA and interrupts are simulation. But all it can change between two lines, in this
// game, is I/O registers. So the loop only records 104 bytes a line, and the pixels can be
// made later, in any order, on any core.
//
// What drawing reads, and who writes it next:
//   lines, palette, OAM   copied here: 160 * 104 + 2048 bytes = 18.3 KB
//   VRAM (96 KB)          not copied. The game writes it again in the VBlank right after the loop
//
// Ways to draw, none of which adds a frame of latency:
//   A. Split and join. After the loop, this core draws some lines and another core the rest;
//      both finish before VBlank starts. VRAM is only read meanwhile, so no copy.
//   B. In the background. Another core draws while this one goes on with VBlank and the game
//      logic. VRAM must then be frozen: either copy it (ppu_capture_freeze_vram), or point
//      `vram` at a rollback snapshot taken at this moment, which costs nothing extra. The
//      picture must be finished before it is shown, not before the next frame starts.
#pragma once
#include "ppu_fast.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    PpuLine line[PPU_H];
    uint16_t pal[512], oam[512];
    const uint8_t *vram;
    int same; // PPU_LINES_*: what the lines after the first hold
    const PpuSheens *sheens; // of paints that move, or NULL
} PpuCapture;

enum {
    PPU_LINES_OWN = 0,    // every line its own values
    PPU_LINES_SAME = 1,   // all are as the first one, and only that one is filled in
    PPU_LINES_FILLED = 2, // all are as the first one
};

// io: the GBA I/O block (at least 0x58 bytes, 4-byte aligned). dispcnt replaces register 0.
void ppu_capture_line(PpuLine *l, const volatile void *io, uint16_t dispcnt, const int32_t ax[2], const int32_t ay[2]);

// Fills in the lines that ppu_capture_line() did not have to, for whoever reads more than the first.
void ppu_capture_fill(PpuCapture *c);

// Copies palette and OAM, and points at the live VRAM.
void ppu_capture_memory(PpuCapture *c, const void *vram, const void *pal, const void *oam);

// For way B without a snapshot: copy VRAM to buf (96 KB, 4-byte aligned) and use that.
void ppu_capture_freeze_vram(PpuCapture *c, void *buf);

// Draw a whole capture on this core.
int ppu_capture_draw(const PpuCapture *c, PpuFrame *f, PpuWork *w, uint32_t fix, uint16_t *out, size_t stride);

#ifdef __cplusplus
}
#endif

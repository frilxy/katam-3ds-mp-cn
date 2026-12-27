// What ppu_port.c offers on top of the functions of platform/ppu.c that it replaces.
#pragma once
#include "ppu_capture.h"

#ifdef __cplusplus
extern "C" {
#endif

// Where PortRenderFrame draws: 240x160 in PPU_FORMAT, stride in pixels (240 or 256).
// NULL (the default) uses a buffer inside ppu_port.c.
void PpuPortSetOutput(uint16_t *out, size_t stride);
const uint16_t *PpuPortPicture(size_t *stride);

// Called right after the scanline loop and before VBlank changes VRAM. Return 1 if the frame is
// taken care of: drawn at once (way A in ppu_capture.h), or with VRAM frozen and handed to
// another core (way B). Return 0 to have it drawn here as usual. The capture is reused by the
// next frame that is drawn. Not called for a frame that had to be drawn line by line.
// When all lines are the same (c->same), only the first is there: ppu_capture_fill() makes the others.
typedef int PpuPortDraw(PpuCapture *c, void *user);
void PpuPortSetDraw(PpuPortDraw *draw, void *user);

// Called at the end of every PortRenderFrame(), also when nothing is drawn.
void PpuPortSetEnd(void (*end)(void));

void PpuPortSetFixes(uint32_t fix); // PPU_FIX_*

// The last captured frame, for ppu_bench(). NULL before the first one.
const PpuCapture *PpuPortCapture(void);

// Frames drawn from a capture, and line by line because memory could change during the picture.
void PpuPortCounts(uint32_t *captured, uint32_t *immediate);

#ifdef __cplusplus
}
#endif

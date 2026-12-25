// The ARM side of armsim: draws one frame whose inputs the host has put at fixed addresses.
#include "../ppu_capture.h"
#include "sim_map.h"

int sim_entry(void) {
    ppu_begin((PpuFrame *)SIM_FRAME, (const void *)SIM_VRAM, (const uint16_t *)SIM_PAL, (const uint16_t *)SIM_OAM, 0);
    ppu_work_begin((PpuWork *)SIM_WORK, (const PpuFrame *)SIM_FRAME);
    return ppu_lines((PpuWork *)SIM_WORK, (const PpuFrame *)SIM_FRAME, (const PpuLine *)SIM_LINES, 0, PPU_H,
                     (uint16_t *)SIM_OUT, PPU_W);
}

void *memset(void *d, int c, size_t n) {
    uint32_t v = (uint32_t)(c & 255) * 0x01010101u;
    uint32_t *p = d;
    for (; n >= 4; n -= 4) *p++ = v;
    for (uint8_t *b = (uint8_t *)p; n; n--) *b++ = (uint8_t)c;
    return d;
}

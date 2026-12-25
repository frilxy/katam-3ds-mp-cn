// The ARM side of armsim -wide: draws one recorded scene.
#include "../ppu_wide.h"
#include "sim_map.h"

int sim_entry(void) {
    PpuWideFrame *f = (PpuWideFrame *)SIM_WIDE_FRAME;
    PpuWideWork *w = (PpuWideWork *)SIM_WIDE_WORK;
    PpuWideScene *s = *(PpuWideScene **)SIM_WIDE;
    s->far.cache = NULL; // not in the file; -frame has one
    ppu_wide_begin(f, s);
    ppu_wide_work_begin(w, f);
    ppu_wide_lines(w, f, 0, PPU_WIDE_H, (uint16_t *)SIM_WIDE_OUT, PPU_WIDE_W);
    return 0;
}

void *memset(void *d, int c, size_t n) {
    uint32_t v = (uint32_t)(c & 255) * 0x01010101u;
    uint32_t *p = d;
    for (; n >= 4; n -= 4) *p++ = v;
    for (uint8_t *b = (uint8_t *)p; n; n--) *b++ = (uint8_t)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n) {
    uint32_t *p = d;
    const uint32_t *q = s;
    for (; n >= 4; n -= 4) *p++ = *q++;
    for (uint8_t *b = (uint8_t *)p, *a = (uint8_t *)q; n; n--) *b++ = *a++;
    return d;
}

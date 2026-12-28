// See ppu_capture.h.
#include "ppu_capture.h"

#include <string.h>

typedef uint32_t __attribute__((may_alias)) Word;

void ppu_capture_line(PpuLine *l, const volatile void *io, uint16_t dispcnt, const int32_t ax[2], const int32_t ay[2]) {
    const volatile Word *s = io;
    Word *d = (Word *)(void *)l->io;
    for (int i = 0; i < 22; i++) d[i] = s[i];
    l->io[0] = dispcnt;
    l->ax[0] = ax[0];
    l->ax[1] = ax[1];
    l->ay[0] = ay[0];
    l->ay[1] = ay[1];
}

void ppu_capture_fill(PpuCapture *c) {
    if (c->same != PPU_LINES_SAME) return;
    c->same = PPU_LINES_FILLED;
    for (int y = 1; y < PPU_H; y++) {
        c->line[y] = c->line[y - 1];
        c->line[y].io[3] = (uint16_t)y; // VCOUNT
        for (int b = 0; b < 2; b++) {
            c->line[y].ax[b] += (int16_t)c->line[y].io[17 + b * 8]; // what the affine backgrounds move by
            c->line[y].ay[b] += (int16_t)c->line[y].io[19 + b * 8];
        }
    }
}

void ppu_capture_memory(PpuCapture *c, const void *vram, const void *pal, const void *oam) {
    memcpy(c->pal, pal, sizeof c->pal);
    memcpy(c->oam, oam, sizeof c->oam);
    c->vram = vram;
    c->sheens = NULL;
}

void ppu_capture_freeze_vram(PpuCapture *c, void *buf) {
    memcpy(buf, c->vram, PPU_VRAM_SIZE);
    c->vram = buf;
}

int ppu_capture_draw(const PpuCapture *c, PpuFrame *f, PpuWork *w, uint32_t fix, uint16_t *out, size_t stride) {
    ppu_begin(f, c->vram, c->pal, c->oam, fix);
    if (c->sheens) ppu_begin_sheens(f, c->sheens);
    ppu_work_begin(w, f);
    return ppu_lines(w, f, c->line, 0, PPU_H, out, stride);
}

// See ppu_wide.h. The painters are those of ppu_fast.c, compiled for the larger picture.
#include "ppu_wide.h"

#define PPU_WIDE 1
#define PPU_W PPU_WIDE_W
#define PPU_H PPU_WIDE_H
#define PPU_SPRITES PPU_WIDE_SPRITES
#define PPU_WIDE_SPANS 6
#define PPU_SPARE 16 // a double step of the background can end 10 pixels past the edge
// Names of its own, next to those of the classic picture.
#define ppu_begin wide_unused_begin
#define ppu_work_begin wide_work_begin
#define ppu_line wide_line
#define ppu_lines wide_lines
#include "ppu_fast.c"

struct PpuWideFrame { PpuFrame f; PpuLine line; };
struct PpuWideWork { PpuWork w; };
const size_t ppu_wide_frame_size = sizeof(PpuWideFrame), ppu_wide_work_size = sizeof(PpuWideWork);
_Static_assert(sizeof(PpuWideFrame) <= PPU_WIDE_FRAME_MAX, "PPU_WIDE_FRAME_MAX");
_Static_assert(sizeof(PpuWideWork) <= PPU_WIDE_WORK_MAX, "PPU_WIDE_WORK_MAX");

static void take_sprite(PpuFrame *f, int i, const PpuWideSprite *in, const int16_t affine[32][4]) {
    PpuSprite *s = &f->sprite[i];
    uint32_t mode = in->a0 >> 10 & 3, shape = in->a0 >> 14, size = in->a1 >> 14;
    int turned = in->a0 >> 8 & 1, twice = in->a0 >> 9 & 1;
    if ((!turned && twice) || mode >= 2) return;
    s->x = in->x;
    s->y = in->y;
    s->w = obj_w[shape][size];
    s->h = obj_h[shape][size];
    s->box_w = (uint8_t)(s->w << (turned & twice));
    s->box_h = (uint8_t)(s->h << (turned & twice));
    if (s->x + s->box_w <= 0 || s->x >= PPU_W) return;
    s->tile = in->a2 & 0x3FF;
    s->mode = (uint8_t)mode;
    s->affine = (uint8_t)turned;
    s->is256 = in->a0 >> 13 & 1;
    s->flip = turned ? 0 : in->a1 >> 12 & 3;
    s->attr = (uint16_t)(OBJ_SOLID | (in->a2 >> 10 & 3) << OBJ_PRIO_SHIFT | (mode == 1 ? OBJ_SEMI : 0) |
                         (s->is256 ? 0 : (in->a2 >> 12) << 4));
    s->tiles = in->tiles;
    s->tile_count = in->tile_count;
    if (turned) {
        const int16_t *m = affine[in->a1 >> 9 & 31];
        s->pa = m[0];
        s->pb = m[1];
        s->pc = m[2];
        s->pd = m[3];
    }
    add_lines(f, i, s->y, s->y + s->box_h);
}

void ppu_wide_begin(PpuWideFrame *wf, const PpuWideScene *s) {
    PpuFrame *f = &wf->f;
    f->vram = s->vram;
    f->fix = 0;
    f->scene = s;
    f->layers = FAR_LAYER | 2 | 8;
    for (int i = 0; i < 512; i++) f->pal[i] = (uint16_t)encode(s->pal[i]);
    memset(f->line_sprites, 0, sizeof f->line_sprites);
    for (int i = 0; i < s->sprites; i++) take_sprite(f, i, &s->sprite[i], s->affine);
    f->keeps = keep_room(f, s);
    memset(&wf->line, 0, sizeof wf->line);
    memcpy(wf->line.io, s->io, sizeof wf->line.io);
    wf->line.io[R_DISPCNT] &= 0x1FF8; // mode 0, no windows
}

void ppu_wide_work_begin(PpuWideWork *w, const PpuWideFrame *f) {
    w->w.far_key[0] = w->w.far_key[1] = w->w.far_filled_key = ~0u;
    wide_work_begin(&w->w, &f->f);
}

void ppu_wide_lines(PpuWideWork *w, const PpuWideFrame *f, int y0, int y1, uint16_t *out, size_t stride) {
    for (int y = y0; y < y1; y++) {
        w->w.between = stride == PPU_W && y > y0 && y < y1 - 1;
        wide_line(&w->w, &f->f, &f->line, y, out + (size_t)y * stride);
    }
}

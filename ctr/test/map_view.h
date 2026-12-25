// Draws the map's list into a picture on the host, the way the console does it.
#pragma once
#include "../source/map/map.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t px[240][320][3];
} Picture;

static uint16_t view_back[MAP_BACK_W * MAP_BACK_H], view_atlas[MAP_ATLAS_W * MAP_ATLAS_H];
static unsigned view_errors; // quads that leave their texture

static uint16_t view_texel(int from, int u, int v) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    int w = from == MAP_TEX_BACK ? MAP_BACK_W : MAP_ATLAS_W;
    const uint16_t *p = from == MAP_TEX_BACK ? view_back : view_atlas;
    return p[(v / 8 * (w / 8) + u / 8) * 64 + z[u & 7] + 2 * z[v & 7]];
}

// keep: which quads to draw, NULL = all
static void view_draw(Picture *out, const MapDrawList *l, bool (*keep)(const MapQuad *)) {
    for (int i = 0; i < l->count; i++) {
        const MapQuad *q = &l->quads[i];
        if (keep && !keep(q)) continue;
        int tw = q->tex == MAP_TEX_BACK ? MAP_BACK_W : MAP_ATLAS_W;
        if (q->tex != MAP_PLAIN && (q->tex >= MAP_TEX_COUNT || q->u + q->w > tw || q->v + q->h > 256)) {
            view_errors++;
            continue;
        }
        for (int y = 0; y < q->h; y++) {
            for (int x = 0; x < q->w; x++) {
                int sx = q->x + x, sy = q->y + y, a = 255, c[3];
                if (sx < 0 || sx >= 320 || sy < 0 || sy >= 240) continue;
                if (q->tex == MAP_PLAIN) {
                    a = (int)(q->rgba >> 24);
                    for (int k = 0; k < 3; k++) c[k] = q->rgba >> 8 * k & 255;
                } else {
                    uint16_t c16 = view_texel(q->tex, q->u + (q->flip & MAP_FLIP_X ? q->w - 1 - x : x),
                                            q->v + (q->flip & MAP_FLIP_Y ? q->h - 1 - y : y));
                    if (!(c16 & 1)) continue;
                    for (int k = 0; k < 3; k++) c[k] = (c16 >> (11 - 5 * k) & 31) * 255 / 31;
                }
                for (int k = 0; k < 3; k++) out->px[sy][sx][k] = (uint8_t)((out->px[sy][sx][k] * (255 - a) + c[k] * a) / 255);
            }
        }
    }
}

#ifndef __3DS__
static void view_save(const char *file, const uint8_t *rgb, int w, int h) {
    FILE *f = fopen(file, "wb");
    if (!f) exit(1);
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgb, 3, (size_t)(w * h), f);
    fclose(f);
}
#endif

// See ppu_paints.h.
#include <string.h>

#include "global.h"
#include "kirby.h"
#include "main.h"
#include "port/port.h"
#include "port/backend.h"
#include "core/paints.h"
#include "ppu_paints.h"
#include "ppu_wide_game.h"

#define NOWHERE -0x4000 // too far from everything: each sprite has its own middle

u32 PortPaintRoomTiles(void);

static PpuSheens sSheens;
static s8 sOfSlot[4]; // which sheen the Kirby in this slot has, or -1

// Does this palette hold one of the four? Entries 9 and on may belong to an ability.
static int Worn(const u16 *pal, bool32 *ufo)
{
    static const u8 kMoving[] = { PAINT_RAINBOW, PAINT_GOLD, PAINT_SILVER, PAINT_CRYSTAL };
    u32 i;

    for (i = 0; i < ARRAY_COUNT(kMoving); i++) {
        int n = kMoving[i] - PAINT_OURS;

        if (pal[3] != kPaintBody[n][3])
            continue; // the same for both
        if (!memcmp(pal + 2, kPaintBody[n] + 2, 7 * sizeof *pal))
            return *ufo = FALSE, kMoving[i];
        if (!memcmp(pal + 2, kPaintUfo[n] + 2, 7 * sizeof *pal))
            return *ufo = TRUE, kMoving[i];
    }
    return 0;
}

// The game's palette effects add a number to each channel of all colours, and cut it off at both ends. The 15 pairs of
// before and after tell the numbers. FALSE: something else has happened.
static bool32 Explained(const u16 *from, const u16 *to, u8 map[3][32])
{
    int k, i, v;

    for (k = 0; k < 3; k++) {
        int low = 31, high = 0, add = 0;
        bool32 inside = FALSE;

#define CHANNEL(c) ((c) >> k * 5 & 31)
        for (i = 1; i < 16; i++) {
            v = CHANNEL(to[i]);
            low = min(low, v);
            high = max(high, v);
        }
        for (i = 1; i < 16 && !inside; i++) {
            int d = CHANNEL(to[i]) - CHANNEL(from[i]);

            inside = CHANNEL(to[i]) > low && CHANNEL(to[i]) < high;
            if (inside || (d < 0 ? -d : d) > (add < 0 ? -add : add))
                add = d;
        }
        for (v = 0; v < 32; v++)
            map[k][v] = min(max(v + add, low), high);
        for (i = 1; i < 16; i++)
            if (map[k][CHANNEL(from[i])] != CHANNEL(to[i]))
                return FALSE;
#undef CHANNEL
    }
    return TRUE;
}

static PpuSheen *Sheen(const PaintSheen *s, int set, int first)
{
    PpuSheen *g = &sSheens.sheen[sSheens.count++];
    int from = paint_sheen_from(s, PortFrameNumber()), i, n;

    g->x = g->y = NOWHERE;
    g->set = set;
    g->tile = g->tiles = 0;
    if (s->around) {
        n = ((-128 - from) % s->width + s->width) % s->width;
        for (i = 0; i < 256; i++) {
            g->row[i] = first + s->band[n];
            if (++n == s->width)
                n = 0;
        }
    } else {
        memset(g->row, first, sizeof g->row);
        for (i = 0; i < s->width; i++)
            if ((unsigned)(from + i + 128) < 256)
                g->row[from + i + 128] = first + s->band[i];
    }
    return g;
}

static void Body(PpuCapture *c, int bank, bool in_play)
{
    const u16 *from = (const u16 *)&gSourcePalettes + 0x100 + bank * 16;
    u16 *to = &c->pal[256 + bank * 16], still[16], now[16];
    const u16 *first;
    const PaintSheen *s;
    bool32 ufo, plain = TRUE;
    int paint = Worn(to, &ufo), r, i, k;
    u8 map[3][32];

    if (paint) {
        from = to;
    } else {
        paint = Worn(from, &ufo);
        plain = FALSE;
        if (!paint || !Explained(from, to, map))
            return;
    }
#define SHOWN(v) (plain ? (v) : map[0][(v) & 31] | map[1][(v) >> 5 & 31] << 5 | map[2][(v) >> 10 & 31] << 10)
    memcpy(still, from, sizeof still);
    first = (ufo ? kPaintUfo : kPaintBody)[paint - PAINT_OURS];
    s = paint_sheen(paint);
    if (!s) {
        paint_colours(paint, PortFrameNumber(), ufo, now);
        for (i = 2; i < 16; i++)
            if (still[i] == first[i])
                to[i] = SHOWN(now[i]);
        return;
    }
    if (sSheens.sets == PPU_SHEENS || sSheens.count == PPU_SHEENS)
        return;
    k = sSheens.sets++;
    sSheens.bank[k] = bank;
    sSheens.rows[k] = s->rows;
    for (r = 0; r < s->rows; r++) {
        const u16 *row = (ufo ? s->ufo : s->body)[r];

        for (i = 0; i < 16; i++)
            sSheens.pal[k][r][i] = r && i > 1 && still[i] == first[i] ? SHOWN(row[i]) : to[i];
    }
#undef SHOWN
    if (in_play && bank < 4)
        sOfSlot[bank] = sSheens.count;
    Sheen(s, k, 0);
}

// The cans in the Collection Room. RAINBOW and CRYSTAL share a palette with GOLD and SILVER, and are known by their tiles.
static void Cans(PpuCapture *c, u32 tiles)
{
    enum { BANK = 15 };
    static const u8 kKind[] = { PAINT_GOLD, PAINT_SILVER };
    u16 *pal = &c->pal[256 + BANK * 16], now[16];
    int i, k, n, r, rows = 0;

    if (memcmp(pal, kPaintCans[3], sizeof kPaintCans[3]))
        return;
    for (k = 0; k < 2; k++) {
        paint_colours(kKind[k], PortFrameNumber(), FALSE, now);
        for (i = 0; i < 4; i++)
            pal[kPaintCanAt[k][i]] = now[kPaintCanFrom[i]];
    }
    if (sSheens.sets == PPU_SHEENS || sSheens.count + 2 > PPU_SHEENS)
        return;
    n = sSheens.sets++;
    sSheens.bank[n] = BANK;
    for (k = 0; k < 2; k++) {
        const PaintSheen *s = paint_sheen(k ? PAINT_CRYSTAL : PAINT_RAINBOW);
        PpuSheen *g = Sheen(s, n, rows + 1); // row 0 is the palette itself, for GOLD and SILVER

        g->tile = ((tiles - 0x06010000) >> 5) + 8 + 4 * k;
        g->tiles = 4;
        for (r = 0; r < s->rows; r++) {
            u16 *out = sSheens.pal[n][++rows];

            memcpy(out, pal, 16 * sizeof *out);
            for (i = 0; i < 4; i++)
                out[kPaintCanAt[0][i]] = s->body[r][kPaintCanFrom[i]];
        }
    }
    memcpy(sSheens.pal[n][0], pal, 16 * sizeof *pal);
    sSheens.rows[n] = rows + 1;
}

void PpuPaints(PpuCapture *c, bool in_play, bool wide)
{
    u32 cans = in_play ? 0 : PortPaintRoomTiles();
    int i;

    sSheens.count = sSheens.sets = 0;
    memset(sOfSlot, -1, sizeof sOfSlot);
    for (i = 0; i < 16; i++) {
        int before = sSheens.count;

        Body(c, i, in_play);
        if (sSheens.count > before && cans && !wide && (i == 10 || i == 11)) // the two Kirbys in the box
            sSheens.sheen[before].x = i == 10 ? 0x70 : 0xC0, sSheens.sheen[before].y = 0x8A;
    }
    if (cans)
        Cans(c, cans);
    for (i = 0; i < 4 && !wide; i++) {
        const struct Sprite *s = &gKirbys[i].base.sprite;
        bool32 moved = (s->unk8 & 0x20000) != 0; // as DisplaySprite() places it
        int dx, dy;

        PpuGlideOffset(i, &dx, &dy);
        PpuPaintsPlace(i, s->x + dx - (moved ? gUnk_030023F4.unk0 : 0), s->y + dy - (moved ? gUnk_030023F4.unk2 : 0));
    }
    c->sheens = sSheens.count ? &sSheens : NULL;
}

void PpuPaintsPlace(int slot, int x, int y)
{
    if (sOfSlot[slot] < 0)
        return;
    sSheens.sheen[sOfSlot[slot]].x = x;
    sSheens.sheen[sOfSlot[slot]].y = y;
}

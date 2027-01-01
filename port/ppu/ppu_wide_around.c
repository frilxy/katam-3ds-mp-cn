// See ppu_wide_around.h.
#include <string.h>

#include "ppu_wide_around.h"

struct AroundRoom {
    u16 room, w, h;      // w, h: tiles
    u16 source, sources; // the rooms that its pieces come from: kAroundSource
    u16 solid;           // in kAroundSolid, which only the tests read
};
struct AroundSource {
    u16 room, pieces;
    u32 bytes;           // of the unpacked map, up to the last one in use
};
// In blocks of 2 * 2 tiles. to_x and to_y count from PPU_AROUND tiles to the left of and above the room.
struct AroundPiece {
    u8 to_x, to_y, x, y;
    u8 size;             // width - 1 in bits 0 to 2, bit 3: mirrored, height - 1 in the upper half
};

#if __has_include("around_table.h")
#include "around_table.h"
#else
#define AROUND_ROOMS 0
#define AROUND_MAP 4
static const struct AroundRoom kAroundRoom[1];
static const struct AroundSource kAroundSource[1];
static const struct AroundPiece kAroundPiece[1];
static const u32 kAroundFirst[1];
static const u8 kAroundSolid[1];
#endif

#define MOST_W 320
#define MOST_H 224
#define OWN PPU_AROUND_OWN

static struct {
    u16 room, w, h;
    bool8 any, known;
#ifdef PPU_WIDE_TEST
    const u8 *solid; // see PpuWideAroundSolid()
#endif
    // The outermost tile of the room is included.
    u16 above[PPU_AROUND + OWN][PPU_AROUND + MOST_W + PPU_AROUND];
    u16 beside[2][MOST_H][PPU_AROUND + OWN];
    // The room's own tiles in the same places, as they were when the room was entered.
    u16 was_above[OWN][MOST_W], was_beside[2][MOST_H][OWN];
} sKept;
static u16 sMap[AROUND_MAP / 2 + 1]; // the other room that is being read

// The first bytes of what LZ77UnCompWram() would give.
static bool32 Unpack(const u8 *from, u8 *out, u32 bytes)
{
    u8 *o = out, *end = out + bytes;

    if (from[0] != 0x10 || bytes > sizeof sMap || (from[1] | from[2] << 8 | (u32)from[3] << 16) < bytes)
        return FALSE;
    from += 4;
    while (o < end) {
        u32 flags = (u32)*from++ << 24, i;

        for (i = 0; i < 8 && o < end; i++, flags <<= 1) {
            u32 n, back;
            const u8 *s;

            if (!(flags & 0x80000000)) {
                *o++ = *from++;
                continue;
            }
            n = (from[0] >> 4) + 3;
            back = ((from[0] & 15) << 8 | from[1]) + 1;
            from += 2;
            if (back > (u32)(o - out))
                return FALSE;
            if (n > (u32)(end - o))
                n = end - o;
            for (s = o - back; n; n--)
                *o++ = *s++;
        }
    }
    return TRUE;
}

static u16 *Place(int x, int y) // tiles
{
    if (x < -PPU_AROUND || x >= sKept.w + PPU_AROUND || y < -PPU_AROUND || y >= sKept.h)
        return NULL;
    if (y < OWN)
        return &sKept.above[y + PPU_AROUND][x + PPU_AROUND];
    if (x < OWN)
        return &sKept.beside[0][y][x + PPU_AROUND];
    return x >= sKept.w - OWN ? &sKept.beside[1][y][x - (sKept.w - OWN)] : NULL;
}

static void PutPiece(const struct AroundPiece *p, int w, int h)
{
    int tiles = ((p->size & 7) + 1) * 2, rows = ((p->size >> 4) + 1) * 2, row, i;

    if (p->x * 2 + tiles > w || p->y * 2 + rows > h)
        return;
    for (row = 0; row < rows; row++) {
        const u16 *from = &sMap[(p->y * 2 + row) * w + p->x * 2];

        for (i = 0; i < tiles; i++) {
            u16 *to = Place(p->to_x * 2 - PPU_AROUND + i, p->to_y * 2 - PPU_AROUND + row);

            if (to != NULL)
                *to = p->size & 8 ? from[tiles - 1 - i] ^ 0x400 : from[i];
        }
    }
}

static const struct AroundRoom *Find(u16 room)
{
    int lo = 0, hi = AROUND_ROOMS;

    while (lo < hi) {
        int mid = (lo + hi) >> 1;

        if (kAroundRoom[mid].room < room)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < AROUND_ROOMS && kAroundRoom[lo].room == room ? &kAroundRoom[lo] : NULL;
}

static bool32 Enter(const u16 *map)
{
    const struct AroundRoom *r = Find(sKept.room);
    int i, k, w = sKept.w, h = sKept.h;

    if (r == NULL || r->w != sKept.w || r->h != sKept.h || r->w > MOST_W || r->h > MOST_H)
        return FALSE;
#ifdef PPU_WIDE_TEST
    sKept.solid = &kAroundSolid[r->solid];
#endif
    memset(sKept.above, 0, sizeof sKept.above);
    memset(sKept.beside, 0, sizeof sKept.beside);
    for (i = r->source; i < r->source + r->sources; i++) {
        const struct AroundSource *s = &kAroundSource[i];
        const struct RoomTiledBG *bg = gForegroundTilemaps[gRoomProps[s->room].mapDataIdx];
        const struct AroundPiece *p = &kAroundPiece[kAroundFirst[i]];

        if (!Unpack((const u8 *)bg->tilemap, (u8 *)sMap, s->bytes))
            return FALSE;
        for (k = 0; k < s->pieces; k++)
            PutPiece(&p[k], bg->width, s->bytes / 2 / bg->width);
    }
    for (i = 0; i < OWN; i++)
        memcpy(sKept.was_above[i], map + i * w, 2 * w);
    for (k = 0; k < h; k++)
        for (i = 0; i < OWN; i++) {
            sKept.was_beside[0][k][i] = map[k * w + i];
            sKept.was_beside[1][k][i] = map[k * w + w - OWN + i];
        }
    return TRUE;
}

bool32 PpuWideAround(const struct LevelInfo *level, const u16 *map, int w, int h)
{
    if (!sKept.any || sKept.room != level->currentRoom || sKept.w != w || sKept.h != h) {
        sKept.any = TRUE;
        sKept.room = level->currentRoom;
        sKept.w = w;
        sKept.h = h;
        sKept.known = Enter(map);
    }
    return sKept.known;
}

u16 PpuWideAroundCell(int x, int y)
{
    const u16 *at = Place(x, y);

    return at != NULL ? *at : 0;
}

void PpuWideAroundCells(int x, int y, int n, u16 *out)
{
    int i = 0, end;

    if (y < -PPU_AROUND || y >= sKept.h) {
        memset(out, 0, 2 * n);
        return;
    }
    if (y < OWN) { // one row for all columns
        const u16 *row = sKept.above[y + PPU_AROUND] + PPU_AROUND;

        for (; i < n && x + i < -PPU_AROUND; i++)
            out[i] = 0;
        end = sKept.w + PPU_AROUND - x < n ? sKept.w + PPU_AROUND - x : n;
        if (end > i) {
            memcpy(out + i, row + x + i, 2 * (end - i));
            i = end;
        }
        for (; i < n; i++)
            out[i] = 0;
        return;
    }
    for (; i < n; i++) {
        int at = x + i;

        out[i] = at < -PPU_AROUND || at >= sKept.w + PPU_AROUND ? 0 : at < OWN ? sKept.beside[0][y][at + PPU_AROUND]
            : at >= sKept.w - OWN ? sKept.beside[1][y][at - (sKept.w - OWN)] : 0;
    }
}

#ifdef PPU_WIDE_TEST
// A bit for each block, the lowest first: the rows down to the room's row 0, then both ends of the other rows.
#define EDGE (PPU_AROUND / 2)
bool32 PpuWideAroundSolid(int x, int y)
{
    int w = sKept.w / 2, at;

    if (!sKept.known || x < -PPU_AROUND || x >= sKept.w + PPU_AROUND || y < -PPU_AROUND || y >= sKept.h
        || (x > 0 && x < sKept.w - 1 && y > 0))
        return FALSE;
    x >>= 1;
    y >>= 1;
    if (y < 1)
        at = (y + EDGE) * (w + 2 * EDGE) + x + EDGE;
    else
        at = (EDGE + 1) * (w + 2 * EDGE) + (y - 1) * 2 * (EDGE + 1) + (x < 1 ? x + EDGE : x - (w - 1) + EDGE + 1);
    return sKept.solid[at >> 3] >> (at & 7) & 1;
}
#endif

u16 PpuWideAroundOwn(int x, int y, u16 cell)
{
    u16 other, was;

    if (x < 0 || y < 0 || x >= sKept.w || y >= sKept.h || (y >= OWN && x >= OWN && x < sKept.w - OWN))
        return cell;
    other = *Place(x, y);
    if (other == 0)
        return cell;
    was = y < OWN ? sKept.was_above[y][x] : x < OWN ? sKept.was_beside[0][y][x] : sKept.was_beside[1][y][x - (sKept.w - OWN)];
    return cell == was ? other : cell;
}

// For test/ahead_table.js and test/wide_ahead.js: makes the game create one object of a room.
#include <emscripten.h>
#include "global.h"
#include "data.h"
#include "functions.h"
#include "random.h"
#include "treasures.h"
#include "object.h"
#include "kirby.h"
#include "constants/kirby.h"
#include "task.h"
#include <stddef.h>

// Marked so that the distance to the camera does not remove it again.
EMSCRIPTEN_KEEPALIVE int AheadCreate(int player, const struct ObjectTemplate *t)
{
    struct Object *o = CreateObject(player, t);

    if (o)
        o->base.flags |= 0x2000000;
    return (int)o;
}
EMSCRIPTEN_KEEPALIVE int AheadTaken(int player, const struct ObjectTemplate *t)
{
    return sub_080027E8(t->unk2, t->unk3, gCurLevelInfo[player].unk65E) != 0;
}
EMSCRIPTEN_KEEPALIVE void AheadSeed(u32 seed) { gRngVal = seed; }
EMSCRIPTEN_KEEPALIVE void AheadKirby(int x, int y)
{
    gKirbys[0].base.x = gKirbys[0].base.unk48 = x * 256;
    gKirbys[0].base.y = gKirbys[0].base.unk4C = y * 256;
}
// Meta Knight, as the ability Magic calls him.
void sub_08069014(struct Kirby *);
EMSCRIPTEN_KEEPALIVE void AheadKnight(void)
{
    gKirbys[0].ability = KIRBY_ABILITY_MAGIC;
    sub_08069014(&gKirbys[0]);
}
// Everything found, opened and switched on.
EMSCRIPTEN_KEEPALIVE void AheadAll(int what)
{
    int i, j;

    if (what & 1)
        memset(&gTreasures, 0xFF, sizeof gTreasures);
    for (i = 0; i < 16 && what & 2; i++)
        for (j = 0; j < 4; j++)
            *GetStateSlot(STATE_SLOT_ROOM, i, j) = 1;
    for (i = 0; i < 32 && what & 4; i++)
        *GetStateSlot(STATE_SLOT_SESSION, i, 0) = 1;
    for (i = 0; i < 32 && what & 8; i++)
        *GetStateSlot(STATE_SLOT_WORLD, i, 0) = 1;
}
// Removes the objects of the room, as the distance does it, and lets the game create none.
EMSCRIPTEN_KEEPALIVE void AheadClear(void)
{
    struct Unk_02023720 *n;
    int i;

    while ((n = gCurLevelInfo[0].unk1F0.first) != NULL) {
        u8 *o = n->unk08 - offsetof(struct Object, base.unk56);
        struct Task *t;

        for (t = gTaskPtrs[0]; (u32)t != IWRAM_START && (u8 *)TaskGetStructPtr(t) != o;)
            t = (struct Task *)(IWRAM_START + t->next);
        if ((u32)t == IWRAM_START)
            break;
        TaskDestroy(t);
        if (n == gCurLevelInfo[0].unk1F0.first)
            break;
    }
    memset(gUnk_02023358, 0xFF, sizeof gUnk_02023358[0] * 4);
    memset(gUnk_02023368, 0xFF, sizeof gUnk_02023368);
    memset(gUnk_02028BF0, 0xFF, sizeof gUnk_02028BF0);
}

#include "../ppu_wide_ahead.h"
static PpuAhead sAhead[32];
EMSCRIPTEN_KEEPALIVE int AheadList(int x0, int y0, int x1, int y1) { return PpuWideAhead(sAhead, 32, x0, y0, x1, y1); }
EMSCRIPTEN_KEEPALIVE int AheadAt(int i) { return (int)&sAhead[i]; }
EMSCRIPTEN_KEEPALIVE int AheadSize(void) { return sizeof sAhead[0]; }
extern int gWideTestAhead;
EMSCRIPTEN_KEEPALIVE void AheadMode(int mode) { gWideTestAhead = mode; }
EMSCRIPTEN_KEEPALIVE void AheadForget(void)
{
    int mode = gWideTestAhead;

    gWideTestAhead = 0;
    PpuWideAheadFrame();
    gWideTestAhead = mode;
}

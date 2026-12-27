// ppu_wide_around.c alone, for test/around_check.js. Needs only the ROM in memory.
#include "../ppu_wide_around.h"

static struct LevelInfo sLevel;

int AroundRoom(int room, const u16 *map, int w, int h)
{
    sLevel.currentRoom = room;
    return PpuWideAround(&sLevel, map, w, h);
}
int AroundCell(int x, int y) { return PpuWideAroundCell(x, y); }
int AroundSolid(int x, int y) { return PpuWideAroundSolid(x, y); }
int AroundOwn(int x, int y, int cell) { return PpuWideAroundOwn(x, y, cell); }

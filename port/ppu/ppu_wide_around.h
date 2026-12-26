// What the wide picture shows around a room that is smaller than the picture: pieces of other rooms of the
// game with the same tiles, joined so that they carry on where the room ends.
//
// around_table.h says which pieces go where. test/around_table.js makes it: only numbers, no artwork. The
// maps of the other rooms come from the ROM. Only reads the game.
#pragma once
#include "global.h"
#include "data.h"

#define PPU_AROUND 12 // tiles on each side and above

// w, h: the room's size in tiles. To be called in every frame that shows something around the room; does its
// work once, when the room is another one than before. FALSE: the table does not know the room.
bool32 PpuWideAround(const struct LevelInfo *level, const u16 *map, int w, int h);
// The map entry of a tile that is not in the room, 0 where nothing is known.
u16 PpuWideAroundCell(int x, int y);
// What to draw for a tile of the room itself, which has the map entry cell now. Only in the outermost two rows and
// columns, and only plain ground, it can be another one: the original never shows the outermost 8 pixels, and what
// is there does not always go together with anything. Any other tile, and one that the game has changed, stays.
u16 PpuWideAroundOwn(int x, int y, u16 cell);

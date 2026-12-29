// What the wide picture shows around a room that is smaller than the picture: pieces of other rooms of the
// game with the same tiles, joined so that they carry on where the room ends.
//
// around_table.h says which pieces go where. test/around_table.js makes it: only numbers, no artwork. The
// maps of the other rooms come from the ROM. Only reads the game.
#pragma once
#include "global.h"
#include "data.h"

#define PPU_AROUND 12 // tiles on each side and above
#define PPU_AROUND_OWN 1 // rows above and columns on both sides of the room itself that PpuWideAroundOwn can change; never below.
                         // The original never shows them. More than one would change what it does show

// w, h: the room's size in tiles. To be called in every frame that shows something around the room; does its
// work once, when the room is another one than before. FALSE: the table does not know the room.
bool32 PpuWideAround(const struct LevelInfo *level, const u16 *map, int w, int h);
// The map entry of a tile that is not in the room, 0 where nothing is known.
u16 PpuWideAroundCell(int x, int y);
// n of them next to each other, from x on: what PpuWideAroundCell() gives for each.
void PpuWideAroundCells(int x, int y, int n, u16 *out);
#ifdef PPU_WIDE_TEST
// For the tests only. TRUE: what is there is ground or rock. Beside and above the room, and in the room's own outermost
// tile, which the original never shows; FALSE anywhere else, for plants, water and clouds, and in rooms that the table
// does not know. For whole blocks: only where the tile has a colour is there ground.
bool32 PpuWideAroundSolid(int x, int y);
#endif
// What to draw for a tile of the room itself, which has the map entry cell now. Only the outermost one on the
// left, on the right and at the top, and only plain ground, can be another one: the original never shows these 8
// pixels, and what is there does not always go together with anything. All that the original can show stays the
// room's own, and so does a tile that the game has changed.
u16 PpuWideAroundOwn(int x, int y, u16 cell);

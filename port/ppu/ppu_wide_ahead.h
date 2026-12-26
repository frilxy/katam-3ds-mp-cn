// What the wide view shows of the objects that the game has not created yet.
//
// The game creates the objects of a room when they come within about two tiles of the original screen,
// which is well inside the wide picture. Until then this file gives the picture that an object will have in
// its first frame. The game also removes objects while the wide picture still shows them, and creates
// them again at their start: until then they are drawn on their way back there, or out of the picture. Only reads
// the game, and remembers a few things between simulated frames.
//
// The first pictures come from ahead_table.h, which test/ahead_table.js makes from the game.
#pragma once
#include "global.h"
#include "sprite.h"

typedef struct {
    struct Sprite sprite; // as handed to DisplaySprite, but x and y in room pixels
    bool8 clipped;        // it would be displayed by sub_081564D8
    const u16 *palette;   // its 16 colours, or NULL if sprite.palId holds them already
} PpuAhead;

// Objects of the local player's room whose picture can reach the rectangle (room pixels, x1 and y1
// exclusive), one entry per sprite, in the order in which the game would create them.
int PpuWideAhead(PpuAhead *out, int most, int x0, int y0, int x1, int y1);

// After every simulated frame, drawn or not. What has to be remembered of a frame comes from the game and
// from the frame before it, so frames that are simulated again correct it.
void PpuWideAheadFrame(void);

// How many pixels higher to draw a sprite of this object that the game displays outside the original view: y from the
// top of that view, up the lines that the wide picture has above it.
int PpuWideAheadRise(u32 object, const struct Sprite *s, int y, int up);

// From ppu_wide_game.c: sprite i that the game displayed in this frame, with x and y in room pixels and
// without the shaking of the screen; FALSE after the last one. object: the memory of its task.
bool32 PpuWideNoted(int i, PpuAhead *out, const struct Sprite **at, u32 *object);

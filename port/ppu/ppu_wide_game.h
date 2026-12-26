// The wide view of the running game: builds the scene of a room from the game's own structures and
// draws it with ppu_wide.c. Where a room is smaller than the picture, its tiles go on beyond its edges.
// Screens without a room come from ppu_wide_screens.c. So the picture always has the same size.
//
// Reads the game and never writes to it. Nothing here is part of a snapshot or a checksum.
//
// Needs one thing from the build: src/sprite.c is compiled with
//   -DDisplaySprite=GameDisplaySprite -Dsub_081564D8=Game_sub_081564D8
// so that ppu_wide_game.c can put functions with the original names in front of the two that
// put sprites into OAM. They note the sprite, also when it is about to be left out because the
// original screen does not show it, and call the original.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The picture is WIDE_OK or WIDE_OFF. The others are of no importance outside.
typedef enum { WIDE_OK, WIDE_OFF, WIDE_ROOM, WIDE_SCREEN, WIDE_TROUBLE } WideReason;

typedef struct {
    const uint16_t *pixels; // PPU_FORMAT
    int width, height;      // 400x240, or 240x160 while the wide view is off
    int stride;
    int left, top;          // where the original view starts in this picture
    WideReason reason;
} WidePicture;

// Hooks into ppu_port.c. Call once at start.
void PpuWideInit(void);
void PpuWideSet(bool on);              // from the next drawn frame on
void PpuWidePicture(WidePicture *out); // the last drawn frame, wide or classic

// Another way to draw the lines of a finished scene: for more than one core. NULL: here.
struct PpuWideFrame;
typedef void PpuWideDraw(const struct PpuWideFrame *f, uint16_t *out, size_t stride, int lines);
void PpuWideSetDraw(PpuWideDraw *draw);

// Online, a correction by a rollback can put another player's Kirby somewhere else at once. While this is
// on, he glides to his new place within a few frames, with all that belongs to him, in every size of
// the picture. Nothing needs to be called after a rollback: the frame number shows that the frame drawn
// last has been simulated again. Off at the start, and without any effect while nothing is replayed.
void PpuGlideSet(bool on);
// The place where a Kirby is drawn, minus his place in the game: for his name, in every frame.
void PpuGlideOffset(int kirby, int *dx, int *dy);

// For tests.
typedef struct {
    uint32_t wide, classic, why[8]; // frames; why: rooms that ppu_wide_screens.c had to draw, by reason
    int32_t left, top;
    uint32_t sprites, culled, from_rom;
    uint32_t wrong[8];       // first wrong OAM entry: its number, expected, found, address of the sprite
    uint32_t tiles_same, tiles_differ, tiles_none; // only with PPU_WIDE_TEST
    uint32_t screens;        // frames that show no room
    uint32_t display_oam[4]; // OAM entries of the display, in the last wide frame
} WideStats;
const WideStats *PpuWideStats(void);
const struct PpuWideScene *PpuWideLastScene(void);
extern bool gWideTestDisplayOnly; // only the display's own sprites
extern bool gWideTestNoAhead;   // leaves out what ppu_wide_ahead.h lists
extern bool gWideTestNotesFull; // there is no note left for it
extern bool gWideTestWorldOnly; // leaves out the sprites that the classic picture has not got or has elsewhere

#ifdef __cplusplus
}
#endif

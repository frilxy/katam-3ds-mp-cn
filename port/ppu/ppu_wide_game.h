// The wide view of the running game: decides in every drawn frame whether it fits, builds the
// scene from the game's own structures and draws it with ppu_wide.c.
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

typedef enum { WIDE_OK, WIDE_OFF, WIDE_ROOM, WIDE_SCREEN, WIDE_TROUBLE } WideReason;

typedef struct {
    const uint16_t *pixels; // PPU_FORMAT
    int width, height;      // 400x240, 268x160 in rooms too small for that, or 240x160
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
    uint32_t wide, classic, why[8]; // frames; why: reasons of WIDE_TROUBLE and WIDE_SCREEN
    int32_t left, top;
    uint32_t sprites, culled, from_rom;
    uint32_t wrong[8];       // first wrong OAM entry: its number, expected, found, address of the sprite
    uint32_t tiles_same, tiles_differ, tiles_none; // only with PPU_WIDE_TEST
    uint32_t display_oam[4]; // OAM entries of the display, in the last wide frame
} WideStats;
const WideStats *PpuWideStats(void);
const struct PpuWideScene *PpuWideLastScene(void);
extern bool gWideTestWorldOnly; // leaves out the sprites that the classic picture has not got or has elsewhere

#ifdef __cplusplus
}
#endif

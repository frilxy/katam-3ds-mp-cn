// The game's own screens without a room, at 400x240: title, menus, maps, minigames, films, credits.
//
// ppu_wide_game.c asks here in every drawn frame that does not show a room. The answer is always a
// finished picture of the full size; there is no smaller one. Like the rest of the wide view it
// reads the game and never writes to it, and nothing here is part of a snapshot or a checksum.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ppu_capture.h"
#include "ppu_wide.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Sprite;

typedef struct {
    // Given.
    const PpuCapture *c;  // this frame: registers of each line, palettes, OAM, VRAM
    uint32_t frame;       // the game's frame number; it can go back after a rollback
    bool entered;         // the picture drawn before was a room, or none
    bool in_room;         // a room that ppu_wide_game.c could not draw: show what the original shows
    // To fill in, one of the two. The scene and the pixels still hold the picture drawn last.
    PpuWideScene *scene;  // way 1: set all of it except tiles, which stays as it is
    uint16_t *pixels;     // way 2: PPU_WIDE_W * PPU_WIDE_H, in PPU_FORMAT
    size_t stride;        // from one line of them to the next
    // Where the corner of the original screen is in the picture. Given: the middle, 80 and 40.
    int left, top;
} PpuWideScreen;

typedef enum {
    PPU_SCREEN_SCENE,     // way 1: ppu_wide_game.c draws the scene, on as many cores as there are
    PPU_SCREEN_PIXELS,    // way 2: the picture is finished
} PpuWideScreenWay;

PpuWideScreenWay PpuWideScreenDraw(PpuWideScreen *s);

typedef struct {
    uint32_t frames;
    uint32_t unknown;     // backgrounds that no list knows
    uint32_t layout;      // of the last picture: the sum it was known by, 1 to 4: by its registers, 0: unknown
    uint32_t filled;      // how often what stands around a picture was assembled
} PpuWideScreenStats;
const PpuWideScreenStats *PpuWideScreensStats(void);

// ---- Help from ppu_wide_game.c, only during PpuWideScreenDraw -----------------------------------

// Puts all sprites that the game displayed in this frame into the scene, in the right order, also
// those the original leaves out because they are outside its screen. Position in the picture: as in
// the original plus dx, dy, which are set to left and top before `place` is called. place may change
// them, or return false to leave the sprite out; NULL: all stay. False: the list does not match OAM, and
// scene->sprites is 0; then use PpuWideAddOam.
typedef bool PpuWidePlace(const struct Sprite *s, int *dx, int *dy);
bool PpuWideAddSprites(const PpuWideScreen *s, PpuWidePlace *place);
// Adds one sprite that the game keeps up to date but has not displayed. dx, dy: as in place. clipped: as
// sub_081564D8 displays it. False: it does not fit, or there is no such frame.
bool PpuWideAddSprite(const struct Sprite *s, int dx, int dy, bool clipped);
// For `place`: 0 not of the display, 1 one of its icons, 2 an arrow to another Kirby.
int PpuWideDisplaySprite(const struct Sprite *s);
// For `place`: moves what waits or stops just outside the original view in some scenes of the last fights.
void PpuWideMoveOutside(const struct Sprite *s, int *dx, int *dy);
// The same straight from OAM: only what the original shows.
void PpuWideAddOam(const PpuWideScreen *s);

#ifdef __cplusplus
}
#endif

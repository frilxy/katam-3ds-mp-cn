// See ppu_wide_screens.h.
//
// The screens are made of artwork for 240x160. Each background is laid out again from its own tiles:
// for both directions a short list says which columns or rows of it stand where in the larger
// picture. A background is known by the sum of its map. Whatever is not in the lists below goes on
// as its mirror image if it covers the whole screen, and stays in the middle if it does not.
// Pictures that end at the edge of the original screen go on with other parts of themselves: Fill().
#include <string.h>

#include "global.h"
#include "sprite.h"
#include "subgames.h"
#include "data.h"
#include "kirby.h"
#include "task.h"
#include "port/port.h"

#include "ppu_wide_screens.h"
#include "ppu_screen.h"
#include "ppu_wide_fill.h"
#if __has_include("ppu_wide_fill_table.h") // made by test/screens_fill.js
#include "ppu_wide_fill_table.h"
#else
static const PpuWideFill kPpuWideFill[FILLS];
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NO_CELL -1
#define TURN 0x100 // the cell is drawn the other way round

// From cell `at` of the background on: cells from, from + 1 ... from + count - 1 of the artwork, then
// these again. 0, 0 of the artwork is 0, 0 of the original screen while nothing scrolls. The first
// run also goes on to the other side; it is counted from the start of the second one.
enum { NOTHING = 1, BACK = 2, ROUND = 4, COLUMNS = 8, SLANT = 16, TURNED = 32 }; // BACK: last one first, and mirrored. ROUND: all of the map, as the GBA does
typedef struct { s16 at; u8 from, count, how; } Run;
#define END { 0x7FFF, 0, 0, NOTHING }

#define ONLY(count) { { -100, 0, 1, NOTHING }, { 0, 0, count, 0 }, { count, 0, 1, NOTHING }, END }
#define MIRROR(count) { { -100, 0, count, BACK }, { 0, 0, count, 0 }, { count, 0, count, BACK }, END }
#define HOLD(count) { { -100, 0, 1, 0 }, { 0, 0, count, 0 }, { count, count - 1, 1, 0 }, END }
static const Run kOnly30[] = ONLY(30), kOnly20[] = ONLY(20), kOnly32[] = ONLY(32);
static const Run kMirror32[] = MIRROR(32);
static const Run kHold30[] = HOLD(30), kHold20[] = HOLD(20);
static const Run kRound[] = { { -100, 0, 0, ROUND }, END };

// On top of that: cells x0 to x1 - 1, y0 to y1 - 1 from w * h cells of the artwork at sx, sy, again
// and again from the corner x0, y0. Or from a list of map entries; that one is counted from 0, 0.
// BACK: each second copy is mirrored. COLUMNS: x0 and x1 are columns of the artwork, wherever those are.
// SLANT: one column; it goes on to the side one row higher each time, so that slanting lines go on.
// TURNED: upside down.
typedef struct { s8 x0, y0, x1, y1; u8 sx, sy, w, h, how; const u16 *list; } Patch;
#define ENDPATCH { 0, 0, 0, 0, 0, 0, 0, 0, 0, NULL }

typedef struct {
    const Run *x, *y;   // NULL: not known
    const Patch *patch; // or NULL
    s8 dx, dy;          // away from the middle, in pixels
    bool8 sky;          // GATE_ROOM's background: VRAM has 20 of its 30 rows, ROM all
    u8 fill;            // what stands around the tiles: 1 + number in kPpuWideFill
} Layer;

// Rays that go on in all directions from a middle: two colours, as at the points a and b.
typedef struct {
    u8 x, y, top, bottom; // the middle; the rows that have rays
    u8 ax, ay, bx, by;
    bool8 behind; // only where nothing has been drawn: a message may stand there
    u8 cut0, cut1; // rows where a hand is cut off at the left: its outline is closed there
    u8 arm; // the first column of an arm that is cut off at the top, or 0
} Rays;

typedef struct {
    Layer layer[4];
    PpuWidePlace *place;
    u8 how;
    const Rays *rays;
} Layout;
enum { TRAIN = 1, CRACKS = 2, WAVES = 4, BAR = 8 };

// ---- The screens: sprites ----------------------------------------------------------------------

// How far out of a range something is, times num / den. Sprites wait, start and end just outside the
// original screen; with this they do it outside the picture, and are in their place where it matters.
static int Beyond(int v, int from, int to, int num, int den)
{
    return (v < from ? v - from : v > to ? v - to : 0) * num / den;
}

// Whoever walks or flies through the picture: 5/3 of the way, so that he comes and goes at its sides.
static bool PlaceParade(const struct Sprite *a, int *dx, int *dy UNUSED)
{
    *dx += (a->x - 120) * 2 / 3;
    return true;
}

// In the air everything is further apart, so that it comes from the edges and goes there.
static bool PlaceAir(const struct Sprite *a, int *dx, int *dy)
{
    *dx += (a->x - 120) * 2 / 3;
    *dy += (a->y - 80) / 2;
    return true;
}

// Meta Knight waits below the original screen, or above it.
static bool PlaceFilm(const struct Sprite *a, int *dx UNUSED, int *dy)
{
    if (a->animId == 0x39E && a->y > 118)
        *dy += (a->y - 118) * 4 / 5;
    if (a->animId == 0x39F) // the Kirbys wait there too
        *dy += Beyond(a->y, 0, 100, 1, 1);
    if ((a->animId == 0x390 || a->animId == 0x391) && a->y > 70)
        *dy += (a->y - 70) / 2;
    return true;
}

// The warp star, and the four Kirbys on it: they stay together.
static inline bool WarpStar(const struct Sprite *a)
{
    return a->animId == 0x2D || a->animId == 0x2DE;
}

// The Kirbys come from the left. The star leaves at the top.
static bool PlaceMeadow(const struct Sprite *a, int *dx, int *dy)
{
    if (a->animId < 0x100 && !WarpStar(a))
        *dx += Beyond(a->x, 30, 999, 1, 1);
    if (WarpStar(a))
        *dy += Beyond(a->y, 20, 999, 3, 2);
    return true;
}

// A sword or a piece of the mirror falls from the sky.
static bool PlaceEnd(const struct Sprite *a, int *dx UNUSED, int *dy)
{
    if (a->animId == 0x2C3 || a->animId == 0x2B3 || a->animId == 0x2D3)
        *dy += Beyond(a->y, 32, 999, 3, 2);
    return a->animId != 0x395;
}

// A piece of the mirror comes back: it falls from the sky, evenly, to its place at 80. Its shine is beside it and
// has to be moved as far, so the piece that falls is looked for first. The others have arrived.
static int sFall;
static bool FindPiece(const struct Sprite *a, int *dx UNUSED, int *dy UNUSED)
{
    if (a->animId == 0x2D3 && a->variant >= 2 && a->y < 80)
        sFall = (a->y - 80) * 3 / 8;
    return FALSE;
}

static bool PlacePiece(const struct Sprite *a, int *dx UNUSED, int *dy)
{
    if (a->animId == 0x2B3 || (a->animId == 0x2D3 && a->y < 80))
        *dy += sFall;
    return a->animId != 0x395;
}

// At the start of the game the pieces of the mirror fly away and Shadow Kirby falls from the sky.
static bool PlaceGate(const struct Sprite *a, int *dx, int *dy)
{
    int x = a->x - 120;

    PlaceEnd(a, dx, dy);
    if (a->animId == 0x2B3 || a->animId == 0x2C3 || (a->animId == 0x2D3 && a->variant))
        *dx += x * abs(x) / 230;
    if (a->animId == 4)
        *dy += Beyond(a->y, 24, 999, 1, 1);
    return true;
}

// The display of a room: at the edges, like in the rooms that ppu_wide_game.c draws.
static bool PlaceDisplay(const struct Sprite *a, int *dx, int *dy)
{
    int kind = PpuWideDisplaySprite(a);

    if (kind) {
        *dx = 0;
        *dy = a->y < PPU_H / 2 ? 8 : PPU_WIDE_H - PPU_H;
    } else {
        PpuWideMoveOutside(a, dx, dy);
    }
    return kind != 2;
}

// The name of the menu is at the upper left corner, the rest in the middle.
#define ANIM_MENU_NAME 0x350
static bool PlaceMenu(const struct Sprite *a, int *dx, int *dy)
{
    if (a->animId == ANIM_MENU_NAME && a->variant >= 3)
        *dx = *dy = 0;
    else if (a->animId == ANIM_MENU_NAME || a->animId == 0x355 || a->animId == 0x357)
        *dx += a->x >= PPU_W ? 80 : a->x < 0 ? -80 : 0; // waits outside
    else if (a->animId < 0x100 && !WarpStar(a))
        *dx += Beyond(a->x, 16, PPU_W - 16, 2, 3); // a Kirby
    else if (a->animId == 0x291) { // stars behind the flying star
        *dx += Beyond(a->x, 40, PPU_W - 40, 3, 2);
        *dy += Beyond(a->y, 40, 110, 1, 1);
    }
    return true;
}

// Kirbys jump out of the picture, and pieces of the ground fly away.
static bool PlaceCracks(const struct Sprite *a, int *dx, int *dy)
{
    if (a->animId == 0x345 && a->variant >= 2) { // 0 and 1: a rock
        *dx += Beyond(a->x, 90, 150, 1, 1);
        *dy += Beyond(a->y, 110, 999, 3, 5);
    }
    if (a->animId == 0x344) // a Kirby high up in the air
        *dy += Beyond(a->y, 0, 999, 1, 1);
    return true;
}

// Who is far ahead leaves the picture at its edge.
static bool PlaceRide(const struct Sprite *a, int *dx, int *dy UNUSED)
{
    // The splashes are moved like the Kirby in them, who is a little further ahead.
    static const u8 kAhead[] = { 12, 14 };

    if (a->animId == 0x347 || a->animId == 0x348)
        *dx += Beyond(a->x + (a->animId == 0x348 && a->variant < 2 ? kAhead[a->variant] : 0), 0, 180, 5, 4);
    if (a->animId == 0x349) // the digits of the times
        *dx += Beyond(a->x, 0, 230, 3, 1);
    return true;
}

// The levels are in the middle of the blue bar, which is higher here.
static bool PlaceHowTo(const struct Sprite *a, int *dx UNUSED, int *dy)
{
    if (a->y >= 144)
        *dy += 16;
    return true;
}

// ---- The screens: backgrounds ------------------------------------------------------------------

#define ALL(run_x, run_y) { run_x, run_y, NULL, 0, 0 }
#define MIDDLE ALL(kOnly30, kOnly20)

// White and grey with the names of the makers. Two layers of enemies are 512 pixels long, twice.
static const Run kTrain[] = { { -100, 0, 1, NOTHING }, { 32, 0, 32, 0 }, { 96, 0, 1, NOTHING }, END };
static const Layout kIntro = { { ALL(kHold30, kHold20), ALL(kHold30, kHold20), ALL(kTrain, kOnly20), ALL(kTrain, kOnly20) }, PlaceParade, TRAIN };
// Nothing above the logo: neither its grey picture nor the light that runs over it.
static const Patch kLogoPatch[] = { { -20, -10, 50, 0, 0, 0, 1, 1, 0, NULL }, ENDPATCH };
static const Layout kIntroLogo = { { { kHold30, kHold20, kLogoPatch, 0, 0 }, MIDDLE, ALL(kTrain, kOnly20), ALL(kTrain, kOnly20) }, PlaceParade, TRAIN };

// The lake above a cloud with stars. The cloud goes on to all sides, without the stars that the lower
// edge of the original screen cuts off.
static const u16 kStars[] = { // rows 24, 17, 18 ... 23
    0x81CB, 0x81CC, 0x81CD, 0x81BD, 0x81D0, 0x81D1, 0x81CE, 0x81CF, 0x81C2, 0x81C3, 0x81C4, 0x81C5, 0x81C6, 0x81BD, 0x81C7,
    0x81C8, 0x81C9, 0x81CA, 0x81CB, 0x81CC, 0x81CD, 0x81BD, 0x81C0, 0x81C1, 0x81CE, 0x81CF, 0x81BD, 0x81BD, 0x81CE, 0x81CF,
    0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BE, 0x81BF, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD,
    0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81C0, 0x81C1, 0x81BD, 0x81BD,
    0x81C2, 0x81C3, 0x81C4, 0x81C5, 0x81C6, 0x81BD, 0x81C7, 0x81C8, 0x81C9, 0x81CA, 0x81CB, 0x81CC, 0x81CD, 0x81BD, 0x81C0,
    0x81C1, 0x81CE, 0x81CF, 0x81BD, 0x81BD, 0x81CE, 0x81CF, 0x81CB, 0x81CC, 0x81CD, 0x81BD, 0x81D0, 0x81D1, 0x81CE, 0x81CF,
    0x81D2, 0x81BD, 0x81BD, 0x81D5, 0x81D6, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81D7, 0x81D8, 0x81BD, 0x81D0,
    0x81D1, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81DB, 0x81BD, 0x81BD, 0x81D7, 0x81D8, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD,
    0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD,
    0x81C0, 0x81C1, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BE, 0x81BF, 0x81BD, 0x81BD, 0x81BD,
    0x81CC, 0x81CD, 0x81BD, 0x81C0, 0x81C1, 0x81CE, 0x81CF, 0x81BD, 0x81BD, 0x81CE, 0x81CF, 0x81CB, 0x81CC, 0x81CD, 0x81BD,
    0x81D0, 0x81D1, 0x81CE, 0x81CF, 0x81C2, 0x81C3, 0x81C4, 0x81C5, 0x81C6, 0x81BD, 0x81C7, 0x81C8, 0x81C9, 0x81CA, 0x81CB,
    0x81D7, 0x81D8, 0x81BD, 0x81D0, 0x81D1, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81DB, 0x81BD, 0x81BD, 0x81D7, 0x81D8, 0x81BD,
    0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81D2, 0x81BD, 0x81BD, 0x81D5, 0x81D6, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD,
    0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81C0, 0x81C1, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BE,
    0x81BF, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD, 0x81BD,
};
static const Run kLakeRows[] = ONLY(20);
static const Patch kLakePatch[] = { { -20, 17, 50, 25, 0, 0, 30, 8, 0, kStars }, ENDPATCH };
#define FILLED(run_x, run_y, number) { run_x, run_y, NULL, 0, 0, FALSE, 1 + (number) }
#define LAKE { kOnly30, kLakeRows, kLakePatch, 0, 0, FALSE, 1 + FILL_LAKE }
static const Layout kTitle = { { { kHold30, kHold20, kLogoPatch, 0, 0 }, MIDDLE, LAKE, MIDDLE }, NULL, 0 };
static const Run kTrimColumns[] = { { -100, 4, 4, 0 }, { 0, 4, 4, 0 }, END };
static const Layout kMenu = { { { kOnly30, kOnly32, NULL, 0, 40 }, { kTrimColumns, kOnly20, NULL, 0, -40 }, LAKE, MIDDLE }, PlaceMenu, BAR };
static const Layout kLake = { { MIDDLE, MIDDLE, LAKE, MIDDLE }, PlaceMenu, 0 };

// The film: clouds pass by in front of the sky, the brown ones come down for ever.
static const Layout kFilmSky = { { MIDDLE, ALL(kRound, kOnly20), FILLED(kOnly30, kOnly20, FILL_SKY), MIDDLE }, PlaceFilm, 0 };
static const Layout kFilmTunnel = { { MIDDLE, MIDDLE, FILLED(kOnly30, kOnly20, FILL_TUNNEL), MIDDLE }, PlaceFilm, 0 };
static const Layout kFilmClouds = { { MIDDLE, FILLED(kOnly30, kRound, FILL_CLOUDS), MIDDLE, MIDDLE }, PlaceFilm, 0 };
static const Layout kFilmMeadow = { { MIDDLE, MIDDLE, FILLED(kOnly30, kOnly20, FILL_MEADOW), MIDDLE }, PlaceMeadow, 0 };

// The ending: a flight through a sky that goes round, the place of the sword, and the picture at the end.
static const Layout kAir = { { FILLED(kRound, kOnly20, FILL_AIR), MIDDLE, MIDDLE, MIDDLE }, PlaceAir, 0 };
static const Patch kGatePatch[] = {
    { 0, 20, 2, 25, 0, 16, 2, 4, 0, NULL }, { 28, 20, 30, 25, 28, 16, 2, 4, 0, NULL }, ENDPATCH,
};
#define GATE_ROOM 801 // not SKY_ROOM of ppu_wide_game.c, which is 919
#define SKY_ROW 8 // of the room, where the original screen starts
static const Run kSkyRows[] = { { -100, 0, 1, NOTHING }, { -SKY_ROW, 0, 30, 0 }, { 30 - SKY_ROW, 0, 1, NOTHING }, END };
#define SKY { kOnly30, kSkyRows, NULL, 0, 0, TRUE, 1 + FILL_GATE }
static const Layout kGate = { { { kOnly30, kOnly20, kGatePatch, 0, 0 }, SKY, MIDDLE, MIDDLE }, PlaceGate, 0 };
// The same place when a piece of the mirror comes back, and a cloud above it where a mirror appears. There
// the lowest row has the tip of something that no tile goes on with.
static const Run kOnly19[] = ONLY(19);
static const Layout kPiece = { { SKY, MIDDLE, MIDDLE, { kOnly30, kOnly20, kGatePatch, 0, 0 } }, PlacePiece, 0 };
static const Layout kNewMirror = { { SKY, MIDDLE, MIDDLE, ALL(kOnly30, kOnly19) }, NULL, 0 };
// The original has black bars here. Without them the sword comes from the upper edge, and there are more
// clouds below. The table leaves out two columns at the left with half a dark star.
static const Run kEndRows[] = { { -100, 0, 1, NOTHING }, { 2, 2, 15, 0 }, { 17, 0, 1, NOTHING }, END };
static const Layout kTheEnd = { { { kOnly30, kOnly20, NULL, 0, -56 }, { kOnly30, kEndRows, NULL, 0, -56, FALSE, 1 + FILL_END }, MIDDLE, MIDDLE }, PlaceEnd, 0 };

// After the ending with everything found, and after a boss race.
static const Rays kCompleteRays = { 116, 162, 0, 160, 75, 5, 100, 5, TRUE, 53, 72, 162 };
static const Layout kComplete = { { { kOnly30, kOnly20, NULL, 0, 40 }, { kOnly30, kOnly20, NULL, 0, 40 }, { kOnly30, kOnly20, NULL, 0, -40 }, { kOnly30, kOnly20, NULL, 0, -40 } }, NULL, 0, &kCompleteRays };
static const Rays kChampionRays = { 122, 80, 3, 142, 2, 60, 2, 100, FALSE, 0, 0 };
static const Patch kChampionPatch[] = { { -10, 20, 40, 25, 0, 19, 1, 1, 0, NULL }, ENDPATCH }; // below the ribbon
static const Layout kChampion = { { { kHold30, kHold20, kChampionPatch, 0, 0 }, MIDDLE, MIDDLE, MIDDLE }, NULL, 0, &kChampionRays };
static const Layout kGameOver = { { ALL(kHold30, kHold20), MIDDLE, MIDDLE, MIDDLE }, NULL, 0 };

// Troubles with a link cable, and the page about L and R.
static const Run kCableColumns[] = { { -100, 0, 1, 0 }, { 0, 0, 30, 0 }, { 30, 0, 1, NOTHING }, END };
static const Layout kCable = { { ALL(kCableColumns, kOnly20), MIDDLE, MIDDLE, MIDDLE }, NULL, 0 };
#define _ 0
static const u16 kBands[] = { // rows -5 to -1, columns 0 to 39 and -10 to -1
    1,1,1,1,_,_,_,_,_,_, _,_,_,_,_,_,_,_,_,_, _,_,_,_,_,_,1,1,1,1, 1,_,_,_,_,_,_,_,_,_, _,_,_,_,_,_,_,_,_,1,
    1,1,1,1,1,_,_,_,_,_, _,_,_,_,_,_,_,_,_,_, _,_,_,_,_,1,1,1,1,1, _,_,_,_,_,_,_,_,_,_, _,_,_,_,_,_,_,_,_,_,
    _,1,1,1,1,1,_,_,_,_, _,_,_,_,_,_,_,_,_,_, _,_,_,_,1,1,1,1,1,_, _,_,_,_,_,_,_,_,_,_, _,_,_,_,_,_,_,_,_,_,
    _,_,1,1,1,1,1,_,_,_, _,_,_,_,_,_,_,_,_,_, _,_,_,1,1,1,1,1,_,_, _,_,_,_,_,_,_,_,_,_, _,_,_,_,_,_,_,_,_,_,
    _,_,_,1,1,1,1,1,_,_, _,_,_,_,_,_,_,_,_,_, _,_,1,1,1,1,1,_,_,_, _,_,_,_,_,_,_,_,_,_, _,_,_,_,_,_,_,_,_,_,
};
#undef _
static const Patch kBandsPatch[] = { { -10, -5, 40, 0, 0, 0, 50, 5, 0, kBands }, { -10, 20, 40, 25, 0, 0, 50, 5, TURNED, kBands }, ENDPATCH };
static const Layout kLinkError = { { { kHold30, kHold20, kBandsPatch, 0, 0 }, MIDDLE, MIDDLE, MIDDLE }, NULL, 0 };
// The card has no lower border: it stands at the lower edge of the screen, as in the original.
static const Run kUsingRows[] = { { -100, 0, 1, 0 }, { 0, 0, 20, 0 }, { 20, 0, 1, 0 }, END };
static bool PlaceUsing(const struct Sprite *a UNUSED, int *dx UNUSED, int *dy) { *dy += 44; return true; }
#define LOW { kOnly30, kOnly20, NULL, 0, 44 }
static const Layout kUsing = { { LOW, LOW, LOW, { kHold30, kUsingRows, NULL, 0, 44 } }, PlaceUsing, 0 };

// A room that ppu_wide_game.c does not draw.
static const Run kNone[] = { { -100, 0, 1, NOTHING }, END };
static const Patch kDisplayPatch[] = {
    { -10, -4, 20, -2, 0, 0, 30, 2, 0, NULL }, { 0, 2, 30, 14, 0, 2, 30, 12, 0, NULL },
    { -9, 19, 10, 25, 0, 14, 19, 6, 0, NULL }, { 28, 19, 39, 25, 19, 14, 11, 6, 0, NULL }, ENDPATCH,
};
#define DISPLAY { kNone, kNone, kDisplayPatch, 0, 0 }
static const Layout kRoom = { { ALL(NULL, NULL), DISPLAY, ALL(NULL, NULL), ALL(NULL, NULL) }, PlaceDisplay, 0 };
static const Run kFightRows[] = { { -100, 0, 22, BACK }, { 0, 0, 22, 0 }, { 22, 20, 2, BACK }, END };
static const Layout kLastFight = { { ALL(kRound, kFightRows), DISPLAY, MIDDLE, MIDDLE }, PlaceDisplay, 0 };
// The one before it, in front of red clouds: above row 0 and below row 21 VRAM has other things.
static const Run kOnly22[] = ONLY(22);
static const Layout kRedFight = { { FILLED(kRound, kOnly22, FILL_FIGHT), DISPLAY, MIDDLE, MIDDLE }, PlaceDisplay, 0 };
#define RED_FIGHT 0x834BA36D // the sum of its first 3 rows

// Stripes in three colours that turn at every fourth row.
static const u16 kStripes[] = {
    0x010, 0x011, 0x012, 0x025, 0x026, 0x024, 0x025, 0x026, 0x024, 0x810, 0x811, 0x812,
    0x411, 0x410, 0x412, 0x026, 0x025, 0x024, 0x026, 0x025, 0x024, 0xC11, 0xC10, 0xC12,
};
// The same for the rows beside the title, so that they fit to its border.
static const u16 kStripesTitle[] = { // row -5 is row 0 of the artwork, column -10 column 0
    0x812, 0x810, 0x811, 0x412, 0x411, 0x410, 0x024, 0x026, 0x025, 0x011, 0x012, 0x010,
    0x026, 0x024, 0x025, 0x026, 0x024, 0x025, 0x811, 0x812, 0x810, 0x410, 0x412, 0x411,
};
static const Patch kCollectionPatch[] = {
    { -20, 0, 0, 30, 0, 0, 3, 8, 0, kStripes },
    { 30, 0, 50, 30, 0, 0, 3, 8, 0, kStripes },
    { 0, 20, 30, 30, 0, 0, 3, 8, 0, kStripes },
    { -20, -2, 50, 0, 0, 0, 3, 8, 0, kStripes },
    { 0, 0, 21, 3, 0, 0, 3, 8, 0, kStripes },
    { -20, -8, 50, -2, 0, 0, 3, 8, 0, kStripesTitle },
    { -10, -5, 11, -2, 0, 0, 21, 3, 0, NULL },
    ENDPATCH,
};
// It has five rows of fields here, one more than the original: see TallGrid(). What stood below them is that much lower, and
// all of it LIFT lines higher than it would be then: as much is free above it, up to the title, as below it.
// port/core/paint_room.inc shows rows two to five in the original's screen while the cursor is on the last one, and keeps
// what that has no room for 0x100 lines below.
#define ROW_HEIGHT 21
#define LIFT 11
#define PPU_ROOM_UP 0x1D0A // background 0 then
#define PPU_ROOM 0x1F02
static bool8 sRowsUp;
static bool PlaceCollection(const struct Sprite *a, int *dx UNUSED, int *dy)
{
    *dy -= LIFT;
    if (a->y >= 200)
        *dy -= 0x100;
    else if (a->y >= 120) // in the box
        *dy += ROW_HEIGHT;
    if (sRowsUp && (a->y >= 200 || a->y < 120))
        *dy += ROW_HEIGHT;
    return true;
}
static const Layout kCollection = { { { kOnly30, kOnly20, kCollectionPatch, 0, 0 }, { kOnly30, kOnly20, NULL, 0, ROW_HEIGHT - LIFT }, MIDDLE, MIDDLE }, PlaceCollection, 0 };

// How to play a sub-game: the picture ends in a blue bar.
static const Patch kHackPatch[] = { { -20, 18, 50, 20, 0, 18, 1, 2, 0, NULL }, { -20, 20, 50, 30, 0, 19, 1, 1, 0, NULL }, ENDPATCH };
static const Layout kHowTo = { { { kOnly30, kOnly20, kHackPatch, 0, 0, FALSE, 1 + FILL_HACK }, MIDDLE, MIDDLE, MIDDLE }, PlaceHowTo, 0 };
static const Patch kEatersPatch[] = {
    { 0, -10, 30, 0, 0, 0, 1, 1, 0, NULL }, // no more of the fork
    { -20, -10, 0, 18, 0, 0, 1, 18, SLANT, NULL }, { 30, -10, 50, 18, 29, 0, 1, 18, SLANT, NULL },
    ENDPATCH,
};
static const Layout kHowToEat = { { { kHold30, kHold20, kEatersPatch, 0, 0 }, MIDDLE, MIDDLE, MIDDLE }, PlaceHowTo, 0 };

static const Layout kHowToRide = { { { kOnly30, kOnly20, kHackPatch, 0, 0, FALSE, 1 + FILL_RIDE }, MIDDLE, MIDDLE, MIDDLE }, PlaceHowTo, 0 };
// A page of a comic. Its last picture is cut off by the right and the lower edge of the screen, and is here too;
// at the other sides there is more of the paper. The title stands on that.
static const Patch kComicPatch[] = { { -30, -20, 0, 20, 0, 0, 1, 1, 0, NULL }, { 0, -20, 30, 0, 0, 0, 1, 1, 0, NULL }, ENDPATCH };
static const Layout kComic = { { { kOnly30, kOnly20, kComicPatch, 80, 40 }, { kOnly30, kOnly20, NULL, -76, 10 }, MIDDLE, MIDDLE }, NULL, 0 };

// The arena is larger than the original screen.
static const Run kArenaRows[] = { { -100, 0, 1, 0 }, { 0, 0, 32, 0 }, { 32, 27, 3, 0 }, END };
// Background 2 is seen through a window only: how full the gauge is.
static const Layout kArena = { { ALL(kMirror32, kArenaRows), ALL(kMirror32, kArenaRows), ALL(kRound, kRound), MIDDLE }, PlaceCracks, 0 };
// The ground goes round. A crack is written into the map again at every third row; see Cracks().
static const Layout kGround = { { ALL(kRound, kRound), ALL(kRound, kRound), ALL(kOnly30, kOnly32), MIDDLE }, PlaceCracks, CRACKS };

// Wave Ride: a sea that goes on downwards, and the rest of its track.
// Above it rows of the same stars that no star is cut off at.
static const Run kSeaRows[] = { { -100, 1, 13, 0 }, { 0, 0, 32, 0 }, { 32, 31, 1, 0 }, END };
static const Run kNightRows[] = { { -100, 0, 12, 0 }, { 0, 0, 32, 0 }, { 32, 31, 1, 0 }, END };
static const Layout kWaveRide = { { ALL(kRound, kSeaRows), ALL(kRound, kNightRows), MIDDLE, MIDDLE }, PlaceRide, WAVES };

// The dining room ends at the lower edge. Above it there is more of the wall. The players' lamps are at
// the upper edge, like the display in a room.
#define ANIM_LAMP 0x367
static bool PlaceDining(const struct Sprite *a, int *dx UNUSED, int *dy)
{
    *dy = a->animId == ANIM_LAMP ? 8 : *dy + 32;
    return true;
}
static const Run kDiningRows[] = { { -100, 0, 1, 0 }, { 0, 0, 22, 0 }, { 22, 21, 1, 0 }, END };
static const Patch kDiningPatch[] = {
    { 0, -12, 32, 0, 3, 0, 1, 1, COLUMNS, NULL }, { 4, -12, 7, 0, 4, 0, 3, 1, COLUMNS, NULL }, { 25, -12, 28, 0, 25, 0, 3, 1, COLUMNS, NULL },
    { -20, 16, 0, 30, 0, 20, 1, 1, 0, NULL }, { 32, 16, 50, 30, 0, 20, 1, 1, 0, NULL },
    { 12, 0, 14, 1, 3, 0, 1, 1, COLUMNS, NULL }, { 18, 0, 21, 1, 3, 0, 1, 1, COLUMNS, NULL },
    ENDPATCH,
};
static const Layout kDining = { { { kMirror32, kDiningRows, kDiningPatch, 0, 32 }, { kOnly32, kDiningRows, NULL, 0, 32 },
                                  { kOnly30, kOnly20, NULL, 0, 32 }, { kOnly30, kOnly20, NULL, 0, 32 } }, PlaceDining, 0 };

// Help: a card on plain yellow.
static const Run kHelpRows[] = { { -100, 0, 1, 0 }, { 0, 0, 20, 0 }, { 20, 0, 1, 0 }, END };
static const Layout kHelp = { { ALL(kHold30, kHelpRows), MIDDLE, MIDDLE, MIDDLE }, NULL, 0 };

// Maps: names, buttons and arrows stand at the sides.
#define ANIM_ARROW 0x36E
static bool PlaceMap(const struct Sprite *a, int *dx, int *dy)
{
    if (a->animId == ANIM_ARROW) {
        *dx += a->variant == 1 ? 72 : a->variant == 3 ? -72 : 0;
        *dy += a->variant == 0 ? -32 : a->variant == 2 ? 32 : 0;
    }
    return true;
}
// The game moves the names of the ways out, and the Kirbys, but displays only those on its own screen.
// struct AreaMap of pause_area_map.c, as far as it is needed.
struct MapSprite { struct Sprite sprite; u8 area, filler[3]; s32 x, y; };
struct MapMemory {
    u8 filler[0x48];
    s8 found[10], filler2[0xCE];
    struct MapSprite kirby[4], ability[4], label[20];
    const void *room[4];
    u16 filler3[3];
    u8 area;
};
_Static_assert(offsetof(struct MapMemory, kirby) == 0x120 && offsetof(struct MapMemory, label) == 0x2C0
            && offsetof(struct MapMemory, area) == 0x6E6, "struct AreaMap");
#define MAP_MEMORY 0x714
#define MAP_LABELS ((const u8 *)0x08361A6E) // [area]: how many

static const struct MapMemory *FindAreaMap(void)
{
    const struct Task *t = gTaskPtrs[0];
    int n;

    for (n = 0; n < 200 && (uintptr_t)t - GBA_IWRAM_BASE <= GBA_IWRAM_SIZE - sizeof *t; n++) {
        if (t->priority == 0x1000 && !(t->flags & TASK_USE_EWRAM) && t->structOffset >= 4
         && t->structOffset <= GBA_IWRAM_SIZE - MAP_MEMORY) {
            const u8 *p = (const u8 *)(uintptr_t)(GBA_IWRAM_BASE + t->structOffset);
            const struct MapMemory *m = (const void *)p;

            if (((const struct IwramNode *)(p - 4))->state == -(MAP_MEMORY + 4) && m->area && m->area < 10)
                return m;
        }
        if (!t->next)
            break;
        t = (const void *)(uintptr_t)(GBA_IWRAM_BASE + t->next);
    }
    return NULL;
}

static void AddBeyond(const PpuWideScreen *s, const struct MapSprite *m, bool clipped)
{
    if ((u32)m->sprite.x + 29 > 288 || (u32)m->sprite.y + 15 > 190)
        PpuWideAddSprite(&m->sprite, s->left, s->top, clipped);
}

static void AddMapSprites(const PpuWideScreen *s)
{
    const struct MapMemory *m = FindAreaMap();
    int i;

    if (!m)
        return;
    for (i = 0; i < 4 && i < gNumKirbys; i++) {
        if (m->kirby[i].area != m->area)
            continue;
        if (gUnk_08350B30[gKirbys[i].ability].animId)
            AddBeyond(s, &m->ability[i], FALSE);
        AddBeyond(s, &m->kirby[i], FALSE);
    }
    for (i = 0; m->found[m->area] == 2 && i < MAP_LABELS[m->area]; i++)
        AddBeyond(s, &m->label[i], TRUE);
}

static const Patch kMapPatch[] = {
    { 5, -4, 25, -1, 5, 0, 20, 3, 0, NULL }, { -9, -4, -4, -1, 0, 0, 5, 3, 0, NULL }, { 34, -4, 39, -1, 25, 0, 5, 3, 0, NULL },
    { 0, 22, 30, 24, 0, 18, 30, 2, 0, NULL },
    ENDPATCH,
};
#define MAP_NAMES { kNone, kNone, kMapPatch, 0, 0 }
static const Layout kAreaMap = { { FILLED(kOnly32, kOnly22, FILL_AREA1), MAP_NAMES, MIDDLE, MIDDLE }, PlaceMap, 0 };
// The island floats in the sky, and its artwork ends below: it stands at the lower edge, with more sky above.
// Both are moved from the middle: the game scrolls it by 8 pixels.
#define WORLD_DOWN (PPU_WIDE_H - 40 - 22 * 8 + 8)
#define WORLD_RIGHT 8
static bool PlaceWorld(const struct Sprite *a UNUSED, int *dx, int *dy)
{
    *dx += WORLD_RIGHT;
    *dy += WORLD_DOWN;
    return true;
}
static const Layout kWorldMap = { { { kOnly32, kOnly22, NULL, WORLD_RIGHT, WORLD_DOWN, FALSE, 1 + FILL_WORLD }, MAP_NAMES, { kOnly32, kOnly22, NULL, WORLD_RIGHT, WORLD_DOWN }, MIDDLE }, PlaceWorld, 0 };

// By the sum of the whole map, or of its first 3 rows where the rest changes. The first one that fits
// counts: special ones before backgrounds that several screens share.
// bg: which background has it; 0: any.
#define COLLECTION 0x17E279D0
static const struct { u32 sum; const Layout *layout; u8 bg; } kKnown[] = {
    { 0x1E20A8F6, &kIntro }, { 0x2EF56F33, &kIntroLogo }, { 0xDBE43AEA, &kTitle }, { 0xEB1E7E00, &kMenu }, { 0x4F57088E, &kLake },
    { 0xD2AE24DF, &kFilmSky }, { 0x2A9EFDAE, &kFilmSky }, { 0xA72AC92C, &kFilmTunnel }, { 0xB19E900A, &kFilmClouds }, { 0x5DBE9EE0, &kFilmMeadow },
    { 0x7B80B0EE, &kHowTo }, { 0xE9158F79, &kHowToEat }, { 0x3803A81E, &kHowToRide }, { 0x3A7ED8D5, &kComic }, { 0x8E643D30, &kArena }, { 0x9FE7452C, &kGround }, { 0x4F1B0A9B, &kGround }, { 0x69BCAD91, &kDining }, { 0xC7A7E626, &kWaveRide }, { 0xB6EA3FCE, &kWorldMap },
    { 0x9D1AA0FC, &kAir }, { 0x8EA2312C, &kGate, 2 }, { 0x0836A951, &kPiece, 8 }, { 0x8EA2312C, &kNewMirror, 1 },
    { 0xC96D884E, &kTheEnd }, { 0x01734910, &kComplete }, { 0x71437947, &kChampion }, { 0x4494FCD8, &kGameOver },
    { 0x0CD88AD1, &kCable }, { 0xE9C3BE47, &kLinkError }, { 0x9FEF801A, &kLinkError }, { 0x5BE4A687, &kUsing, 8 },
    { 0x44060F4D, &kHelp }, { COLLECTION, &kCollection },
};

static PpuScreen sScreen;
static const Layout *sLast; // of the picture before
static PpuWideScreenStats sStats;

// ---- Backgrounds -----------------------------------------------------------------------------

// Of the first 3 rows, and of all.
static void Sum(const u16 *map, u32 out[2])
{
    u32 h = 0;
    int x, y;

    for (y = 0; y < 20; y++, map += 32) {
        for (x = 0; x < 30; x++)
            h = h * 31 + map[x];
        if (y == 2)
            out[0] = h;
    }
    out[1] = h;
}

// Which cell of the artwork stands at cell c.
static int Pick(const Run *r, int c)
{
    int from, n;

    if (r->how & ROUND)
        return c & 63;
    while (r[1].at <= c)
        r++;
    if (r->how & NOTHING)
        return NO_CELL;
    from = r->at == -100 ? r[1].at : r->at;
    n = (c - from) % r->count;
    if (n < 0)
        n += r->count;
    return r->how & BACK ? (r->from + r->count - 1 - n) | TURN : r->from + n;
}

// Unknown artwork: inside the original screen what the GBA shows there, `at` is the first cell of that.
static int PickUnknown(bool32 all, int c, int at, int count)
{
    int n = c - at;

    if (n >= 0 && n < count)
        return c & 63;
    if (!all)
        return NO_CELL;
    // On as the mirror image, and as the image of that further on.
    n %= 2 * count;
    if (n < 0)
        n += 2 * count;
    return n < count ? (at + n) & 63 : ((at + 2 * count - 1 - n) & 63) | TURN;
}

static bool32 Blank(const u8 *tiles, u32 limit, u16 e, bool32 is256)
{
    u32 at = (e & 0x3FF) * (is256 ? 64 : 32), i;

    if (at + 64 > limit)
        return TRUE;
    for (i = 0; i < (is256 ? 16 : 8); i++)
        if (((const u32 *)(tiles + at))[i])
            return FALSE;
    return TRUE;
}

// Does the artwork reach both sides of the original screen?
static bool32 Covers(const u8 *vram, u16 cnt)
{
    const u16 *map = (const u16 *)(vram + (cnt >> 8 & 31) * 0x800);
    u32 chars = (cnt >> 2 & 3) * 0x4000;
    int y, blank = 0;

    for (y = 0; y < 20; y++)
        blank += Blank(vram + chars, PPU_VRAM_SIZE - chars, map[y * 32], cnt & 0x80)
               + Blank(vram + chars, PPU_VRAM_SIZE - chars, map[y * 32 + 29], cnt & 0x80);
    return blank < 8;
}

static int Rest(int a, int b) { a %= b; return a < 0 ? a + b : a; }

// Row y of the background, from column x on. col: the columns of the artwork that stand there.
static void Patches(const Patch *p, const u16 *map, int y, int x, const s16 *col, u16 *out)
{
    for (; p->x1 > p->x0; p++) {
        int c, x0 = p->x0 > x ? p->x0 : x, x1 = p->x1 < x + PPU_SCREEN_COLS ? p->x1 : x + PPU_SCREEN_COLS, from, down;

        if (y < p->y0 || y >= p->y1)
            continue;
        if (p->list) {
            const u16 *row = p->list + (p->how & TURNED ? p->h - 1 - Rest(y, p->h) : Rest(y, p->h)) * p->w;

            int n = x0 < x1 ? Rest(x0, p->w) : 0;

            for (c = x0; c < x1; c++) {
                out[c - x] = row[n];
                if (++n == p->w)
                    n = 0;
            }
            continue;
        }
        from = (y - p->y0) % p->h;
        down = p->how & TURNED ? 0x800 : 0;
        if (down)
            from = p->h - 1 - from;
        if (p->how & COLUMNS) {
            for (c = 0; c < PPU_SCREEN_COLS; c++) {
                int n = (col[c] & 0xFF) - p->x0;

                if (col[c] != NO_CELL && n >= 0 && n < p->x1 - p->x0)
                    out[c] = map[(p->sy + from) * 32 + p->sx + n % p->w] ^ (col[c] & TURN ? 0x400 : 0);
            }
            continue;
        }
        if (p->how & SLANT) {
            for (c = x0; c < x1; c++) {
                int row = y + (p->x0 > 0 ? c - p->x0 + 1 : p->x1 - c);

                row = row < p->sy ? p->sy : row >= p->sy + p->h ? p->sy + p->h - 1 : row;
                out[c - x] = map[row * 32 + p->sx];
            }
            continue;
        }
        if (x0 < x1) {
            const u16 *row = map + (p->sy + from) * 32 + p->sx;
            int n = (x0 - p->x0) % p->w;
            bool32 back = p->how & BACK && (x0 - p->x0) / p->w & 1;

            for (c = x0; c < x1; c++) {
                out[c - x] = row[back ? p->w - 1 - n : n] ^ (back ? 0x400 : 0) ^ down;
                if (++n == p->w)
                    n = 0, back = p->how & BACK ? !back : FALSE;
            }
        }
    }
}

static bool32 HasPatch(const Patch *p, int y)
{
    for (; p->x1 > p->x0; p++)
        if (y >= p->y0 && y < p->y1)
            return TRUE;
    return FALSE;
}

// The rows above the original screen of the cracks in the ground. The game keeps only what is on the
// screen: the map moves up by 3 rows at a time. So the rows that go are kept here, only for the picture.
#define KEPT 6
static const u16 *CrackRow(const u16 *map, int y, int ground, bool32 *turned)
{
    static u16 kept[KEPT][32], last[8][32];
    static const u16 blank[8];
    static int count, before, moved;
    const u16 (*now)[32] = (const void *)map;
    int c, x, r;

    moved += (ground - before) & 0x1FF;
    before = ground;
    if (!memcmp(last, now, sizeof last)) {
        // The cracks keep their shape for a while, only the ground moves. One that has ended goes with it.
        for (; moved >= 8; moved -= 8)
            for (c = 0; c < 32; c++) {
                x = c & ~7;
                if (memcmp(&now[0][x], blank, sizeof blank) || memcmp(&now[1][x], blank, sizeof blank))
                    continue;
                for (r = 0; r < KEPT; r++)
                    kept[r][c] = r + 1 < KEPT ? kept[r + 1][c] : 0;
            }
    } else {
        if (!memcmp(last[3], now, 5 * sizeof last[0])) {
            memmove(kept, kept[3], (KEPT - 3) * sizeof kept[0]);
            memcpy(kept[KEPT - 3], last, 3 * sizeof last[0]);
            count = count + 3 > KEPT ? KEPT : count + 3;
        } else {
            count = 0;
        }
        memcpy(last, now, sizeof last);
        moved = 0;
    }
    if (y >= 0)
        return NULL;
    if (-y <= count)
        return kept[KEPT + y];
    *turned = TRUE;
    return count ? kept[KEPT - count] : now[-1 - y & 7];
}

// How far the train of enemies in background 2 or 3 of the intro has gone, 16 to 767. The game sets the
// map anew on the way: 512 pixels, 256, 512. At the end of the middle part it starts again from 0; the
// other background tells which it is.
static int Train(const u16 *io, int bg)
{
    int h = io[8 + bg * 2] & 0x1FF;
    bool32 other = io[4 + (bg ^ 1)] >> 14;

    if (io[4 + bg] >> 14)
        return h < 256 ? h : h + 256;
    return h >= 16 || (bg == 2) == other ? 256 + h : 512 + h;
}

// Wave Ride copies 32 columns of its track into the map. The track is a list of pieces of 32 columns
// each. Returns the number of the first column in the map, or -1 if that cannot be told.
#define TRACK_PIECE(n) ((const u16 *)0x08376854u + (n) * 0x500)
#define TRACK_PIECES 13
static const struct Unk_0812F91C *Ride(void)
{
    uintptr_t a = (uintptr_t)gUnk_03000530;

    return a >= 0x02000000 && a < 0x02040000 - sizeof(struct Unk_0812F91C) || a >= 0x03000000 && a < 0x03008000 - sizeof(struct Unk_0812F91C)
        ? (const void *)a : NULL;
}

static const u16 *TrackColumn(const struct Unk_0812F91C *v, int c)
{
    int piece = c < 0 || c >> 5 >= (int)sizeof v->unk52C ? 0 : v->unk52C[c >> 5];

    return TRACK_PIECE(piece < TRACK_PIECES ? piece : 0) + (c & 31);
}

static int TrackAt(const u16 *map)
{
    static const s8 try[] = { 0, -1, 1, -2, 2 };
    const struct Unk_0812F91C *v = Ride();
    u32 i;

    if (!v)
        return -1;
    for (i = 0; i < ARRAY_COUNT(try); i++) {
        int first = (-v->unk8[0] >> 5) + try[i], x, y;

        for (x = 0; x < 32 && first >= 0; x++) {
            const u16 *a = TrackColumn(v, first + x);

            for (y = 0; y < 32 && a[y * 32] == map[y * 32 + x]; y++)
                ;
            if (y < 32)
                break;
        }
        if (x == 32)
            return first;
    }
    return -1;
}

// ---- What stands around a picture --------------------------------------------------------------

#define FILL_W 512
#define FILL_H 256
static uint8_t sFill[FILL_W * FILL_H] __attribute__((aligned(32))), sArt[256 * 256] __attribute__((aligned(32)));

// A number for the artwork: all of its map and of the tiles in it. What else is in the video memory does not
// count: the game changes that all the time, for other backgrounds. seen: the tiles that are in it, a bit each.
static u32 SumArt(const PpuWideFill *f, const u8 *vram, u16 cnt, const u16 *map, int stride, u32 seen[32])
{
    u32 chars = (cnt >> 2 & 3) * 0x4000, size = cnt & 0x80 ? 64 : 32, h = cnt;
    int x, y;

    vram += chars;
    map += (f->sy >> 3) * stride + (f->sx >> 3);
    for (y = 0; y < f->sh; y += 8, map += stride) {
        for (x = 0; x < f->sw; x += 8) {
            u32 e = map[x >> 3], n = e & 0x3FF;
            const u32 *tile = (const u32 *)(vram + n * size), *end = tile + size / 4;

            h = (e ^ (h >> 15 | h << 17)) * 0x9E3779B1;
            if (seen[n >> 5] >> (n & 31) & 1 || chars + n * size + 64 > PPU_VRAM_SIZE)
                continue;
            seen[n >> 5] |= 1u << (n & 31);
            for (; tile < end; tile += 8) { // one other word always gives another number
                h = (tile[0] ^ (h >> 15 | h << 17)) * 0x9E3779B1 + tile[1];
                h = (tile[2] ^ (h >> 15 | h << 17)) * 0x9E3779B1 + tile[3];
                h = (tile[4] ^ (h >> 15 | h << 17)) * 0x9E3779B1 + tile[5];
                h = (tile[6] ^ (h >> 15 | h << 17)) * 0x9E3779B1 + tile[7];
            }
        }
    }
    return h;
}

// A number for its map alone.
static u32 SumCells(const PpuWideFill *f, u16 cnt, const u16 *map, int stride)
{
    u32 h = cnt;
    int x, y;

    map += (f->sy >> 3) * stride + (f->sx >> 3);
    for (y = 0; y < f->sh; y += 8, map += stride)
        for (x = 0; x < f->sw >> 3; x++)
            h = (map[x] ^ (h >> 15 | h << 17)) * 0x9E3779B1;
    return h;
}

// From katam_lean.c, if the program has it: a number for each KB of video memory below COUNTED. As long as it is the
// same, so is the memory.
const u32 *KatamLeanVram(void) __attribute__((weak));
#define COUNTED 0xB000

// Whether the tiles in seen are those of the last call with note. Only for tiles of four bits: 32 of them are one KB.
static bool32 SameArt(const u8 *vram, u16 cnt, const u32 seen[32], bool32 note)
{
    static u32 number[32];
    const u32 *now = KatamLeanVram && vram == (const u8 *)GBA_VRAM_BASE && !(cnt & 0x80) ? KatamLeanVram() : NULL;
    u32 first = (cnt >> 2 & 3) * 16, i;

    if (!now)
        return FALSE;
    for (i = 0; i < 32; i++) {
        if (!seen[i])
            continue;
        if (first + i >= COUNTED / 0x400 || (!note && number[i] != now[first + i]))
            return FALSE;
        number[i] = now[first + i];
    }
    return TRUE;
}

// SumArt(), without looking at tiles that are known to be the same.
static u32 ArtNumber(const PpuWideFill *f, const u8 *vram, u16 cnt, const u16 *map, int stride)
{
    static const PpuWideFill *of;
    static u32 seen[32], cells, sum;
    static bool32 counted;
    u32 now = SumCells(f, cnt, map, stride);

    if (f != of || !counted || now != cells || !SameArt(vram, cnt, seen, FALSE)) {
        memset(seen, 0, sizeof seen);
        sum = SumArt(f, vram, cnt, map, stride, seen);
        counted = SameArt(vram, cnt, seen, TRUE);
        cells = now;
        of = f;
    }
    return sum;
}

// Four pixels of four bits as palette numbers. pal: 16 times the palette.
static inline u32 Numbers(u32 v, u32 pal)
{
    v = (v | v << 8) & 0x00FF00FF;
    v = (v | v << 4) & 0x0F0F0F0F;
    return v | ((v + 0x0F0F0F0F) >> 4 & 0x01010101) * pal; // 0 stays 0
}

// The artwork of the background as palette numbers.
static void Unpack(const PpuWideFill *f, const u8 *vram, u16 cnt, const u16 *map, int stride)
{
    u32 chars = (cnt >> 2 & 3) * 0x4000, limit = PPU_VRAM_SIZE - chars;
    int x, y, i;

    vram += chars;
    map += (f->sy >> 3) * stride + (f->sx >> 3);
    for (y = 0; y < f->sh; y += 8, map += stride) {
        for (x = 0; x < f->sw; x += 8) {
            u16 e = map[x >> 3];
            u32 at = (e & 0x3FF) * (cnt & 0x80 ? 64 : 32), pal = e >> 12 << 4;
            int down = e & 0x800 ? 7 : 0;

            if (at + 64 > limit)
                continue;
            for (i = 0; i < 8; i++) {
                u32 *out = (u32 *)&sArt[(y + (i ^ down)) * f->sw + x], a, b;

                if (cnt & 0x80) {
                    a = ((const u32 *)(vram + at))[i * 2];
                    b = ((const u32 *)(vram + at))[i * 2 + 1];
                } else {
                    b = ((const u32 *)(vram + at))[i];
                    a = Numbers(b & 0xFFFF, pal);
                    b = Numbers(b >> 16, pal);
                }
                if (e & 0x400) {
                    out[0] = __builtin_bswap32(b);
                    out[1] = __builtin_bswap32(a);
                } else {
                    out[0] = a;
                    out[1] = b;
                }
            }
        }
    }
}

// n pixels one by one, backwards if step is -1.
static inline void Copy(u8 *out, const u8 *in, int n, int step)
{
    for (; n >= 4; n -= 4, in += 4 * step, out += 4) {
        u8 a = in[0], b = in[step], c = in[2 * step], d = in[3 * step];

        out[0] = a, out[1] = b, out[2] = c, out[3] = d;
    }
    for (; n > 0; n--, in += step)
        *out++ = *in;
}

static inline int Around(int a, int size) // Rest() for what is not far away, without a division
{
    while (a < 0)
        a += size;
    while (a >= size)
        a -= size;
    return a;
}

// The pieces that change with every pixel: beyond the artwork back into it, or turned.
static __attribute__((noinline)) void TakeEach(const PpuWideFill *f, const int16_t *piece, int x, int y, int end, u8 *out)
{
    int edge = piece[0] >> 2, sx, sy = y - piece[2];

    if (edge == PPU_FILL_ABOUT) {
        int a = x - f->ox - f->cx, b = y - f->oy - f->cy, u = a * piece[1] - b * piece[2] + 128, v = a * piece[2] + b * piece[1] + 128;

        for (; x < end; x++, u += piece[1], v += piece[2]) {
            sx = f->cx + (u >> 8);
            sy = f->cy + (v >> 8);
            if ((unsigned)sx < (unsigned)f->sw && (unsigned)sy < (unsigned)f->sh)
                out[x] = sArt[sy * f->sw + sx];
        }
        return;
    }
    if (y < f->fy)
        sy = f->fy - f->oy + ((f->fy - 1 - y) * edge >> 4);
    else if (y >= f->fy + f->fh)
        sy = f->fy + f->fh - 1 - f->oy - ((y - f->fy - f->fh) * edge >> 4);
    for (; x < end; x++) {
        if (x < f->fx)
            sx = f->fx - f->ox + ((f->fx - 1 - x) * edge >> 4);
        else if (x >= f->fx + f->fw)
            sx = f->fx + f->fw - 1 - f->ox - ((x - f->fx - f->fw) * edge >> 4);
        else
            sx = x - f->ox;
        if (f->wrapx)
            sx = Rest(sx, f->sw);
        if ((unsigned)sx < (unsigned)f->sw && (unsigned)sy < (unsigned)f->sh)
            out[x] = sArt[sy * f->sw + sx];
    }
}

// Pixels x to end - 1 of row y, all from the same piece.
static inline void Take(const PpuWideFill *f, const int16_t *piece, int x, int y, int end, u8 *out)
{
    int how = piece[0] & 3, edge = piece[0] >> 2, sx = x - piece[1], sy = y - piece[2], w = f->sw;

    if (edge == PPU_FILL_DRAWN) {
        if (end - x >= 24)
            memset(out + x, piece[1], end - x);
        else
            for (; x < end; x++)
                out[x] = piece[1];
        return;
    }
    if (edge) {
        TakeEach(f, piece, x, y, end, out);
        return;
    }
    if (f->wrapy)
        sy = Around(sy, f->sh);
    if (how & 2)
        sy = f->sh - 1 - sy;
    if ((unsigned)sy >= (unsigned)f->sh)
        return;
    if (f->wrapx) {
        sx = Around(sx, w);
    } else {
        if (sx < 0)
            x -= sx, sx = 0;
        if (end - x > w - sx)
            end = x + w - sx;
    }
    while (x < end) { // up to where the artwork begins again
        int n = min(end - x, w - sx);
        const u8 *in = sArt + sy * w;

        if (how & 1)
            Copy(out + x, in + w - 1 - sx, n, -1);
        else
            Copy(out + x, in + sx, n, 1);
        x += n;
        sx = 0;
    }
}

typedef struct { int16_t end; uint16_t piece; } Span; // from the end of the span before it

static void Assemble(const PpuWideFill *f)
{
    static Span rows[2][FILL_W + 1];
    Span *above = rows[0], *row = rows[1]; // above: where to go on in the row above
    const uint16_t *run = f->run, *last = run + f->runs;
    int x = 0, y = 0, w = f->w, count = 0, i;

    memset(sFill, 0, w * f->h);
    above->end = w;
    above->piece = 0;
    while (run < last) {
        int n = *run & 0x8000 ? *run & 0x7FFF : (*run & 31) + 1, p = *run & 0x8000 ? -1 : *run >> 5;

        run++;
        while (n) {
            int end = x + n < w ? x + n : w, is = p;

            if (p < 0) { // as above, as far as it is one span there
                while (above->end <= x)
                    above++;
                is = above->piece;
                if (end > above->end)
                    end = above->end;
            }
            n -= end - x;
            x = end;
            if (!count || row[count - 1].piece != is)
                row[count++].piece = is;
            row[count - 1].end = x;
            if (x == w) {
                u8 *out = sFill + y * w;

                for (i = x = 0; i < count; x = row[i++].end)
                    if (row[i].piece)
                        Take(f, f->piece[row[i].piece], x, y, row[i].end, out);
                above = row;
                row = above == rows[0] ? rows[1] : rows[0];
                x = count = 0;
                if (++y == f->h)
                    return; // whatever the runs say
            }
        }
    }
}

static const PpuWideFill *sFillOf; // what is in sFill

// Assembled once, and again if the artwork has changed. x, y: where cell 0, 0 of the background is.
static const PpuWideFill *Fill(const PpuWideScreen *s, int bg, int number, const u16 *map, int stride, int x, int y)
{
    static u32 last;
    static int before, turns;
    const PpuWideFill *f = &kPpuWideFill[number];
    u16 cnt = s->scene->io[4 + bg];
    PpuScreenFill *out = &sScreen.fill;
    u32 sum;

    // Nothing that the table could say may lead beyond the memory here, or keep Assemble() going forever.
    if (!f->run || f->w <= 0 || f->w > FILL_W || f->h <= 0 || f->h > FILL_H || f->sw <= 0 || f->sh <= 0
        || f->sw * f->sh > (int)sizeof sArt)
        return NULL;
    sum = ArtNumber(f, s->c->vram, cnt, map, stride);
    if (sum != last || f != sFillOf) {
        Unpack(f, s->c->vram, cnt, map, stride);
        Assemble(f);
        last = sum;
        sFillOf = f;
        sStats.filled++;
    }
    out->px = sFill;
    out->bg = bg;
    out->w = f->w;
    out->h = f->h;
    out->x = x + f->sx - f->ox;
    out->y = y + f->sy - f->oy;
    out->round_x = f->wrapx;
    out->round_y = f->wrapy;
    out->hole_x = f->fx;
    out->hole_y = f->fy;
    out->hole_w = f->fw;
    out->hole_h = f->fh;
    if (f->wrapx && f->w > f->sw) { // goes round after twice the way of the artwork
        turns += (s8)(x - before);
        before = x;
        out->x += ((turns - x) & 0x100);
    }
    return f;
}

// The Collection Room with five rows, from the original's four: after line 88 of its screen comes a row again, and then the
// rest. The stripes behind it do not move. They are colours 4 to 6; everything from line FIRST on is made anew.
static void TallGrid(const PpuWideScreen *s)
{
    enum { FIRST = 8, TOP = 24, NEW = 89, H = PPU_WIDE_H - 40 - FIRST }; // above TOP the original has its title
    static const PpuWideFill art = { .sw = PPU_W, .sh = PPU_H };
    static u32 last;
    const u8 *vram = s->c->vram;
    const u16 *map = (const u16 *)(vram + 0x1F * 0x800);
    PpuScreenFill *out = &sScreen.fill;
    u32 sum = ArtNumber(&art, vram, PPU_ROOM, map, 32);
    int x, y, r;

    if (sum != last || sFillOf != &art) {
        Unpack(&art, vram, PPU_ROOM, map, 32);
        for (y = 0; y < H; y++) {
            int line = FIRST + y, from = line + LIFT;
            const u16 *cells = &kStripes[(line >> 3 & 7) * 3];
            u8 *px = sFill + y * PPU_WIDE_W;

            if (from >= NEW)
                from -= from < NEW + ROW_HEIGHT ? 2 * ROW_HEIGHT : ROW_HEIGHT;

            for (x = 0; x < PPU_WIDE_W; x++) {
                int column = x - (PPU_WIDE_W - PPU_W) / 2;
                bool32 inside = column >= 0 && column < PPU_W && from >= TOP && from < PPU_H;
                u8 v = inside ? sArt[from * PPU_W + column] : 0;

                if (!inside || (v >= 4 && v <= 6)) {
                    u16 e = cells[Rest(column >> 3, 3)];
                    int cx = e & 0x400 ? 7 - (column & 7) : column & 7, cy = e & 0x800 ? 7 - (line & 7) : line & 7;

                    v = vram[(e & 0x3FF) * 32 + cy * 4 + cx / 2] >> (cx & 1) * 4 & 15;
                }
                px[x] = v;
            }
        }
        last = sum;
        sFillOf = &art;
        sStats.filled++;
    }
    memset(out, 0, sizeof *out);
    out->px = sFill;
    out->w = PPU_WIDE_W;
    out->h = H;
    out->y = PPU_WIDE_H - H;
    for (r = 0; r < PPU_SCREEN_ROWS; r++)
        if (sScreen.tiles[0].y + r * 8 >= out->y)
            sScreen.tiles[0].first[r] = sScreen.tiles[0].end[r] = 0;
}

static void BuildTiles(const PpuWideScreen *s, int bg, const Layer *l, u8 how)
{
    PpuScreenTiles *t = &sScreen.tiles[bg];
    u16 cnt = s->scene->io[4 + bg];
    const u16 *map = (const u16 *)(s->c->vram + (cnt >> 8 & 31) * 0x800);
    bool32 wide = cnt >> 14 & 1, tall = cnt >> 15 & 1;
    int h = s->scene->io[8 + bg * 2] & 0x1FF, v = s->scene->io[9 + bg * 2] & 0x1FF;
    const Run *rx = l->x, *ry = l->y;
    bool32 known = rx && ry, all = FALSE, train = how & TRAIN && bg >= 2, cracks = how & CRACKS && bg == 2;
    int track = how & WAVES && bg == 0 ? TrackAt(map) : -1;
    bool32 gate = how & WAVES && bg == 0 && track < 0; // the end of the track, once
    s16 col[PPU_SCREEN_COLS], at[PPU_SCREEN_COLS]; // at: where in a row of the map, or -1
    u16 flip[PPU_SCREEN_COLS];
    int i, r, u, w, dx = l->dx, stride = 32;
    const PpuWideFill *fill = NULL;

    if (train) {
        if (wide)
            map += 0x400;
        wide = FALSE;
        h = Train(s->scene->io, bg);
        dx = 60 - (h - 16) * 120 / 751; // from one side of the picture to the other
    }
    if (!train && wide && h == 0x100) { // shows its second half
        map += 0x400;
        wide = FALSE;
        h = 0;
    }
    if (l->sky) {
        map = gRoomTiledBGs[gRoomProps[GATE_ROOM].backgroundIdx]->tilemap;
        stride = 30;
    }
    if (!known) {
        all = Covers(s->c->vram, cnt);
        sStats.unknown++;
    }
    // The registers count round. A picture that is moved up a little has a small negative number.
    if (!train && h >= (wide ? 0x180 : 0x100))
        h -= 0x200;
    if (v >= (tall ? 0x180 : 0x100))
        v -= 0x200;
    u = h - s->left - dx;
    w = v - s->top - l->dy;
    t->x = -16 - (u & 7);
    t->y = -(w & 7);
    t->shift = NULL;
    u = (u >> 3) - 2;
    w >>= 3;
    if (l->fill) {
        const struct MapMemory *m = l->fill == 1 + FILL_AREA1 ? FindAreaMap() : NULL;

        fill = Fill(s, bg, l->fill - 1 + (m ? m->area - 1 : 0), map, stride, s->left + dx - h, s->top + l->dy - v - (l->sky ? SKY_ROW * 8 : 0));
    }
    for (i = 0; i < PPU_SCREEN_COLS; i++)
        col[i] = known ? Pick(rx, u + i) : PickUnknown(all, u + i, h >> 3, h & 7 ? 31 : 30);
    if (fill && !fill->wrapx) // columns that are drawn anew
        for (i = 0; i < PPU_SCREEN_COLS; i++) {
            int x = (u + i) * 8 - fill->sx + fill->ox;

            if (x < fill->fx || x >= fill->fx + fill->fw)
                col[i] = NO_CELL;
        }
    for (i = 0; i < PPU_SCREEN_COLS; i++) {
        at[i] = col[i] == NO_CELL ? -1 : (col[i] & 31) + (wide && col[i] & 32 ? 0x400 : 0);
        flip[i] = col[i] & TURN ? 0x400 : 0;
    }
    for (r = 0; r < PPU_SCREEN_ROWS; r++) {
        int row = known ? Pick(ry, w + r) : PickUnknown(all, w + r, v >> 3, v & 7 ? 21 : 20), first = 0, end = PPU_SCREEN_COLS;
        u16 *out = t->cell[r];
        int turn = row & TURN ? 0x800 : 0;
        const u16 *in;

        if (fill && !fill->wrapy) { // rows that are drawn anew
            int y = (w + r + (l->sky ? SKY_ROW : 0)) * 8 - fill->sy + fill->oy;

            if (y < fill->fy || y >= fill->fy + fill->fh)
                row = NO_CELL;
        }

        if (cracks) {
            bool32 turned = FALSE;
            const u16 *above = CrackRow(map, w + r, s->scene->io[11], &turned);

            if (above) {
                for (i = 0; i < PPU_SCREEN_COLS; i++)
                    out[i] = col[i] == NO_CELL ? PPU_SCREEN_NO_TILE : above[col[i] & 31] ^ (turned ? 0x800 : 0);
                t->first[r] = 0;
                t->end[r] = PPU_SCREEN_COLS;
                continue;
            }
        }
        if (row == NO_CELL && (!l->patch || (!gate && track < 0 && !HasPatch(l->patch, w + r)))) {
            t->first[r] = t->end[r] = 0;
            continue;
        }
        if (row == NO_CELL)
            row = 0, turn = NO_CELL;
        row &= 0xFF;
        in = map + (row & 31) * stride + (tall && row & 32 ? wide ? 0x800 : 0x400 : 0);
        if (gate)
            for (i = 0; i < PPU_SCREEN_COLS; i++)
                out[i] = u + i < 32 && u + i >= 0 ? map[((w + r) & 31) * 32 + u + i] : 0;
        else if (track >= 0)
            for (i = 0; i < PPU_SCREEN_COLS; i++)
                out[i] = TrackColumn(Ride(), track + u + i)[(row & 31) * 32] ^ turn;
        else if (turn == NO_CELL)
            memset(out, 0xFF, PPU_SCREEN_COLS * sizeof *out); // PPU_SCREEN_NO_TILE
        else
            for (i = 0; i < PPU_SCREEN_COLS; i++)
                out[i] = at[i] < 0 ? PPU_SCREEN_NO_TILE : in[at[i]] ^ turn ^ flip[i];
        if (l->patch)
            Patches(l->patch, map, w + r, u, col, out);
        while (first < end && out[first] == PPU_SCREEN_NO_TILE)
            first++;
        while (end > first && out[end - 1] == PPU_SCREEN_NO_TILE)
            end--;
        t->first[r] = first;
        t->end[r] = end;
    }
}

static void BuildTurned(const PpuWideScreen *s, int bg, const Layer *l)
{
    PpuScreenTurned *t = &sScreen.turn[bg - 2];
    const PpuLine *line = &s->c->line[0];
    int x = s->left + l->dx, y = s->top + l->dy;

    t->pa = line->io[16 + (bg - 2) * 8];
    t->pb = line->io[17 + (bg - 2) * 8];
    t->pc = line->io[18 + (bg - 2) * 8];
    t->pd = line->io[19 + (bg - 2) * 8];
    t->x = line->ax[bg - 2] - t->pa * x - t->pb * y;
    t->y = line->ay[bg - 2] - t->pc * x - t->pd * y;
}

// Lines that the game shifts one by one while it draws, as if the original screen went on.
static void BuildShift(const PpuWideScreen *s, int bg)
{
    static s8 shift[4][PPU_WIDE_H];
    int reg = 8 + bg * 2, y, base = s->c->line[0].io[reg];
    bool32 any = FALSE;

    for (y = 1; s->c->same == PPU_LINES_OWN && y < PPU_H; y++)
        any |= s->c->line[y].io[reg] != base;
    if (!any)
        return;
    for (y = 0; y < PPU_WIDE_H; y++) {
        int from = y - s->top, by;

        if (from < 0)
            from = -from;
        if (from >= PPU_H)
            from = 2 * PPU_H - 1 - from;
        by = (s16)((base - s->c->line[from].io[reg]) << 7) >> 7;
        shift[bg][y] = by < -PPU_SCREEN_SHIFT ? -PPU_SCREEN_SHIFT : by > PPU_SCREEN_SHIFT ? PPU_SCREEN_SHIFT : by;
    }
    sScreen.tiles[bg].shift = shift[bg];
}

// ---- Windows ---------------------------------------------------------------------------------

// One that ends at a side of the original screen ends at that side of the picture.
static void BuildWindow(const PpuWideScreen *s, int n)
{
    PpuScreenWindow *w = &sScreen.window[n];
    u16 h = s->scene->io[32 + n], v = s->scene->io[34 + n];
    int left = h >> 8, right = h & 0xFF, top = v >> 8, bottom = v & 0xFF;

    if (right > PPU_W || right < left)
        right = PPU_W;
    if (bottom > PPU_H || bottom < top)
        bottom = PPU_H;
    if (left >= right || top >= bottom) {
        w->left = w->right = w->top = w->bottom = 0;
        return;
    }
    w->left = left ? left + s->left : 0;
    w->right = right < PPU_W ? right + s->left : PPU_WIDE_W;
    w->top = top ? top + s->top : 0;
    w->bottom = bottom < PPU_H ? bottom + s->top : PPU_WIDE_H;
}

// ---- The screen ------------------------------------------------------------------------------

static const Layout *FindLayout(const PpuWideScreen *s, u32 on)
{
    const u16 *io = s->scene->io;
    u32 sum[4][2], i;
    int bg;
#define KNOWN(n, l) (sStats.layout = (n), sLast = (l))

    // Backgrounds of a room are maps too large to know. The display tells.
    if ((io[0] & 7) == 1 && io[4] == 0x1F03 && io[5] == 0x1C04)
    {
        Sum((const u16 *)(s->c->vram + 0x1F * 0x800), sum[0]);
        return sum[0][0] == RED_FIGHT ? KNOWN(RED_FIGHT, &kRedFight) : KNOWN(1, &kLastFight);
    }
    if (s->in_room && on & 2 && io[5] == 0x1C04)
        return KNOWN(2, &kRoom);
    if (!on)
        return KNOWN(3, s->in_room ? NULL : &kAir);
    for (bg = 0; bg < 4; bg++)
        Sum((const u16 *)(s->c->vram + (io[4 + bg] >> 8 & 31) * 0x800), sum[bg]);
    for (i = 0; i < ARRAY_COUNT(kKnown); i++)
        for (bg = 0; bg < 4; bg++)
            if (on >> bg & 1 && (!kKnown[i].bg || kKnown[i].bg >> bg & 1) && (kKnown[i].sum == sum[bg][0] || kKnown[i].sum == sum[bg][1]))
                return KNOWN(kKnown[i].sum, kKnown[i].layout);
    // The area maps have 11 pictures but always the same registers.
    if (io[4] == 0x1606 && io[5] == 0x1708)
        return KNOWN(4, &kAreaMap);
    // The artwork that tells can be switched off for a moment.
    for (i = 0; !s->entered && sLast && i < ARRAY_COUNT(kKnown); i++)
        for (bg = 0; bg < 4; bg++)
            if (kKnown[i].layout == sLast && (kKnown[i].sum == sum[bg][0] || kKnown[i].sum == sum[bg][1]))
                return sLast;
    return KNOWN(0, NULL);
}

// The bar for a message at the lower edge goes on in its own colour. The map has no tile for that: a long
// message fills all of the original screen.
static void DrawBar(const PpuWideScreen *s)
{
    int y = 21 * 8 - (s->scene->io[9] & 0x1FF) + s->top + 40, end = y + 16, x;

    for (; y < end; y++) {
        uint16_t *line = s->pixels + y * (int)s->stride;

        if (y < 0 || y >= PPU_WIDE_H)
            continue;
        for (x = 0; x < s->left; x++)
            line[x] = line[s->left];
        for (x = s->left + PPU_W; x < PPU_WIDE_W; x++)
            line[x] = line[s->left];
    }
}

static uint16_t *Pixel(const PpuWideScreen *s, int x, int y) { return s->pixels + (s->top + y) * (int)s->stride + s->left + x; }

// From a point at the edge of the artwork towards the middle, until there is a ray and not a figure.
static uint16_t RayAt(const PpuWideScreen *s, const Rays *r, int x, int y, int down, uint16_t a, uint16_t b)
{
    int dx = (r->x - x) * 16, dy = (r->y - y) * 16, n;

    x = x * 256 + 128;
    y = y * 256 + 128;
    for (n = 0; n < 12; n++, x += dx, y += dy) {
        uint16_t p = *Pixel(s, x >> 8, (y >> 8) + down);

        if (p == a || p == b)
            return p;
    }
    return a;
}

// Every point outside has the colour of the point where the line to the middle meets the artwork.
static void DrawRays(const PpuWideScreen *s, const Rays *r, int down)
{
    static uint16_t top[PPU_W], left[PPU_H], right[PPU_H];
    static s32 part[PPU_WIDE_W]; // 65536: at the edge
    uint16_t a = *Pixel(s, r->ax, r->ay + down), b = *Pixel(s, r->bx, r->by + down);
    uint16_t empty = s->pixels[0];
    int i, x, y, y1 = r->bottom + down + s->top;

    for (i = 0; i < PPU_W; i++)
        top[i] = RayAt(s, r, i, r->top, down, a, b);
    for (i = r->top; i < r->bottom; i++) {
        left[i] = RayAt(s, r, 0, i, down, a, b);
        right[i] = RayAt(s, r, PPU_W - 1, i, down, a, b);
    }
    for (i = 0; i < PPU_WIDE_W; i++) {
        x = i - s->left;
        part[i] = x < 0 ? (r->x << 16) / (r->x - x) : x >= PPU_W ? ((PPU_W - 1 - r->x) << 16) / (x - r->x) : 65536;
    }
    for (i = 0; i < y1 && i < PPU_WIDE_H; i++) {
        uint16_t *out = s->pixels + i * s->stride;
        s32 up;

        y = i - s->top - down;
        up = y < r->top ? ((r->y - r->top) << 16) / (r->y - y) : 65536;
        for (x = 0; x < PPU_WIDE_W; x++) {
            if (r->behind && out[x] != empty)
                continue;
            if (up < part[x])
                out[x] = top[r->x + ((x - s->left - r->x) * up >> 16)];
            else if (part[x] < 65536)
                out[x] = (x < s->left ? left : right)[min(r->y + ((y - r->y) * part[x] >> 16), r->bottom - 1)];
        }
    }
    for (i = r->cut0 + 1; i < r->cut1; i++) {
        *Pixel(s, -1, i + down) = *Pixel(s, 0, r->cut0 + 2 + down);
        if (i > r->cut0 + 3 && i < r->cut1 - 3)
            *Pixel(s, -2, i + down) = *Pixel(s, 0, r->cut0 + 2 + down);
    }
}

// An arm that the upper edge of the artwork cuts off gets a round end.
static void CloseArm(const PpuWideScreen *s, int x, int down)
{
    static const struct { s8 y, line, inside, inside_end, end; } kRow[] = {
        { 0, 0, 3, 12, 15 }, { -1, 1, 5, 10, 14 }, { -2, 2, 13, 13, 13 }, { -3, 4, 11, 11, 11 },
    };
    uint16_t line = *Pixel(s, x + 7, down), skin = *Pixel(s, x + 7, down + 5);
    u32 i;
    int c;

    if (line == skin || *Pixel(s, x + 5, down) != line || *Pixel(s, x + 9, down) != line)
        return; // something stands in front of it
    for (i = 0; i < ARRAY_COUNT(kRow); i++)
        for (c = kRow[i].line; c < kRow[i].end; c++)
            *Pixel(s, x + c, down + kRow[i].y) = c >= kRow[i].inside && c < kRow[i].inside_end ? skin : line;
}

// The frame around the help card stops 4 pixels above the lower edge of the original screen. Here it goes
// around the corner, as at the top, and comes back to the card at the left.
static void CloseCard(const PpuWideScreen *s)
{
    static const u8 kCorner[7][8] = { // from column 222, row 156: 1: line, 2: its soft edge
        { 0, 0, 0, 0, 0, 2, 1, 1 }, { 0, 0, 0, 0, 0, 1, 1, 2 }, { 0, 0, 0, 0, 2, 1, 1, 0 }, { 0, 0, 0, 2, 1, 1, 2, 0 },
        { 0, 2, 1, 1, 1, 2, 0, 0 }, { 1, 1, 1, 1, 2, 0, 0, 0 }, { 1, 1, 2, 0, 0, 0, 0, 0 },
    };
    enum { RIGHT = 222, LEFT = 38 }; // the left corner ends before this column
    uint16_t ink[3] = { *Pixel(s, 225, 150), *Pixel(s, 228, 150), *Pixel(s, 20, 150) };
    int x, y;

    if (ink[0] == ink[1] || *Pixel(s, 228, 155) != ink[1] || *Pixel(s, 228, 156) != ink[0])
        return;
    for (y = 0; y < 7; y++) {
        for (x = 0; x < 8; x++)
            if (kCorner[y][x]) {
                *Pixel(s, RIGHT + x, 156 + y) = ink[kCorner[y][x]];
                *Pixel(s, LEFT - 1 - x, 156 + y) = ink[kCorner[y][x]];
            }
        for (x = LEFT; y > 4 && x < RIGHT; x++)
            *Pixel(s, x, 156 + y) = ink[1];
    }
}

void PpuWideScreenDraw(PpuWideScreen *s)
{
    static const Layer unknown;
    const u16 *io = s->scene->io;
    u32 mode = io[0] & 7, on = io[0] >> 8 & 15, turned = mode == 1 ? 4 : mode == 2 ? 12 : 0;
    const Layout *l;
    int bg;

    if (mode == 1)
        on &= 7;
    else if (mode == 2)
        on &= 12;
    else if (mode > 2)
        on = 0;
    sStats.frames++;
    sRowsUp = on & 1 && io[4] == PPU_ROOM_UP;
    if (sRowsUp) { // the background with all of the original's rows is still there
        u32 sum[2];

        Sum((const u16 *)(s->c->vram + 0x1F * 0x800), sum);
        sRowsUp = sum[0] == COLLECTION || sum[1] == COLLECTION;
        if (sRowsUp)
            s->scene->io[4] = PPU_ROOM;
    }
    l = FindLayout(s, on & ~turned);
    sScreen.layers = on;
    sScreen.turned = turned;
    sScreen.fill.px = NULL;
    for (bg = 0; bg < 4; bg++) {
        const Layer *layer = l ? &l->layer[bg] : &unknown;

        if (!(on >> bg & 1))
            continue;
        if (turned >> bg & 1) {
            BuildTurned(s, bg, layer);
        } else {
            BuildTiles(s, bg, layer, l ? l->how : 0);
            BuildShift(s, bg);
        }
    }
    if (l == &kCollection && on & 1)
        TallGrid(s);
    BuildWindow(s, 0);
    BuildWindow(s, 1);
    s->scene->sprites = 0;
    s->scene->arena_used = 0;
    if (io[0] & 0x1000 && l == &kPiece) {
        sFall = 0;
        PpuWideAddSprites(s, FindPiece);
    }
    if (io[0] & 0x1000 && !PpuWideAddSprites(s, l ? l->place : NULL))
        PpuWideAddOam(s);
    if (l == &kAreaMap)
        AddMapSprites(s);
    sScreen.compared = l == &kHelp || (l && l->rays);
    ppu_screen_draw(s->scene, &sScreen, s->pixels, s->stride);
    if (l && l->how & BAR && on & 1)
        DrawBar(s);
    if (l == &kHelp && on & 1)
        CloseCard(s);
    if (l && l->rays && on & 3) {
        DrawRays(s, l->rays, l->layer[0].dy);
        if (l->rays->arm)
            CloseArm(s, l->rays->arm, l->layer[0].dy);
    }
}

const PpuWideScreenStats *PpuWideScreensStats(void) { return &sStats; }

#ifdef __cplusplus
}
#endif

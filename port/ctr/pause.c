// For app_pause(): which pause screen the picture shows, and who opened it. Only reads.
#include <stdbool.h>
#include "global.h"
#include "data.h"
#include "kirby.h"
#include "task.h"
#include "gba/gba.h"
#include "port/port.h"
#include "app.h"
#include "host.h"

struct Interlude { // of in_game_interlude.c
    void *callback;
    bool32 finished;
    u16 screen, timer;
};

#define IO16(at) (*(const vu16 *)(GBA_IO_BASE + (at)))
#define COLOUR(n) (((const u16 *)GBA_PLTT_BASE)[n])
// Layer 1 holds the letters, and each of the pages gives it registers that nothing else in an interlude has.
#define MAPS (BGCNT_PRIORITY(0) | BGCNT_CHARBASE(2) | BGCNT_16COLOR | BGCNT_SCREENBASE(23) | BGCNT_TXT256x256)
#define HELP (BGCNT_PRIORITY(0) | BGCNT_CHARBASE(1) | BGCNT_16COLOR | BGCNT_SCREENBASE(15) | BGCNT_TXT256x256)
#define NO_TILE 0x7080                         // what MapDisableUIElements() puts over B QUIT
#define QUIT_PLACE (0x0600B800 + (18 * 32 + 23) * 2) // its first tile, on both maps

// The pages change with a fade to white in the registers.
static u16 Faded(u16 c, u32 by)
{
    u32 r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;

    r += (31 - r) * by >> 4, g += (31 - g) * by >> 4, b += (31 - b) * by >> 4;
    return r | g << 5 | b << 10;
}

static u32 PageFade(void)
{
    u32 fade = (IO16(0x50) & 0xC0) == BLDCNT_EFFECT_LIGHTEN ? IO16(0x54) & 31 : 0;
    return fade > 16 ? 16 : fade;
}

static bool OnPausePage(void)
{
    const struct Interlude *in;
    if (!gInGameInterludeTask)
        return false;
    in = TaskGetStructPtr(gInGameInterludeTask);
    return !in->screen && !in->finished && (IO16(0) & DISPCNT_BG1_ON);
}

int app_help(uint16_t palette[16])
{
    u32 fade, i;
    if (!OnPausePage() || (IO16(0x0A) & ~0x30) != HELP || gLocalPlayerId >= APP_PLAYERS)
        return -1;
    fade = PageFade();
    for (i = 0; i < 16; i++)
        palette[i] = Faded(COLOUR(i), fade);
    return gKirbys[gLocalPlayerId].ability;
}

bool CtrPause(AppPause *out)
{
    u32 dark, fade, bg = IO16(0x0A) & ~0x30; // two bits without a meaning

    if (!OnPausePage())
        return false;
    if (bg != MAPS && bg != HELP)
        return false;
    // The original tells the player who paused by B QUIT; everybody else has an empty place there.
    if (gUnk_0203AD50 == gLocalPlayerId || gUnk_0203AD50 >= 4)
        return false;
    if (bg == MAPS && *(const vu16 *)QUIT_PLACE != NO_TILE)
        return false;
    fade = PageFade();
    out->who = gUnk_0203AD50;
    out->colour = gKirbys[gUnk_0203AD50].color;
    out->page = bg == HELP ? APP_PAUSE_HELP : IO16(0) & 7 ? APP_PAUSE_AREA : APP_PAUSE_WORLD; // the area map can be enlarged
    out->ink = Faded(COLOUR(bg == MAPS ? 0x72 : 0x07), fade);
    out->edge = Faded(COLOUR(0x71), fade);
    dark = bg == MAPS ? 0 : 7; // the red of the ink without a fade
    out->white = (out->ink & 31) > dark ? ((out->ink & 31) - dark) * 31 / (31 - dark) : 0;
    return true;
}

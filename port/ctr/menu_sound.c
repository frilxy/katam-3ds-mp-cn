// Sound for the shell's own menus, see app.h: the game's menu music and effects, played by its driver.
//
// The driver works in its own memory at the GBA addresses, so only while no game runs. Nothing is put
// back afterwards: app_init() clears all of it, and test/main.c, step `menusound`, checks that.
#include <string.h>
#include "host.h"
#include "gba/gba.h"
#include "gba/m4a.h"
#include "constants/songs.h"
#include "port/port.h"
#include "app.h"

static const u16 kSong[MENU_SOUNDS] = {
    [MENU_MUSIC] = MUS_MENU,             // file select and main menu
    [MENU_CURSOR] = SE_MAIN_MENU_CURSOR, // these three as there
    [MENU_OK] = SE_MAIN_MENU_SELECT,
    [MENU_BACK] = SE_MAIN_MENU_BACK,
    [MENU_ERROR] = SE_MAIN_MENU_DELETE_SAVE, // there while a save is deleted: the menu's only warning
    [MENU_JOIN] = SE_ITEM_COLLECT,
    [MENU_START] = SE_KIRBY_MIRROR_STANDARD, // Kirby enters a mirror
    [MENU_SPRAY] = SE_APPLY_SPRAY_PAINT, // in the collection room
};

#define QUIET 4 // the reverb of a sound that is over never gets below this
static bool sOpen, sMusic;
static int sTail; // blocks since the last note ended; -1: nothing to play

// As at power on, so that every sound is the same each time.
static void Restart(void)
{
    int i;

    for (i = 0; i < NUM_MUSIC_PLAYERS; i++)
        memset(gMPlayTable[i].track, 0, gMPlayTable[i].unk_8 * sizeof *gMPlayTable[i].track);
    memset((void *)(GBA_IO_BASE + 0x60), 0, 0x50);
    CtrSoundReset();
    m4aSoundInit();
}

bool app_menu_sound_begin(const uint8_t *rom, size_t rom_size)
{
    sOpen = false;
    if (CtrRunning() || !CtrPlaceRom(rom, rom_size))
        return false;
    Restart();
    sTail = -1;
    return sOpen = true;
}

void app_menu_sound_play(MenuSound s)
{
    if (!sOpen || CtrRunning() || (unsigned)s >= MENU_SOUNDS)
        return;
    Restart();
    sMusic = s == MENU_MUSIC;
    sTail = 0;
    m4aSongNumStart(kSong[s]);
}

static bool Busy(void)
{
    int i;

    for (i = 0; i < NUM_MUSIC_PLAYERS; i++) {
        u32 status = gMPlayTable[i].info->status;

        if ((status & MUSICPLAYER_STATUS_TRACK) && !(status & MUSICPLAYER_STATUS_PAUSE))
            return true;
    }
    for (i = 0; i < MAX_DIRECTSOUND_CHANNELS; i++)
        if (gSoundInfo.chans[i].status & 0xC7)
            return true;
    for (i = 0; i < 4; i++)
        if (gCgbChans[i].sf & 0xC7)
            return true;
    return false;
}

size_t app_menu_sound_block(const int16_t **pcm)
{
    const s16 *out;
    u32 i, n;

    if (!sOpen || CtrRunning() || sTail < 0)
        return 0;
    gCtrSoundTurns++;
    gCtrMix = true;
    m4aSoundMain();
    n = CtrTakeSound(&out);
    *pcm = out;
    if (!sMusic && !Busy()) {
        for (i = 0; i < 2 * n && out[i] <= QUIET && out[i] >= -QUIET; i++)
            ;
        if (i == 2 * n || ++sTail > 60) {
            sTail = -1;
            return 0;
        }
    }
    return n;
}

void CtrMenuSoundClose(void) { sOpen = false; }
void app_menu_sound_end(void) { CtrMenuSoundClose(); }

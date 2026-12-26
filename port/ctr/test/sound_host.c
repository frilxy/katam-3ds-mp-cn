// The sound of the 3DS build under node: links sound.c and psg.c into the node core in place of its
// silent audio, and keeps a list of the calls the game makes to the sound driver. See songs.js.
#include "../host.h"
#include "../psg.h"
#include "diag/diag.h"

bool8 gCtrMix = 1;
void diag_timer_start(enum diag_timer t) { (void)t; }
void diag_timer_stop(enum diag_timer t) { (void)t; }

// What sound.c asks for instead: turns of the driver alone count as frames too.
#undef PortFrameNumber
u32 PortFrameNumber(void);
static u32 sTurns;
u32 SndFrameNumber(void) { return PortFrameNumber() + sTurns; }

// Before the game starts the driver.
__attribute__((constructor)) static void Start(void) { CtrSoundReset(); }

const s16 *SndTake(void)
{
    const s16 *out;

    CtrTakeSound(&out);
    return out;
}
// The block without the tone and noise channels, before clipping: left, then right.
static s32 sSampled[2][CTR_BLOCK];
s32 *SndSampled(void) { return sSampled[0]; }
void __real_PsgRender(Psg *p, const PsgRegs *r, int32_t *left, int32_t *right, int n);
void __wrap_PsgRender(Psg *p, const PsgRegs *r, int32_t *left, int32_t *right, int n)
{
    memcpy(sSampled[0], left, sizeof sSampled[0]);
    memcpy(sSampled[1], right, sizeof sSampled[1]);
    __real_PsgRender(p, r, left, right, n);
}
u32 *SndStarts(void) { return gCtrPsgStart; }
void SndMix(u32 on) { gCtrMix = on; }

// For menu_sound.c.
static u32 sRunning;
bool CtrRunning(void) { return sRunning; }
void SndRunning(u32 on) { sRunning = on; }
bool CtrPlaceRom(const u8 *rom, size_t size) { return rom && size == 0x1000000; }

// ---- Calls -------------------------------------------------------------------------------------

static u32 sCalls[4 * 256], sCount, sDepth; // depth: the driver's calls to itself do not count
u32 *SndCalls(void) { return sCalls; }
u32 SndCount(void) { u32 n = sCount; sCount = 0; return n; }
static void Note(u32 id, u32 a, u32 b, u32 c)
{
    if (sDepth == 0 && sCount < 256) {
        u32 *p = &sCalls[4 * sCount++];

        p[0] = id, p[1] = a, p[2] = b, p[3] = c;
    }
}

typedef struct MusicPlayerInfo *Player;
#define CALL(id, name, params, args, a, b, c) \
    void __real_##name params; \
    void __wrap_##name params { Note(id, (u32)(a), (u32)(b), (u32)(c)); sDepth++; __real_##name args; sDepth--; }
CALL(0, m4aSongNumStart, (u16 n), (n), n, 0, 0)
CALL(1, m4aSongNumStartOrChange, (u16 n), (n), n, 0, 0)
CALL(2, m4aSongNumStop, (u16 n), (n), n, 0, 0)
CALL(3, m4aSongNumContinue, (u16 n), (n), n, 0, 0)
CALL(4, MPlayStart, (Player p, struct SongHeader *s), (p, s), p, s, 0)
CALL(5, MPlayStop, (Player p), (p), p, 0, 0)
CALL(6, m4aMPlayAllStop, (void), (), 0, 0, 0)
CALL(7, m4aMPlayFadeIn, (Player p, u16 s), (p, s), p, s, 0)
CALL(8, m4aMPlayFadeOut, (Player p, u16 s), (p, s), p, s, 0)
CALL(9, m4aMPlayVolumeControl, (Player p, u16 t, u16 v), (p, t, v), p, t, v)
CALL(10, m4aSoundVSyncOff, (void), (), 0, 0, 0)
CALL(11, m4aSoundVSyncOn, (void), (), 0, 0, 0)
CALL(12, m4aSoundInit, (void), (), 0, 0, 0)
CALL(13, m4aSoundMode, (u32 m), (m), m, 0, 0)
CALL(14, m4aSoundMain, (void), (), 0, 0, 0)

// The same by number, for playing a song without the game.
void SndDo(u32 id, u32 a, u32 b, u32 c)
{
    sDepth++;
    switch (id) {
    case 0: __real_m4aSongNumStart(a); break;
    case 1: __real_m4aSongNumStartOrChange(a); break;
    case 2: __real_m4aSongNumStop(a); break;
    case 3: __real_m4aSongNumContinue(a); break;
    case 4: __real_MPlayStart((Player)a, (struct SongHeader *)b); break;
    case 5: __real_MPlayStop((Player)a); break;
    case 6: __real_m4aMPlayAllStop(); break;
    case 7: __real_m4aMPlayFadeIn((Player)a, b); break;
    case 8: __real_m4aMPlayFadeOut((Player)a, b); break;
    case 9: __real_m4aMPlayVolumeControl((Player)a, b, c); break;
    case 10: __real_m4aSoundVSyncOff(); break;
    case 11: __real_m4aSoundVSyncOn(); break;
    case 12: __real_m4aSoundInit(); break;
    case 13: __real_m4aSoundMode(a); break;
    case 14: sTurns++; __real_m4aSoundMain(); break;
    case 15: CtrSoundReset(); break;
    }
    sDepth--;
}

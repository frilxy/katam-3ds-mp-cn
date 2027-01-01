// app.h on top of the game: start-up, one frame at a time, snapshots, outputs.
#include <stdio.h>
#include <string.h>
#include "host.h"
#include "main.h"
#include "kirby.h"
#include "level.h"
#include "object.h"
#include "save.h"
#include "task.h"
#include "gba/gba.h"
#include "port/port.h"
#include "port/backend.h"
#include "port/dma.h"
#include "port/mp.h"
#include "app.h"
#include "diag/diag.h"
#include "app_wide.h"
#include "../ppu/ppu_fast.h"
#include "../ppu/ppu_port.h"
#include "../ppu/ppu_wide_game.h"
#include "../core/katam_core.h"
#include "../core/katam_lean.h"

// probe/gbamap.h needs <3ds.h>, whose types clash with the game's.
bool gbamap_init(int route);
const char *gbamap_error(void);
long gbamap_protect_rom(bool readonly);
bool gbamap_has_zero_page(void);

extern u8 __start_katam_state[], __stop_katam_state[], __end__[];

const bool app_is_stub = false;

bool8 gCtrMix;
u32 gCtrStackFill;

// ---- The game's stack ------------------------------------------------------------------------

// A frame is a plain call, but on memory of its own: DMA registers keep addresses of buffers on the
// stack, and those must be the same on every console and in every replay. Nothing on it outlives a
// frame, so snapshots leave it out.
#define STACK_WORDS 0x4000 // 64 KB
#define CANARY 0x4B495242u
static u32 sStack[STACK_WORDS] __attribute__((aligned(32)));
#define STACK_TOP (&sStack[STACK_WORDS])

static void OnGameStack(void (*fn)(void))
{
    u32 i;

    if (gCtrStackFill)
        for (i = 1; i < STACK_WORDS; i++)
            sStack[i] = gCtrStackFill;
    sStack[0] = CANARY;
    ctr_call_on(fn, STACK_TOP);
    if (sStack[0] != CANARY) {
        diag_event(DIAG_E_ASSERT, sStack[0], PortFrameNumber(), "game stack overflow");
        __builtin_trap(); // the crash handler of port/diag saves this with registers and stack
    }
}

// ---- The page at address 0 ---------------------------------------------------------------------

// Where gbamap could map one, a stray read through NULL gives 0 instead of stopping the console.
// The page is in no snapshot, so it has to be zero again before every frame, replays included.
#define ZERO_PAGE_BYTES 0x1000
static bool sZeroPage, sZeroPageSaid;
bool8 gCtrZeroPageByHand;

void CtrCleanZeroPage(void)
{
    u32 at = 0;

    if (!sZeroPage || !ctr_any_set(0, ZERO_PAGE_BYTES))
        return;
    while (!ctr_any_set(at, 32))
        at += 32;
    ctr_clear(0, ZERO_PAGE_BYTES);
    if (!sZeroPageSaid)
        diag_event(DIAG_E_NOTE, PortFrameNumber(), at, "write through NULL undone: frame, address / 32 * 32");
    sZeroPageSaid = true;
}

// ---- Start and stop --------------------------------------------------------------------------

static u8 *sFirst; // katam_state as the program file has it, for a second game
static u32 sSramVersion, sSramNext, sGame; // sGame: counts the starts
static bool sRunning;
static AppInit sInit;
static u16 sKeys[APP_PLAYERS];
static u8 sCpuMask;
static u32 sFlags;
static u16 sRoomSeen[APP_PLAYERS];
static s8 sHpSeen[APP_PLAYERS];

#define STATE_BYTES ((u32)(__stop_katam_state - __start_katam_state))

static void Boot(void)
{
    KatamBoot(sInit.sram, CTR_SRAM_SIZE);
    if (sInit.online)
        KatamStartSession(sInit.player_mask, sInit.local_slot, sInit.seed, sInit.colour);
    else if (sInit.treasures)
        KatamStartRoom(sInit.treasures, sInit.local_slot, sInit.colour ? sInit.colour[sInit.local_slot] : APP_OWN_COLOUR);
    else if (sInit.one_file)
        KatamStartMenu();
}

bool CtrRunning(void) { return sRunning; }

// Puts the ROM at its GBA address, if it is not there.
bool CtrPlaceRom(const u8 *rom, size_t size)
{
    if (!rom || size != 0x1000000 || memcmp(rom + 0xAC, "B8KE", 4) || !gbamap_init(0))
        return false;
    if (rom != (const u8 *)GBA_ROM_BASE) {
        gbamap_protect_rom(false);
        memcpy((void *)GBA_ROM_BASE, rom, size);
    }
    return true;
}

bool app_init(const AppInit *in, char *err, size_t err_size)
{
    extern void PortLoadRomDataCopies(void);
    extern void PortPatchRomFunctionPointers(void);

    sRunning = false;
    CtrMenuSoundClose();
    gCtrZeroPageByHand = false;
    if (!in->rom || in->rom_size != 0x1000000 || memcmp(in->rom + 0xAC, "B8KE", 4)) {
        snprintf(err, err_size, "The game needs the USA version of the ROM.");
        return false;
    }
    if (in->sram && in->sram_size != CTR_SRAM_SIZE) {
        snprintf(err, err_size, "The save file has the wrong size.");
        return false;
    }
    if (!gbamap_init(0)) {
        snprintf(err, err_size, "%s", gbamap_error());
        return false;
    }
    if (!sFirst) {
        sFirst = malloc(STATE_BYTES);
        if (!sFirst) {
            snprintf(err, err_size, "Not enough memory.");
            return false;
        }
        memcpy(sFirst, __start_katam_state, STATE_BYTES);
        PpuWideInit(); // once; the wide view is off until app_wide_set()
    }
    memcpy(__start_katam_state, sFirst, STATE_BYTES);

    gbamap_protect_rom(false);
    if (!CtrPlaceRom(in->rom, in->rom_size))
        return false; // checked above
    PortRomLoaded(in->rom_size);
    PortMemInit();
    KatamLeanStart();
    sGame++;
    PortLoadRomDataCopies();
    PortPatchRomFunctionPointers();
    gbamap_protect_rom(true);

    {
        // Native state of the hardware layer, as at program start.
        u32 zero[64] = { 0 };

        PortDmaStateLoad(zero);
        PortFrameStateLoad(zero);
        PortPpuStateLoad(zero);
    }
    CtrSoundReset();
    sSramVersion = ++sSramNext;
    memset(sRoomSeen, 0xFF, sizeof sRoomSeen);
    memset(sHpSeen, 0, sizeof sHpSeen);
    sZeroPage = gbamap_has_zero_page();
    sZeroPageSaid = false;
    sInit = *in;
    // The game runs on a stack of its own: a hang report must show that one too. The app starts
    // diagnostics before any game.
    diag_second_stack(sStack, sizeof sStack);
    gCtrMix = false; // booting makes no sound, also when an earlier game left this on
    OnGameStack(Boot);
    sInit.rom = sInit.sram = sInit.colour = sInit.treasures = NULL; // not ours to keep
    CtrCleanZeroPage();
    sRunning = true;
    return true;
}

void app_exit(void)
{
    sRunning = false;
}

// ---- One frame -------------------------------------------------------------------------------

static void Report(void)
{
    u32 i, people = sInit.online ? sInit.player_mask : 1;

    diag_count(DIAG_C_OBJECTS, gNumTasks);
    for (i = 0; i < gNumKirbys && i < APP_PLAYERS; i++) {
        const struct Kirby *k = &gKirbys[i];

        if (!(people >> i & 1))
            continue;
        if (k->base.roomId != sRoomSeen[i])
            diag_event(DIAG_E_ROOM, i, k->base.roomId, "player enters room");
        if (k->hp <= 0 && sHpSeen[i] > 0)
            diag_event(DIAG_E_DEATH, i, 0, "player is out of health");
        sRoomSeen[i] = k->base.roomId;
        sHpSeen[i] = k->hp;
    }
}

// KatamFrame() calls this for PortRenderFrame(), see the Makefile. Line effects run in every frame;
// only a drawn one counts as drawing time.
static void (*sBeforeDrawing)(void);
void CtrRenderFrame(void)
{
    bool draw = !(sFlags & APP_NO_VIDEO);

    if (draw && sBeforeDrawing)
        sBeforeDrawing();
    if (draw)
        diag_timer_start(DIAG_T_DRAW);
    PortRenderFrame();
    if (draw)
        diag_timer_stop(DIAG_T_DRAW);
}

static void Frame(void)
{
    KatamFrame(sKeys, sCpuMask, sFlags & APP_NO_VIDEO ? KATAM_NO_VIDEO : 0);
}

void app_run_frame(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags)
{
    if (!sRunning)
        return;
    memcpy(sKeys, keys, sizeof sKeys);
    sCpuMask = cpu_mask;
    sFlags = flags;
    gCtrMix = !(flags & APP_NO_AUDIO);
    OnGameStack(Frame);
    if (!gCtrZeroPageByHand)
        CtrCleanZeroPage();
    if (!(flags & APP_NO_VIDEO))
        Report();
}

// ---- Outputs ---------------------------------------------------------------------------------

const uint16_t *app_framebuffer(void) { return PpuPortPicture(NULL); } // not refreshed by a wide frame

void app_wide_set(bool on) { PpuWideSet(on); gPortWideView = on; }

_Static_assert(APP_WIDE_OK == (int)WIDE_OK && APP_WIDE_OFF == (int)WIDE_OFF && APP_WIDE_ROOM == (int)WIDE_ROOM &&
               APP_WIDE_SCREEN == (int)WIDE_SCREEN && APP_WIDE_TROUBLE == (int)WIDE_TROUBLE, "same order");
void app_picture(AppPicture *out)
{
    WidePicture p;

    PpuWidePicture(&p);
    out->pixels = p.pixels;
    out->width = p.width;
    out->height = p.height;
    out->stride = p.stride;
    out->left = p.left;
    out->top = p.top;
    out->reason = (AppWideReason)p.reason;
    out->colours = PPU_FORMAT == PPU_FMT_RGBX5551 ? APP_RGBX5551 : APP_BGR555;
    out->for_chip = sBeforeDrawing != NULL;
}

void app_picture_memory(uint16_t *wide, uint16_t *classic, void (*before)(void))
{
    PpuWideSetOutput(wide, 512);
    PpuPortSetOutput(classic, 256);
    sBeforeDrawing = before;
}

size_t app_audio(const int16_t **stereo)
{
    return gCtrMix ? CtrTakeSound(stereo) : 0;
}

uint32_t app_audio_rate(void) { return CTR_RATE; }

// ---- Is this normal play? --------------------------------------------------------------------

// Static in hud.c; the Makefile makes them visible.
void UpdateGameplayHud(void);
void UpdateBorrowLifeHud(void);
void UpdateGameOverHudIndicators(void);

// Doors and menus fade the palettes to one colour. In play the brightest and the darkest value of
// a colour channel are always 30 or 31 apart: the sprites have both.
static bool Faded(void)
{
    const u16 *pal = (const u16 *)GBA_PLTT_BASE, *io = (const u16 *)GBA_IO_BASE;
    u32 lo[3] = {31, 31, 31}, hi[3] = {0, 0, 0}, i, k;

    if ((io[0x50 / 2] >> 6 & 3) >= 2 && (io[0x54 / 2] & 31)) // whole screen to white or black
        return true;
    for (i = 0; i < 512; i++) {
        if (i % 16 == 0)
            continue;
        for (k = 0; k < 3; k++) {
            u32 v = pal[i] >> 5 * k & 31;
            if (v < lo[k]) lo[k] = v;
            if (v > hi[k]) hi[k] = v;
            if (hi[k] - lo[k] >= 28)
                return false;
        }
    }
    return true;
}

// The HUD's task runs from the first room to the last. Its pointer is left behind when it ends, so
// what the task does is checked too. Pause, help, maps and cutscenes run in an interlude.
static bool NormalPlay(void)
{
    u32 run = gGameplayHudTask ? (u32)gGameplayHudTask->main : 0;

    if (!run || (run != (u32)UpdateGameplayHud && run != (u32)UpdateBorrowLifeHud
              && run != (u32)UpdateGameOverHudIndicators))
        return false;
    return !gInGameInterludeTask && !Faded();
}

bool app_player_pos(int slot, AppPlayerPos *out)
{
    const struct Kirby *k, *me = &gKirbys[gLocalPlayerId & 3];
    const struct LevelInfo *view = &gCurLevelInfo[gLocalPlayerId & 3];

    out->x = out->y = 0;
    out->visible = false;
    if (!sRunning || slot < 0 || slot >= gNumKirbys)
        return false;
    k = &gKirbys[slot];
    out->x = ((k->base.x - view->viewportPosition.x) >> 8) + k->base.objBase54;
    out->y = ((k->base.y - view->viewportPosition.y) >> 8) + k->base.objBase55 - 12;
    out->visible = k->base.roomId == me->base.roomId && k->base.roomId != 0xFFFF && NormalPlay();
    return true;
}

// Here and not in pause.c: the shell's reference is weak and does not make the linker take a file out of the library.
bool app_pause(AppPause *out) { return sRunning && CtrPause(out); }

size_t app_sram_size(void) { return CTR_SRAM_SIZE; }
const uint8_t *app_sram(void) { return (const u8 *)GBA_SRAM_BASE; }
uint32_t app_sram_version(void) { return sSramVersion; } // equal numbers mean equal save memory

// ---- Snapshots -------------------------------------------------------------------------------

struct StateHead {
    u32 magic, sram_version, game, whole;
    struct KatamLean lean; // which parts of EWRAM and video memory the image holds
    u32 native[56]; // DMA channels, frame counter, affine counters
    u32 psg[4]; // gCtrPsgStart
};
#define MAGIC 0x4B53544Bu
const u32 gCtrStateOwn = offsetof(struct StateHead, native) / 4; // so many words may differ between images of the same state
#define UP32(n) (((n) + 31u) & ~31u)

static const struct { u32 base, size; } kRegions[] = {
    { GBA_EWRAM_BASE, GBA_EWRAM_SIZE }, { GBA_IWRAM_BASE, GBA_IWRAM_SIZE },
    { GBA_IO_BASE, 0x400 }, { GBA_PLTT_BASE, GBA_PLTT_SIZE },
    { GBA_VRAM_BASE, GBA_VRAM_SIZE }, { GBA_OAM_BASE, GBA_OAM_SIZE },
};
#define NREGIONS (sizeof kRegions / sizeof kRegions[0])
#define VRAM_AT (GBA_EWRAM_SIZE + GBA_IWRAM_SIZE + 0x400 + GBA_PLTT_SIZE) // from the first region

size_t app_state_size(void)
{
    u32 n = UP32(sizeof(struct StateHead)) + UP32(STATE_BYTES) + CTR_SRAM_SIZE, i;

    for (i = 0; i < NREGIONS; i++)
        n += kRegions[i].size;
    return n;
}

// again: leaves out what the image in the same place holds already, if it is of this game, and what the game never wrote to.
static void Save(void *dst, bool again)
{
    struct StateHead *h = dst;
    u8 *p = (u8 *)dst + UP32(sizeof *h), *n = (u8 *)h->native;
    static bool said;
    bool ours = again && h->magic == MAGIC && h->game == sGame, same_sram = ours && h->sram_version == sSramVersion;
    u32 i;

    if (!ours)
        memset(&h->lean, 0, sizeof h->lean);
    h->magic = MAGIC;
    h->game = sGame;
    h->sram_version = sSramVersion;
    PortDmaStateSave(n), n += PortDmaStateSize();
    PortFrameStateSave(n), n += PortFrameStateSize();
    memset(n - 2, 0, 2); // padding, which would hold whatever was on the stack
    PortPpuStateSave(n);
    memcpy(h->psg, gCtrPsgStart, sizeof h->psg);
    memcpy(p, __start_katam_state, STATE_BYTES);
    p += UP32(STATE_BYTES);
    h->whole = !again;
    if (again) {
        KatamLeanSave(p, p + VRAM_AT, &h->lean, (KatamCopy *)ctr_copy32); // EWRAM, the first region, and video memory
        if (gKatamLeanMissed && !said)
            diag_event(DIAG_E_NOTE, PortFrameNumber(), (int32_t)gKatamLeanMissed, "video memory changed unnoticed; from now on it is copied whole"), said = true;
    } else {
        ctr_copy32(p, (const void *)GBA_EWRAM_BASE, GBA_EWRAM_SIZE);
        h->lean = gKatamLean;
    }
    p += kRegions[0].size;
    for (i = 1; i < NREGIONS; i++) {
        if (!again || kRegions[i].base != GBA_VRAM_BASE)
            ctr_copy32(p, (const void *)kRegions[i].base, kRegions[i].size);
        p += kRegions[i].size;
    }
    if (!same_sram)
        ctr_copy32(p, (const void *)GBA_SRAM_BASE, CTR_SRAM_SIZE);
}

void app_state_save(void *dst) { Save(dst, false); }
void app_state_save_again(void *dst) { Save(dst, true); }

void app_state_load(const void *src)
{
    const struct StateHead *h = src;
    const u8 *p = (const u8 *)src + UP32(sizeof *h), *n = (const u8 *)h->native;
    u32 i;

    PortDmaStateLoad(n), n += PortDmaStateSize();
    PortFrameStateLoad(n), n += PortFrameStateSize();
    PortPpuStateLoad(n);
    memcpy(gCtrPsgStart, h->psg, sizeof h->psg);
    memcpy(__start_katam_state, p, STATE_BYTES);
    p += UP32(STATE_BYTES);
    if (h->whole) {
        ctr_copy32((void *)GBA_EWRAM_BASE, p, GBA_EWRAM_SIZE);
        gKatamLean = h->lean;
    } else {
        KatamLeanLoad(p, p + VRAM_AT, &h->lean, (KatamCopy *)ctr_copy32);
    }
    p += kRegions[0].size;
    for (i = 1; i < NREGIONS; i++) {
        if (h->whole || kRegions[i].base != GBA_VRAM_BASE)
            ctr_copy32((void *)kRegions[i].base, p, kRegions[i].size);
        p += kRegions[i].size;
    }
    if (h->sram_version != sSramVersion)
        ctr_copy32((void *)GBA_SRAM_BASE, p, CTR_SRAM_SIZE);
    sSramVersion = h->sram_version;
}

_Static_assert(APP_HASH_PARTS == KATAM_HASH_REGIONS, "the shell has room for this many");
uint64_t app_state_hash(void) { return KatamStateHash(NULL); }
bool app_session_over(void) { return KatamSessionOver(); }
uint8_t app_room_colour(void) { return KatamRoomColour(); }

// ---- What the shared platform code asks of its host --------------------------------------------

// The last lines it printed, for a crash dump or a debugger.
char gCtrLog[4096];
static u32 sLogAt;

void PortConsole(const char *text, int isErr)
{
    size_t n = strlen(text);
    size_t i;

    for (i = 0; i <= n; i++)
        gCtrLog[sLogAt++ % sizeof gCtrLog] = i < n ? text[i] : '\n';
    if (strstr(text, "DMA leaves the map"))
        diag_event(DIAG_E_BAD_DMA, PortFrameNumber(), 0, "transfer outside the GBA map, skipped");
    else if (strstr(text, "no C body"))
        diag_event(DIAG_E_STUB, PortFrameNumber(), 0, "missing function called");
    else if (isErr)
        diag_event(DIAG_E_NOTE, PortFrameNumber(), 0, "platform error, see gCtrLog");
}

// The program's own data, and buffers on the stack in use: a DMA fill takes its value from there.
int PortHostRangeOk(uintptr_t addr, u32 len)
{
    u32 sp = (u32)__builtin_frame_address(0);

    return (addr >= PORT_GLOBAL_BASE && addr + len <= (u32)__end__) ||
           (addr >= sp && addr + len <= sp + sizeof sStack);
}

int PortSramLoad(u8 *dest, u32 size) { (void)dest; (void)size; return 0; } // app_init() did it
void PortSramMarkDirty(void) { sSramVersion = ++sSramNext; }

// Only reached from the shared main(), which is not used.
void PortHostInit(int argc, char **argv) { (void)argc; (void)argv; }
void PortAwaitRom(void) {}
void PortAwaitAnimationFrame(void) {}
void PortBlitFramebuffer(const u32 *pixels, int w, int h) { (void)pixels; (void)w; (void)h; }

// ---- For tests -------------------------------------------------------------------------------

struct PortMpTransport *PortMpJsTransport(void) { return NULL; } // the cable has no other end

// Where a word of a snapshot belongs; 0 for the header.
u32 CtrStateAddress(u32 at)
{
    u32 i, from = UP32(sizeof(struct StateHead));

    if (at < from)
        return 0;
    if (at < from + UP32(STATE_BYTES))
        return (u32)__start_katam_state + at - from;
    from += UP32(STATE_BYTES);
    for (i = 0; i < NREGIONS; from += kRegions[i++].size)
        if (at < from + kRegions[i].size)
            return kRegions[i].base + at - from;
    return GBA_SRAM_BASE + at - from;
}

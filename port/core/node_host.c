// The node build's side of platform/port/backend.h, without a frame clock or a sound device.
#include <emscripten.h>
#include <stdlib.h>
#include "katam_int.h"
#include "port/port.h"
#include "port/backend.h"

EM_JS(void, PortConsole, (const char *s, int is_err), {
    if (Module.log) Module.log(UTF8ToString(s), is_err);
});
void PortHostInit(int argc, char **argv) {}
void PortAwaitRom(void) {}
void PortAwaitAnimationFrame(void) {}
void PortBlitFramebuffer(const u32 *px, int w, int h) {}
int PortHostRangeOk(uintptr_t addr, u32 len)
{
    return addr >= PORT_GLOBAL_BASE && addr + len <= (uintptr_t)__builtin_wasm_memory_size(0) * 65536u;
}
void PortAudioOpen(int frames) {}
int PortAudioRate(void) { return 0; }
int PortAudioQueued(void) { return 0; }
int PortAudioUnderruns(void) { return 0; }
void PortAudioSubmit(const float *s, int n) {}
int PortSramLoad(u8 *dst, u32 size) { return 0; }
void PortSramMarkDirty(void) {}

// The ROM is already at GBA_ROM_BASE.
void NodeBoot(u32 rom_size, const u8 *sram, u32 sram_len)
{
    PortMemInit();
    PortRomLoaded(rom_size);
    PortLoadRomDataCopies();
    PortPatchRomFunctionPointers();
    KatamBoot(sram, sram_len);
}
const u32 *NodeFramebuffer(void) { return gPortFramebuffer; }

extern u32 gKatamVBlankBudget;
void NodeOriginalSearch(int on) { gKatamOriginalSearch = on; }
u32 NodeSearchesStopped(void) { return gPortSearchesStopped; }
void NodeVBlankBudget(u32 bytes) { gKatamVBlankBudget = bytes; }

// Tests only: the game's own warp, as used by the phone. FALSE if the Kirby is busy.
#include "kirby.h"
bool8 sub_080551FC(struct Kirby *, u16, u8, u8);
int NodeWarp(int slot, int room, int x, int y)
{
    return sub_080551FC(&gKirbys[slot], room, x, y);
}

// Tests only: several players in the original's own way, without what a session changes (gPortSession stays
// FALSE). The same calls that tests/reference/together.js makes in the original; their buttons go to gUnk_020382D0.
#include "save.h"
#include "multi_08030C94.h"
#include "code_080332BC.h"
#include "malloc_ewram.h"
#include "malloc_vram.h"
#include "functions.h"
void NodeLink(int people, int slot, u32 seed, int mode, u32 colours)
{
    static u16 room[4];
    static bool32 b[4];
    static s32 pos[4][2];
    u8 i;

    TasksDestroyInPriorityRange(0, 0xFFFF);
    gUnk_03003A04 = gUnk_03003790;
    gUnk_030068B0 = 0;
    gUnk_03006078 = gUnk_030039A4;
    VramResetHeapState();
    EwramInitHeap();
    memset(gBgPalette, 0, 0x200);
    memset(gObjPalette, 0, 0x200);
    gMainFlags |= MAIN_FLAG_BG_PALETTE_SYNC_ENABLE | MAIN_FLAG_OBJ_PALETTE_SYNC_ENABLE;
    gBldRegs.bldCnt = gBldRegs.bldAlpha = gBldRegs.bldY = 0;
    gSaveID = 0;
    ClearSaveBuffer(SAVE_BUFFER_TYPE_WORLD_PROPS);
    gAIKirbyState = AI_KIRBY_STATE_NORMAL;
    for (i = 0; i < 4; i++) {
        gUnk_0203AD1C[i] = colours >> 8 * i;
        sub_08002C98(i, &room[i], &b[i], pos[i]);
    }
    gRngVal = seed;
    sub_08031C70(1);
    sub_08031CD4();
    gUnk_0203AD24 = 0;
    gUnk_0203AD10 = mode;
    *(vu16 *)REG_ADDR_SIOCNT = slot << 4;
    sub_080332BC(people, 0, room, pos[0], b);
    *(vu16 *)REG_ADDR_SIOCNT = 0;
}

int KatamHashRegionCount(void) { return KATAM_HASH_REGIONS; }
const char *NodeHashRegionName(int i) { return gKatamHashRegionNames[i]; }
void NodeHash(u32 *out) // total (2 words), then the regions
{
    u64 h = KatamStateHash(out + 2);

    out[0] = h;
    out[1] = h >> 32;
}

#include "katam_lean.h"
#if KATAM_LEAN
// A whole snapshot as KatamStateSave() makes it, with its head behind it, and EWRAM and video memory the short way.
#define VRAM_AT (GBA_EWRAM_SIZE + GBA_IWRAM_SIZE + GBA_IO_SIZE + GBA_PLTT_SIZE)
#define BEHIND (VRAM_AT + GBA_VRAM_SIZE)
static u32 sMoved;
static void Copy(void *dst, const void *src, u32 bytes)
{
    sMoved += bytes;
    memcpy(dst, src, bytes);
}
static struct KatamLean *Head(u8 *p) { return (void *)(p + KatamStateSize()); }
u32 NodeLeanHead(void) { return sizeof(struct KatamLean); }
u32 NodeLeanMissed(void) { return gKatamLeanMissed; }
u32 NodeLeanMoved(void) { u32 n = sMoved; sMoved = 0; return n; }
const struct KatamLean *NodeLean(void) { return &gKatamLean; }
// Everything but EWRAM, which comes first, goes through a whole snapshot.
static u8 *Whole(void) { static u8 *p; return p = p ? p : malloc(KatamStateSize()); }
void NodeLeanSave(u8 *p)
{
    KatamStateSave(Whole());
    memcpy(p + GBA_EWRAM_SIZE, Whole() + GBA_EWRAM_SIZE, VRAM_AT - GBA_EWRAM_SIZE);
    memcpy(p + BEHIND, Whole() + BEHIND, KatamStateSize() - BEHIND);
    KatamLeanSave(p, p + VRAM_AT, Head(p), Copy);
}
void NodeLeanLoad(const u8 *p)
{
    memcpy(Whole(), (void *)GBA_EWRAM_BASE, GBA_EWRAM_SIZE);
    memcpy(Whole() + GBA_EWRAM_SIZE, p + GBA_EWRAM_SIZE, KatamStateSize() - GBA_EWRAM_SIZE);
    memcpy(Whole() + VRAM_AT, (void *)GBA_VRAM_BASE, GBA_VRAM_SIZE);
    KatamStateLoad(Whole());
    KatamLeanLoad(p, p + VRAM_AT, Head((u8 *)p), Copy);
}
#endif

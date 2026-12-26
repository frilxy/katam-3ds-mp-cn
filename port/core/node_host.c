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

int KatamHashRegionCount(void) { return KATAM_HASH_REGIONS; }
const char *NodeHashRegionName(int i) { return gKatamHashRegionNames[i]; }
void NodeHash(u32 *out) // total (2 words), then the regions
{
    u64 h = KatamStateHash(out + 2);

    out[0] = h;
    out[1] = h >> 32;
}

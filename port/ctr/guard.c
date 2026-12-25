// Block copies that stay inside mapped memory.
//
// On a GBA a copy from or to an address without memory reads open bus and writes nowhere. Here
// it would be a data abort. The game does it in normal play: a room without a second foreground
// layer scrolls a layer descriptor filled with 0xFFFF, and hidden sprites upload to address 0.
// dma.c skips such a transfer; its check only allows for a larger ROM than is mapped, so the
// limit is set here. The BIOS copies get the same check.
#include "port/port.h"
#include "port/backend.h"
#include "port/dma.h"
#undef GBA_ROM_MAX
#define GBA_ROM_MAX 0x01000000u
#include "platform/dma.c"

#define CpuSet SharedCpuSet
#define CpuFastSet SharedCpuFastSet
#define LZ77UnCompWram SharedLZ77UnCompWram
#define LZ77UnCompVram SharedLZ77UnCompVram
#define RLUnCompWram SharedRLUnCompWram
#define RLUnCompVram SharedRLUnCompVram
#include "platform/bios.c"
#undef CpuSet
#undef CpuFastSet
#undef LZ77UnCompWram
#undef LZ77UnCompVram
#undef RLUnCompWram
#undef RLUnCompVram

static bool8 Skip(const char *what, const void *src, u32 from, const void *dest, u32 to)
{
    static u32 said;

    if (RangeOk((u32)src, from) && RangeOk((u32)dest, to))
        return FALSE;
    if (said < 8 && ++said)
        PortError("[ctr] %s leaves the map: f=%u src=0x%08X dest=0x%08X bytes=%u, skipped", what,
                  (unsigned)PortFrameNumber(), (unsigned)src, (unsigned)dest, (unsigned)to);
    return TRUE;
}

void CpuSet(const void *src, void *dest, u32 control)
{
    u32 unit = control & CPU_SET_32BIT ? 4 : 2, n = (control & 0x1FFFFF) * unit;

    if (n && !Skip("CpuSet", src, control & CPU_SET_SRC_FIXED ? unit : n, dest, n))
        SharedCpuSet(src, dest, control);
}

void CpuFastSet(const void *src, void *dest, u32 control)
{
    u32 n = (((control & 0x1FFFFF) + 7) & ~7u) * 4;

    if (n && !Skip("CpuFastSet", src, control & CPU_FAST_SET_SRC_FIXED ? 4 : n, dest, n))
        SharedCpuFastSet(src, dest, control);
}

// The packed length is not known before unpacking, but every packed block is inside the ROM.
static bool8 BadPacked(const char *what, const void *src, const void *dest)
{
    return Skip(what, src, 4, (const void *)GBA_EWRAM_BASE, 4) || Skip(what, src, 4, dest, *(const u32 *)((u32)src & ~3u) >> 8);
}

void LZ77UnCompWram(const u32 *src, void *dest)
{
    if (!BadPacked("LZ77UnComp", src, dest))
        SharedLZ77UnCompWram(src, dest);
}
void LZ77UnCompVram(const u32 *src, u16 *dest)
{
    if (!BadPacked("LZ77UnComp", src, dest))
        SharedLZ77UnCompVram(src, dest);
}
void RLUnCompWram(const u32 *src, void *dest)
{
    if (!BadPacked("RLUnComp", src, dest))
        SharedRLUnCompWram(src, dest);
}
void RLUnCompVram(const u32 *src, u16 *dest)
{
    if (!BadPacked("RLUnComp", src, dest))
        SharedRLUnCompVram(src, dest);
}

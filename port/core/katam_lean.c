#include "katam_lean.h"
#if KATAM_LEAN
#include "functions.h"
#include "malloc_ewram.h"
#include "malloc_vram.h"
#include "gba/syscall.h"
#include "port/port.h"

// Borders of what is treated apart, all multiples of 32.
#define HEAP_END  0x02020000u
#define LEVEL     0x02028EE0u // gUnk_02028EE0: the maps of the rooms, written when a room or a tile of it changes
#define LEVEL_END 0x020382A0u
#define REST_END  0x0203AE00u // ewram_end, rounded up
#define EWRAM_TOP 0x02040000u
#define MAGIC 0x4B4C4541u

struct KatamLean gKatamLean = { MAGIC, GBA_EWRAM_BASE + 32, 0, 1 };
static u32 sLevels = 1; // never goes back, so that no number stands for two different maps

// The number is new, so no image of an earlier game can pass for one with the maps of this.
void KatamLeanStart(void)
{
    gKatamLean = (struct KatamLean){ MAGIC, GBA_EWRAM_BASE + 32, FALSE, ++sLevels };
}

static void Touch(uintptr_t from, uintptr_t to)
{
    if (from < LEVEL_END && to > LEVEL)
        gKatamLean.level = ++sLevels;
}

// Without a look at the length: the game also passes sources that are not in memory.
static void TouchPacked(const void *dest)
{
    if ((uintptr_t)dest >= GBA_EWRAM_BASE)
        Touch((uintptr_t)dest, LEVEL_END);
}

// ---- The present is watched here -----------------------------------------------------------------

void *__real_EwramMalloc(u32);
void *__wrap_EwramMalloc(u32 bytes)
{
    u8 *p = __real_EwramMalloc(bytes);
    u32 top;

    if (p == ewram_end) {
        gKatamLean.end_used = TRUE;
        return p;
    }
    // The node behind the new one has its head right after it.
    top = ((uintptr_t)p + ((bytes + 3) & ~3u) + sizeof(struct EwramNode) + 31) & ~31u;
    if (top > HEAP_END)
        top = HEAP_END;
    if (top > gKatamLean.heap_top)
        gKatamLean.heap_top = top;
    return p;
}

// Without room for its tiles a sprite unpacks them at ewram_end.
u32 __real_VramMalloc(u32);
u32 __wrap_VramMalloc(u32 tiles)
{
    u32 at = __real_VramMalloc(tiles);

    if (at == (u32)(uintptr_t)ewram_end)
        gKatamLean.end_used = TRUE;
    return at;
}

void __real_LZ77UnCompWram(const u32 *, void *);
void __wrap_LZ77UnCompWram(const u32 *src, void *dest)
{
    TouchPacked(dest);
    __real_LZ77UnCompWram(src, dest);
}

void __real_RLUnCompWram(const u32 *, void *);
void __wrap_RLUnCompWram(const u32 *src, void *dest)
{
    TouchPacked(dest);
    __real_RLUnCompWram(src, dest);
}

void __real_CpuSet(const void *, void *, u32);
void __wrap_CpuSet(const void *src, void *dest, u32 control)
{
    Touch((uintptr_t)dest, (uintptr_t)dest + (control & 0x1FFFFF) * 4);
    __real_CpuSet(src, dest, control);
}

void __real_CpuFastSet(const void *, void *, u32);
void __wrap_CpuFastSet(const void *src, void *dest, u32 control)
{
    Touch((uintptr_t)dest, (uintptr_t)dest + (control & 0x1FFFFF) * 4 + 32);
    __real_CpuFastSet(src, dest, control);
}

// In either direction, whatever the control bits say.
void __real_PortDmaSet(int, const void *, void *, u32);
void __wrap_PortDmaSet(int channel, const void *src, void *dest, u32 control)
{
    u32 bytes = ((control & 0xFFFF) ? (control & 0xFFFF) : 0x10000) * 4;

    Touch((uintptr_t)dest - bytes, (uintptr_t)dest + bytes);
    __real_PortDmaSet(channel, src, dest, control);
}

// The game's only other writer of the maps, and the two functions that call it from its own file.
void __real_sub_08001408(u8, union LevelInfo_1E0, void *, u8 *);
void __wrap_sub_08001408(u8 player, union LevelInfo_1E0 tile, void *old, u8 *oldShape)
{
    Touch(LEVEL, LEVEL_END);
    __real_sub_08001408(player, tile, old, oldShape);
}

void __real_sub_0800A8C8(u8, u8, u8);
void __wrap_sub_0800A8C8(u8 player, u8 x, u8 y)
{
    Touch(LEVEL, LEVEL_END);
    __real_sub_0800A8C8(player, x, y);
}

void __real_sub_0800A8F8(u8, u8, u8);
void __wrap_sub_0800A8F8(u8 player, u8 x, u8 y)
{
    Touch(LEVEL, LEVEL_END);
    __real_sub_0800A8F8(player, x, y);
}

// ---- Snapshots -----------------------------------------------------------------------------------

#define IMAGE(a) (image + ((a) - GBA_EWRAM_BASE))

void KatamLeanSave(u8 *image, struct KatamLean *head, KatamCopy *copy)
{
    bool8 sameLevel = head->magic == MAGIC && head->level == gKatamLean.level;

    copy(IMAGE(GBA_EWRAM_BASE), (void *)GBA_EWRAM_BASE, gKatamLean.heap_top - GBA_EWRAM_BASE);
    copy(IMAGE(HEAP_END), (void *)HEAP_END, LEVEL - HEAP_END);
    if (!sameLevel)
        copy(IMAGE(LEVEL), (void *)LEVEL, LEVEL_END - LEVEL);
    copy(IMAGE(LEVEL_END), (void *)LEVEL_END, REST_END - LEVEL_END);
    if (gKatamLean.end_used)
        copy(IMAGE(REST_END), (void *)REST_END, EWRAM_TOP - REST_END);
    *head = gKatamLean;
}

void KatamLeanLoad(const u8 *image, const struct KatamLean *head, KatamCopy *copy)
{
    copy((void *)GBA_EWRAM_BASE, IMAGE(GBA_EWRAM_BASE), head->heap_top - GBA_EWRAM_BASE);
    if (gKatamLean.heap_top > head->heap_top)
        memset((void *)(uintptr_t)head->heap_top, 0, gKatamLean.heap_top - head->heap_top);
    copy((void *)HEAP_END, IMAGE(HEAP_END), LEVEL - HEAP_END);
    if (gKatamLean.level != head->level)
        copy((void *)LEVEL, IMAGE(LEVEL), LEVEL_END - LEVEL);
    copy((void *)LEVEL_END, IMAGE(LEVEL_END), REST_END - LEVEL_END);
    if (head->end_used)
        copy((void *)REST_END, IMAGE(REST_END), EWRAM_TOP - REST_END);
    else if (gKatamLean.end_used)
        memset((void *)REST_END, 0, EWRAM_TOP - REST_END);
    gKatamLean = *head;
}
#endif

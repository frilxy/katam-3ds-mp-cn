#include "katam_lean.h"
#if KATAM_LEAN
#include "functions.h"
#include "bg.h"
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
#define VRAM_END  (GBA_VRAM_BASE + GBA_VRAM_SIZE)
#define BLOCKS    (GBA_VRAM_SIZE / KATAM_VRAM_BLOCK)
#define BLOCK(a)  (((a) - GBA_VRAM_BASE) / KATAM_VRAM_BLOCK)
// The maps of the backgrounds in play and in the pause menu: the game stores into them directly, from many places, so they
// are always copied. Everything else in video memory is written through the functions below only.
#define MAPS      0x0600B000u
#define MAPS_END  0x06010000u
#define MAGIC 0x4B4C4541u
// Parts between HEAP_END and REST_END that the game writes only at a door, when a tile of a room changes or in the demo: each
// has a number as video memory has, and a snapshot leaves out those with equal numbers. All borders are multiples of 32, so a
// part may be a little smaller than its array: what is cut off is copied always.
// Nothing checks these while a game runs, as LookAtVram() does for video memory. A store that no wrapper below sees leaves an old
// map behind after a rollback, on one console only. So after a change of the game's code: make -C port/core/tests lean.
#define PARTS 7
static const struct { u32 from, to; } kPart[PARTS] = {
    { 0x02024EE0, 0x02026D40 }, // gUnk_02024ED0: what is solid, of 4 rooms
    { 0x02026D60, 0x02028BE0 }, // gUnk_02026D60: the shape of the 4 rooms
    { LEVEL, 0x0202CBC0 }, { 0x0202CBC0, 0x020308C0 }, { 0x020308C0, 0x020345A0 }, { 0x020345A0, LEVEL_END }, // the maps, about one room each
    { 0x020389A0, 0x0203A9A0 }, // gUnk_02038990: the buttons of the demo
};
// The numbers live where the blocks of video memory with maps would have theirs: those are copied always and have none.
#define PART(head) ((head)->vram + BLOCK(MAPS))

struct KatamLean gKatamLean = { MAGIC, GBA_EWRAM_BASE + 32, 0, 1 };
u32 gKatamLeanMissed;
static bool8 sCopyAll; // of video memory
static u32 sLevels = 1; // never goes back, so that no number stands for two different maps

// The number is new, so no image of an earlier game can pass for one with the maps of this.
void KatamLeanStart(void)
{
    u32 i;

    gKatamLean = (struct KatamLean){ MAGIC, GBA_EWRAM_BASE + 32, FALSE, ++sLevels };
    for (i = 0; i < BLOCKS; i++)
        gKatamLean.vram[i] = ++sLevels;
}

static void Touch(uintptr_t from, uintptr_t to)
{
    u32 i;

    if (from >= kPart[PARTS - 1].to || to <= kPart[0].from || from >= to)
        return;
    sLevels++;
    for (i = 0; i < PARTS; i++)
        if (from < kPart[i].to && to > kPart[i].from)
            PART(&gKatamLean)[i] = sLevels;
    if (from < LEVEL_END && to > LEVEL)
        gKatamLean.level = sLevels;
}

static void TouchParts(void) { Touch(kPart[0].from, kPart[PARTS - 1].to); }

static void TouchVram(uintptr_t from, uintptr_t to)
{
    u32 i, end;

    if (from >= VRAM_END || to <= GBA_VRAM_BASE || from >= to)
        return;
    i = from < GBA_VRAM_BASE ? 0 : BLOCK(from);
    end = to > VRAM_END ? BLOCKS : BLOCK(to - 1) + 1;
    for (sLevels++; i < end; i++)
        if (i - BLOCK(MAPS) >= BLOCK(MAPS_END) - BLOCK(MAPS)) // those with maps are copied always, and their numbers are the parts'
            gKatamLean.vram[i] = sLevels;
}

// The game also passes sources that are not in memory: only the ROM is asked for the length.
static void TouchPacked(const u32 *src, const void *dest)
{
    if ((uintptr_t)dest < GBA_EWRAM_BASE || (uintptr_t)dest >= kPart[PARTS - 1].to)
        return;
    if ((uintptr_t)src >= GBA_ROM_BASE && (uintptr_t)src < GBA_ROM_BASE + 0x1000000)
        Touch((uintptr_t)dest, (uintptr_t)dest + (*src >> 8));
    else
        Touch((uintptr_t)dest, kPart[PARTS - 1].to);
}

static void TouchPackedVram(const void *src, const void *dest)
{
    if ((uintptr_t)dest >= GBA_VRAM_BASE && (uintptr_t)dest < VRAM_END) // then src is in memory
        TouchVram((uintptr_t)dest, (uintptr_t)dest + (*(const u32 *)src >> 8));
}

// ---- What was unpacked from the ROM is kept --------------------------------------------------------
// A door unpacks the new room's data, and so does every replay of that frame: more than half of what such a frame costs.
// Only the ROM, which never changes, is a source here, so this is no part of the state. KATAM_KEEP: bytes, 0 = off.
#if KATAM_KEEP
#define KEPT 64
static u8 sKeep[KATAM_KEEP] __attribute__((aligned(32)));
static struct { const u32 *src; u32 at, size; } sKept[KEPT];
static u32 sKeepAt, sKeepNext;

static void Unpack(const u32 *src, void *dest, void (*real)(const u32 *, void *))
{
    u32 size, i;

    if ((uintptr_t)src < GBA_ROM_BASE || (uintptr_t)src >= GBA_ROM_BASE + 0x1000000 || (size = *src >> 8) < 256 || size > KATAM_KEEP / 2) {
        real(src, dest);
        return;
    }
    for (i = 0; i < KEPT; i++)
        if (sKept[i].src == src) {
            memcpy(dest, sKeep + sKept[i].at, size);
            return;
        }
    real(src, dest);
    if (sKeepAt + size > KATAM_KEEP)
        sKeepAt = 0;
    for (i = 0; i < KEPT; i++) // what lies there now is lost
        if (sKept[i].at < sKeepAt + size && sKept[i].at + sKept[i].size > sKeepAt)
            sKept[i].src = NULL;
    memcpy(sKeep + sKeepAt, dest, size);
    sKept[sKeepNext].src = src;
    sKept[sKeepNext].at = sKeepAt;
    sKept[sKeepNext].size = size;
    sKeepNext = (sKeepNext + 1) % KEPT;
    sKeepAt += (size + 31) & ~31u;
}
#else
#define Unpack(src, dest, real) real(src, dest)
#endif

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
    TouchPacked(src, dest);
    TouchPackedVram(src, dest);
    Unpack(src, dest, __real_LZ77UnCompWram);
}

void __real_LZ77UnCompVram(const u32 *, void *);
void __wrap_LZ77UnCompVram(const u32 *src, void *dest)
{
    TouchPacked(src, dest);
    TouchPackedVram(src, dest);
    Unpack(src, dest, __real_LZ77UnCompVram);
}

void __real_RLUnCompWram(const u32 *, void *);
void __wrap_RLUnCompWram(const u32 *src, void *dest)
{
    TouchPacked(src, dest);
    TouchPackedVram(src, dest);
    Unpack(src, dest, __real_RLUnCompWram);
}

void __real_RLUnCompVram(const u32 *, void *);
void __wrap_RLUnCompVram(const u32 *src, void *dest)
{
    TouchPacked(src, dest);
    TouchPackedVram(src, dest);
    Unpack(src, dest, __real_RLUnCompVram);
}

void __real_CpuSet(const void *, void *, u32);
void __wrap_CpuSet(const void *src, void *dest, u32 control)
{
    Touch((uintptr_t)dest, (uintptr_t)dest + (control & 0x1FFFFF) * 4);
    TouchVram((uintptr_t)dest & ~3u, (uintptr_t)dest + (control & 0x1FFFFF) * (control & CPU_SET_32BIT ? 4 : 2));
    __real_CpuSet(src, dest, control);
}

void __real_CpuFastSet(const void *, void *, u32);
void __wrap_CpuFastSet(const void *src, void *dest, u32 control)
{
    Touch((uintptr_t)dest, (uintptr_t)dest + (control & 0x1FFFFF) * 4 + 32);
    TouchVram((uintptr_t)dest & ~3u, (uintptr_t)dest + (control & 0x1FFFFF) * 4 + 32);
    __real_CpuFastSet(src, dest, control);
}

// EWRAM in either direction, whatever the control bits say.
void __real_PortDmaSet(int, const void *, void *, u32);
void __wrap_PortDmaSet(int channel, const void *src, void *dest, u32 control)
{
    u32 bytes = ((control & 0xFFFF) ? (control & 0xFFFF) : 0x10000) * 4;

    Touch((uintptr_t)dest - bytes, (uintptr_t)dest + bytes);
    if ((uintptr_t)dest >= GBA_VRAM_BASE && (uintptr_t)dest < VRAM_END) {
        if (!(control >> 16 & DMA_32BIT))
            bytes /= 2;
        if ((control >> 16 & 0x60) == DMA_DEST_DEC)
            TouchVram((uintptr_t)dest - bytes, (uintptr_t)dest + 4);
        else
            TouchVram((uintptr_t)dest & ~3u, (uintptr_t)dest + bytes);
        if (control >> 16 & (DMA_START_MASK | DMA_REPEAT))
            sCopyAll = TRUE; // it runs later, unseen. The game has none
    }
    __real_PortDmaSet(channel, src, dest, control);
}

// The game's only other writer of the maps: one tile of a room changes, which happens in fights all the time. It stores four
// entries of the room's map, two in each of two rows, and one of gUnk_02024ED0. Exactly these addresses are noted, computed
// as there, so the maps of the other rooms stay out of the next snapshots.
void __real_sub_08001408(u8, union LevelInfo_1E0, void *, u8 *);
void __wrap_sub_08001408(u8 player, union LevelInfo_1E0 tile, void *old, u8 *oldShape)
{
    const struct LevelInfo *level = gCurLevelInfo + player;

    if (player >= 4 || level->unk65E >= 4) // not one of the four rooms
        TouchParts();
    else {
        u32 x = tile.pat1->unk02, y = tile.pat1->unk03, row = level->roomWidth >> 3, at = (y << 1) * row + x * 2;
        uintptr_t map = (uintptr_t)&gUnk_02028EE0[level->unk65E], solid = (uintptr_t)gUnk_02024ED0[level->unk65E] + y * (row / 2) + x;

        Touch(map + at, map + (at + row + 2) * 2); // from the first byte in a map of bytes to the last in a map of words
        Touch(solid, solid + 1);
    }
    __real_sub_08001408(player, tile, old, oldShape);
}

// The two functions that call it from its own file. Nothing calls them.
void __real_sub_0800A8C8(u8, u8, u8);
void __wrap_sub_0800A8C8(u8 player, u8 x, u8 y)
{
    TouchParts();
    __real_sub_0800A8C8(player, x, y);
}

void __real_sub_0800A8F8(u8, u8, u8);
void __wrap_sub_0800A8F8(u8 player, u8 x, u8 y)
{
    TouchParts();
    __real_sub_0800A8F8(player, x, y);
}

// A mirror door opens or closes: one entry of gUnk_02024ED0, stored directly.
u8 __real_sub_0800255C(u8, u16, u16, u8);
u8 __wrap_sub_0800255C(u8 player, u16 x, u16 y, u8 value)
{
    Touch(kPart[0].from, kPart[0].to);
    return __real_sub_0800255C(player, x, y, value);
}

// The demo's buttons: filled through CpuSet, which is seen above, and these two store into them directly.
void __real_sub_080204B0(u16, void *, u32);
void __wrap_sub_080204B0(u16 player, void *src, u32 count)
{
    Touch(kPart[PARTS - 1].from, kPart[PARTS - 1].to);
    __real_sub_080204B0(player, src, count);
}

u16 __real_sub_0802055C(u16);
u16 __wrap_sub_0802055C(u16 player)
{
    Touch(kPart[PARTS - 1].from, kPart[PARTS - 1].to);
    return __real_sub_0802055C(player);
}

// Pictures of sprites in a background, and pieces of a background that are turned over: stored into the map directly, and that
// can be anywhere.
u32 __real_sub_0815436C(void);
u32 __wrap_sub_0815436C(void)
{
    if (gUnk_030068B0 != 0)
        TouchVram(GBA_VRAM_BASE, MAPS);
    return __real_sub_0815436C();
}

bool32 __real_sub_08153184(void);
bool32 __wrap_sub_08153184(void)
{
    u32 i;

    for (i = gUnk_03003A04; i != gUnk_03003790; i = (i + 1) & 0xF)
        if (gUnk_03002400[i]->unk2E & 0x180) {
            TouchVram(GBA_VRAM_BASE, MAPS);
            break;
        }
    return __real_sub_08153184();
}

// ---- Snapshots -----------------------------------------------------------------------------------

// Copies the blocks for which the image and the present have different numbers, and the maps. In as few pieces as possible.
static void CopyVram(u8 *to, const u8 *from, const u32 *a, const u32 *b, bool8 all, KatamCopy *copy)
{
    u32 i, start;

#define SAME(i) (a[i] == b[i] && !all && ((i) < BLOCK(MAPS) || (i) >= BLOCK(MAPS_END)))
    for (i = 0; i < BLOCKS; i++) {
        if (SAME(i))
            continue;
        for (start = i++; i < BLOCKS && !SAME(i); i++) {}
        copy(to + start * KATAM_VRAM_BLOCK, from + start * KATAM_VRAM_BLOCK, (i - start) * KATAM_VRAM_BLOCK);
    }
#undef SAME
}

// Two blocks in each snapshot, in turn: one that was left out has to be equal. If the game ever does write past the functions
// above, this ends the shortcut and says so.
static void LookAtVram(const u8 *image, const u32 *had)
{
    static u32 at;
    u32 k;

    for (k = 0; k < 2; k++) {
        at = (at + 1) % BLOCKS;
        if (at == BLOCK(MAPS))
            at = BLOCK(MAPS_END);
        if (had[at] == gKatamLean.vram[at]
         && memcmp(image + at * KATAM_VRAM_BLOCK, (const u8 *)GBA_VRAM_BASE + at * KATAM_VRAM_BLOCK, KATAM_VRAM_BLOCK) != 0) {
            gKatamLeanMissed = GBA_VRAM_BASE + at * KATAM_VRAM_BLOCK;
            sCopyAll = TRUE;
        }
    }
}

const u32 *KatamLeanVram(void) { return sCopyAll ? NULL : gKatamLean.vram; }

#define IMAGE(a) (image + ((a) - GBA_EWRAM_BASE))

// From HEAP_END to REST_END without the parts whose numbers are equal, in as few pieces as possible.
static void CopyRest(u8 *to, const u8 *from, const u32 *a, const u32 *b, bool8 all, KatamCopy *copy)
{
    u32 i, start = HEAP_END;

    for (i = 0; i < PARTS; i++)
        if (a[i] == b[i] && !all) {
            if (kPart[i].from > start)
                copy(to + (start - HEAP_END), from + (start - HEAP_END), kPart[i].from - start);
            start = kPart[i].to;
        }
    copy(to + (start - HEAP_END), from + (start - HEAP_END), REST_END - start);
}

void KatamLeanSave(u8 *image, u8 *vram, struct KatamLean *head, KatamCopy *copy)
{
    bool8 ours = head->magic == MAGIC;

    copy(IMAGE(GBA_EWRAM_BASE), (void *)GBA_EWRAM_BASE, gKatamLean.heap_top - GBA_EWRAM_BASE);
    CopyRest(IMAGE(HEAP_END), (const u8 *)HEAP_END, PART(head), PART(&gKatamLean), !ours, copy);
    if (gKatamLean.end_used)
        copy(IMAGE(REST_END), (void *)REST_END, EWRAM_TOP - REST_END);
    if (ours && !sCopyAll)
        LookAtVram(vram, head->vram);
    CopyVram(vram, (const u8 *)GBA_VRAM_BASE, head->vram, gKatamLean.vram, !ours || sCopyAll, copy);
    *head = gKatamLean;
}

void KatamLeanLoad(const u8 *image, const u8 *vram, const struct KatamLean *head, KatamCopy *copy)
{
    copy((void *)GBA_EWRAM_BASE, IMAGE(GBA_EWRAM_BASE), head->heap_top - GBA_EWRAM_BASE);
    if (gKatamLean.heap_top > head->heap_top)
        memset((void *)(uintptr_t)head->heap_top, 0, gKatamLean.heap_top - head->heap_top);
    CopyRest((u8 *)HEAP_END, IMAGE(HEAP_END), PART(head), PART(&gKatamLean), FALSE, copy);
    if (head->end_used)
        copy((void *)REST_END, IMAGE(REST_END), EWRAM_TOP - REST_END);
    else if (gKatamLean.end_used)
        memset((void *)REST_END, 0, EWRAM_TOP - REST_END);
    CopyVram((u8 *)GBA_VRAM_BASE, vram, head->vram, gKatamLean.vram, sCopyAll, copy);
    gKatamLean = *head;
}
#endif

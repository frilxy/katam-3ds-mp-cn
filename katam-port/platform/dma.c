/* DMA channels.
 *
 * The game uses DMA for three different things and the port has to tell them
 * apart:
 *
 *   immediate transfers  -- most of them; VRAM/OAM/palette uploads.  Run now.
 *   VBlank transfers     -- the OAM and palette flush each frame.
 *   HBlank transfers     -- per-scanline effects.  main.c arms channel 0 with
 *                           DMA_START_HBLANK | DMA_REPEAT | DMA_DEST_RELOAD to
 *                           feed a new value to a register every scanline.
 *                           The PPU drives these from its scanline loop.
 *
 * Real DMA also stalls the CPU, and games lean on that for timing.  Nothing
 * here is cycle-accurate, so immediate transfers simply complete before the
 * store returns -- which is why DmaWait is compiled to nothing.
 */

#include <string.h>

#include "port/port.h"
#include "port/backend.h"
#include "port/dma.h"
#include "gba/io_reg.h"

/* C linkage for the 64-bit builds.
 *
 * Those compile the game as C++ and tools/cxxify.py gives it C linkage, so
 * everything on the seam has to agree.  It is applied to platform/*.c as a
 * class rather than to the files that happened to break: the failure is an
 * undefined reference to a mangled name, or -- for a `const`, which is
 * internal-linkage in C++ and external in C -- to a symbol that is plainly
 * defined a few lines away.  Neither says which file to fix, and the set of
 * files that need it changes whenever a declaration moves.  A no-op in C.
 *
 * The block opens below the includes so that SDL and the system headers stay
 * outside it. */
#ifdef __cplusplus
extern "C" {
#endif

struct DmaChannel {
    const u8 *src;
    u8 *dest;
    const u8 *srcReload;
    u8 *destReload;
    u32 count;
    u16 flags;
    u8 armed;
};

static struct DmaChannel sChannels[4];

#define DMA_TIMING(f)   ((f) & 0x3000)
#define TIMING_NOW      0x0000
#define TIMING_VBLANK   0x1000
#define TIMING_HBLANK   0x2000
#define TIMING_SPECIAL  0x3000

#define DEST_CTRL(f)    (((f) >> 5) & 3)
#define SRC_CTRL(f)     (((f) >> 7) & 3)
#define CTRL_INC        0
#define CTRL_DEC        1
#define CTRL_FIXED      2
#define CTRL_INC_RELOAD 3

/* Is [addr, addr+len) inside a region the console actually decodes?
 *
 * The port's whole memory map lives at its true GBA addresses, so a DMA with a
 * stale pointer does not fault at the pointer: it faults inside the copy loop,
 * tens of frames after whatever queued it.  In wasm that is reported as "out
 * of bounds memory access" with no address at all; natively it is a SIGSEGV
 * somewhere in a memcpy.  The VBlank queue in main.c makes this worse -- an
 * entry is enqueued in one frame and drained in the next, so the stack at the
 * fault names the drain, never the code that supplied the pointer.
 *
 * Checking the endpoints here catches it at the transfer, where the channel
 * still knows its source, destination, count and flags.
 */
static int RangeOk(uintptr_t addr, u32 len)
{
    /* The regions the GBA decodes, in map order.  ROM is sized to the real
     * cartridge address space rather than the loaded image: the game reads
     * past the end of its own data in a few places and the hardware simply
     * returns open bus.
     *
     * The BIOS at 0 is left out: a GBA ignores what is written there. */
    static const struct { uintptr_t base; u32 size; } kRegions[] = {
        { GBA_EWRAM_BASE, GBA_EWRAM_SIZE }, { GBA_IWRAM_BASE, GBA_IWRAM_SIZE },
        { GBA_IO_BASE,    GBA_IO_SIZE    }, { GBA_PLTT_BASE,  GBA_PLTT_SIZE  },
        { GBA_VRAM_BASE,  GBA_VRAM_SIZE  }, { GBA_OAM_BASE,   GBA_OAM_SIZE   },
        { GBA_ROM_BASE,   GBA_ROM_MAX    }, { GBA_SRAM_BASE,  GBA_SRAM_SIZE  },
    };
    u32 i;

    if (addr + len < addr)                           /* wrapped */
        return 0;

    /* The console's own map first: it answers almost every transfer, and it is
     * a handful of compares against constants. */
    for (i = 0; i < sizeof(kRegions) / sizeof(kRegions[0]); i++)
        if (kRegions[i].size != 0
         && addr >= kRegions[i].base
         && addr + len <= kRegions[i].base + kRegions[i].size)
            return 1;

    /* Otherwise it is either a stale GBA pointer or the port's own C data.
     * DmaFill passes the address of a local holding the fill value, so a
     * perfectly ordinary transfer has a source outside the map, and
     * build/generated/rom_copies.c gives a few ROM arrays real storage.  Only
     * the host can tell those from a wild pointer; see PortHostRangeOk. */
    return PortHostRangeOk(addr, len);
}

static u32 sBadTransfers;

/* The two shapes the original makes as well, see RunTransfer: the backdrop of a room that has none
 * (its background data is all ones), and sprite tiles loaded to a sprite without tile memory,
 * so into the BIOS, where a write does nothing. */
static int AlsoInOriginal(int srcOk, int destOk, uintptr_t dest)
{
    int i;

    if (srcOk)
        return !destOk && dest < 0x4000;
    if (destOk && dest >= 0x06000000 && dest < 0x06010000)
        for (i = 0; i < 4; i++) /* gCurLevelInfo[i].unkC0[0].unk10 */
            if (*(const u32 *)(uintptr_t)(0x02023530 + i * 0x668 + 0xD0) == 0xFFFFFFFF)
                return 1;
    return 0;
}
/* Indexed by shape: bit 0 = source left the map, bit 1 = destination
 * did.  Index 0 is unused -- a transfer with neither is not bad. */
static u32 sBadByShape[4];
static u32 sTransferCount;

/* Both endpoints of a run, given the address-control mode: a decrementing
 * transfer ends below where it started, a fixed one never moves. */
static void SpanOf(uintptr_t start, u32 ctrl, u32 unit, u32 count,
                   uintptr_t *lo, u32 *len)
{
    if (ctrl == CTRL_DEC) {
        *len = count * unit;
        *lo = start - (count - 1) * unit;
    } else if (ctrl == CTRL_FIXED) {
        *len = unit;
        *lo = start;
    } else {
        *len = count * unit;
        *lo = start;
    }
}

static void RunTransfer(struct DmaChannel *ch)
{
    u32 unit = (ch->flags & DMA_32BIT) ? 4 : 2;
    u32 destCtrl = DEST_CTRL(ch->flags);
    u32 srcCtrl = SRC_CTRL(ch->flags);
    /* The hardware ignores the low address bits for the transfer width -- a
     * 32-bit DMA from 0x...2 reads from 0x...0.  The game relies on that: it
     * passes addresses that are not unit-aligned and gets aligned transfers
     * back.  Without this mask the port reads a window shifted by one or two
     * bytes, which corrupts whatever it copies rather than failing. */
    const u8 *src = (const u8 *)((uintptr_t)ch->src & ~(uintptr_t)(unit - 1));
    u8 *dest = (u8 *)((uintptr_t)ch->dest & ~(uintptr_t)(unit - 1));
    u32 i;

    if (ch->count == 0)
        return;

    {
        uintptr_t srcLo, destLo;
        u32 srcLen, destLen;

        SpanOf((uintptr_t)src, srcCtrl, unit, ch->count, &srcLo, &srcLen);
        SpanOf((uintptr_t)dest, destCtrl, unit, ch->count, &destLo, &destLen);

        /* Every transfer, in order, when asked for.  This is the most direct
         * instrument the port has for "the tiles never arrived": it watches
         * the data movement itself rather than the memory afterwards, so a
         * missing upload shows up as a missing line rather than as a hash that
         * stopped matching several frames later.  Diff two builds' streams and
         * the first differing line *is* the fault. */
        if (PortDmaTracing()) {
            /* n= and f= were added after the first comparison run, and they are
             * what makes the log usable rather than merely available: without
             * them, "the streams differ at line 27263" cannot be turned into a
             * frame to re-run, or into a transfer to ask for a stack at.  The
             * counter advances for refused transfers too, so that the two
             * builds number the same events even where one of them declines
             * one. */
            PortLog("[dma] n=%u f=%u ch=%u src=%08X dest=%08X count=%u unit=%u "
                    "ctrl=%04X",
                    (unsigned)sTransferCount, (unsigned)PortFrameNumber(),
                    (unsigned)(ch - sChannels), (unsigned)(uintptr_t)src,
                    (unsigned)(uintptr_t)dest, (unsigned)ch->count,
                    (unsigned)unit, (unsigned)ch->flags);
            if (PortDmaStackWanted(sTransferCount))
                PortCallStack("dma");
        }
        sTransferCount++;

        if (!RangeOk(srcLo, srcLen) || !RangeOk(destLo, destLen)) {
            /* Two shapes of these are expected, not faults, and both were
             * confirmed under a debugger rather than assumed -- see
             * docs/STATUS.md.
             *
             *   bad source.  A room with no second object layer gets
             *   `CpuFill16(0xFFFF, &levelInfo->unk180[2], ...)` for that
             *   descriptor, so the tilemap blitter walks it with unk10 =
             *   0xFFFFFFFF and unk14 = 65535 and the address wanders off the
             *   map.  Measured: the reported sources differ by exactly
             *   unk14 * 2, the blitter's own row stride.  On hardware that
             *   reads open bus into a screen block for a disabled layer.
             *
             *   destination 0.  A sprite runs its GetTiles animation command
             *   with tilesVram == 0, which the game sets deliberately in five
             *   places (intro.c, title_screen.c).  Address 0 is BIOS ROM, so
             *   the write is discarded by the hardware.
             *
             * The budget is per shape, and that is the point of it.  It used
             * to be five reports total "so a genuinely new one is still
             * visible", and it did the opposite: those two shapes account for
             * exactly five in an ordinary run, so a novel bad transfer arriving
             * sixth was suppressed in silence -- the cap was spent defending
             * the cases we already understood.  Counting each shape separately
             * means a new one always gets its own lines, and PortDmaBadCounts
             * reports the totals at the end so nothing is lost to the cap. */
            unsigned shape = (RangeOk(srcLo, srcLen) ? 0u : 1u)
                           | (RangeOk(destLo, destLen) ? 0u : 2u);

            if (AlsoInOriginal(RangeOk(srcLo, srcLen), RangeOk(destLo, destLen), destLo))
                return;
            sBadTransfers++;
            sBadByShape[shape]++;
            if (sBadByShape[shape] <= 3) {
                /* n= and f= for the same reason the trace line carries them:
                 * without a transfer number this message cannot be turned into
                 * a PORT_DMA_STACK window, or lined up against the trace, or
                 * matched between two builds.  It went without them for a long
                 * time and every investigation started by adding them back. */
                PortError("[katam-port] DMA leaves the map: n=%u f=%u "
                        "src=0x%08X%s dest=0x%08X%s count=%u unit=%u "
                        "flags=0x%04X",
                        (unsigned)(sTransferCount - 1),
                        (unsigned)PortFrameNumber(),
                        (unsigned)srcLo, RangeOk(srcLo, srcLen) ? "" : " <-- bad",
                        (unsigned)destLo, RangeOk(destLo, destLen) ? "" : " <-- bad",
                        (unsigned)ch->count, (unsigned)unit,
                        (unsigned)ch->flags);
                if (PortDmaBadStackWanted())
                    PortCallStack("dma-bad");
            }
            else if (sBadByShape[shape] == 4)
                PortLog("[katam-port] further bad DMA transfers of this shape "
                        "suppressed (src%s dest%s)",
                        (shape & 1) ? " bad" : " ok",
                        (shape & 2) ? " bad" : " ok");
            /* Skip it rather than trap.  On hardware an undecoded address
             * reads open bus and writes nowhere -- the transfer is garbage
             * either way, but the game keeps running, and one session then
             * reports every bad transfer instead of only the first. */
            return;
        }
    }

    PORT_WATCH("DMA", dest, ch->count * unit, src);

    /* A copy onwards whose two ends lie apart, as one block. One unit after the other stay: ends that
     * overlap or run backwards, a fixed address, registers, and what runs at the end of a picture line. */
    {
        u32 bytes = ch->count * unit;
        uintptr_t s = (uintptr_t)src, d = (uintptr_t)dest;

        if ((srcCtrl == CTRL_INC || srcCtrl == CTRL_INC_RELOAD) && (destCtrl == CTRL_INC || destCtrl == CTRL_INC_RELOAD)
         && (s + bytes <= d || d + bytes <= s) && (s >> 24) != 4 && (d >> 24) != 4 && DMA_TIMING(ch->flags) != TIMING_HBLANK) {
            memcpy(dest, src, bytes);
            src += bytes;
            dest += bytes;
            goto moved;
        }
        /* One value into a whole range that does not hold the value itself. */
        if (srcCtrl == CTRL_FIXED && (destCtrl == CTRL_INC || destCtrl == CTRL_INC_RELOAD)
         && (s + unit <= d || d + bytes <= s) && (s >> 24) != 4 && (d >> 24) != 4 && DMA_TIMING(ch->flags) != TIMING_HBLANK) {
            u32 v = unit == 4 ? *(const u32 *)src : *(const u16 *)src * 0x10001u;
            if (v == (v & 0xFF) * 0x01010101u) {
                memset(dest, v & 0xFF, bytes);
                dest += bytes;
            } else {
                u8 *end = dest + bytes;

                if (((uintptr_t)dest & 2) != 0) {
                    *(u16 *)dest = v;
                    dest += 2;
                }
                for (; end - dest >= 4; dest += 4)
                    *(u32 *)dest = v;
                if (dest != end) {
                    *(u16 *)dest = v;
                    dest += 2;
                }
            }
            goto moved;
        }
    }
    for (i = 0; i < ch->count; i++) {
        if (unit == 4)
            *(u32 *)dest = *(const u32 *)src;
        else
            *(u16 *)dest = *(const u16 *)src;

        if (srcCtrl == CTRL_INC || srcCtrl == CTRL_INC_RELOAD)
            src += unit;
        else if (srcCtrl == CTRL_DEC)
            src -= unit;

        if (destCtrl == CTRL_INC || destCtrl == CTRL_INC_RELOAD)
            dest += unit;
        else if (destCtrl == CTRL_DEC)
            dest -= unit;
    }

moved:
    PortVBlankConsume(ch->count * unit);

    /* A repeating channel restarts from its latched addresses; DEST_RELOAD
     * additionally rewinds the destination.  A non-repeating one is done. */
    if (ch->flags & DMA_REPEAT) {
        ch->src = (srcCtrl == CTRL_FIXED) ? ch->srcReload : src;
        ch->dest = (destCtrl == CTRL_INC_RELOAD) ? ch->destReload : dest;
    } else {
        ch->armed = 0;
    }
}

/* The usual transfer in one step: at once, onwards, from one place or from a fixed word, all of it in
 * the console's own memory. Nearly every one of the hundred in a frame. Does exactly what RunTransfer()
 * does with it; returns 0 without having done anything if it is any other kind. */
static int Usual(struct DmaChannel *ch)
{
    static const u32 kSize[16] = {
        [2] = GBA_EWRAM_SIZE, [3] = GBA_IWRAM_SIZE, [4] = GBA_IO_SIZE, [5] = GBA_PLTT_SIZE,
        [6] = GBA_VRAM_SIZE, [7] = GBA_OAM_SIZE, [8] = GBA_ROM_MAX, [9] = GBA_SRAM_SIZE,
    };
    u32 unit = (ch->flags & DMA_32BIT) ? 4 : 2, bytes = ch->count * unit;
    uintptr_t s = (uintptr_t)ch->src & ~(uintptr_t)(unit - 1), d = (uintptr_t)ch->dest & ~(uintptr_t)(unit - 1);
    u32 kind = SRC_CTRL(ch->flags);

    if (DEST_CTRL(ch->flags) != CTRL_INC || (ch->flags & DMA_REPEAT) || (kind != CTRL_INC && kind != CTRL_FIXED)
     || d >> 28 || (d & 0xFFFFFF) + bytes > kSize[d >> 24] || PortDmaTracing())
        return 0;
    if (kind == CTRL_INC) {
        if (s >> 28 || (s & 0xFFFFFF) + bytes > kSize[s >> 24] || (s < d + bytes && d < s + bytes))
            return 0;
        PORT_WATCH("DMA", (void *)d, bytes, (const void *)s);
        if (bytes > 32 && d >> 24 != 4) {
            memcpy((void *)d, (const void *)s, bytes);
        } else { /* a few registers */
            u32 i;

            for (i = 0; i < bytes; i += 2)
                *(u16 *)(d + i) = *(const u16 *)(s + i);
        }
    } else {
        u32 v, n = bytes;

        if ((s < d + bytes && d < s + unit) || s + unit < s || !(PortHostRangeOk(s, unit) || RangeOk(s, unit)))
            return 0;
        PORT_WATCH("DMA", (void *)d, bytes, (const void *)s);
        if (unit == 4) {
            v = *(const u32 *)s;
        } else {
            v = *(const u16 *)s;
            if (d & 2) {
                *(u16 *)d = v;
                d += 2;
                n -= 2;
            }
            v |= v << 16;
        }
#ifdef __arm__
        if (n >= 32) { /* gcc writes one word at a time */
            register u32 a __asm__("r4") = v, b __asm__("r5") = v, c __asm__("r6") = v, e __asm__("r7") = v;

            __asm__ volatile("1: stmia %0!, {%2, %3, %4, %5}\n   stmia %0!, {%2, %3, %4, %5}\n"
                             "   sub %1, %1, #32\n   cmp %1, #32\n   bhs 1b"
                             : "+r"(d), "+r"(n) : "r"(a), "r"(b), "r"(c), "r"(e) : "cc", "memory");
        }
#endif
        for (; n >= 4; n -= 4, d += 4)
            *(u32 *)d = v;
        if (n)
            *(u16 *)d = v;
    }
    sTransferCount++;
    PortVBlankConsume(bytes);
    ch->armed = 0;
    return 1;
}

void PortDmaSet(int channel, const void *src, void *dest, u32 control)
{
    struct DmaChannel *ch;
    u16 flags = control >> 16;
    u32 count = control & 0xFFFF;

    if (channel < 0 || channel > 3)
        return;
    ch = &sChannels[channel];

    ch->src = ch->srcReload = (const u8 *)src;
    ch->dest = ch->destReload = (u8 *)dest;
    /* A count of 0 means the maximum: 0x4000 for channels 0-2, 0x10000 for 3. */
    ch->count = count ? count : (channel == 3 ? 0x10000 : 0x4000);
    ch->flags = flags;

    /* Mirror into the IO registers so code that reads them back sees what it
     * wrote.  The game's DmaWait spins on the enable bit, but portify compiles
     * DmaWait away, so the bit is cleared immediately for immediate transfers. */
    ((vu32 *)(REG_ADDR_DMA0 + channel * 12))[0] = (u32)src;
    ((vu32 *)(REG_ADDR_DMA0 + channel * 12))[1] = (u32)dest;

    if (!(flags & DMA_ENABLE)) {
        ch->armed = 0;
        ((vu32 *)(REG_ADDR_DMA0 + channel * 12))[2] = control & ~(DMA_ENABLE << 16);
        return;
    }

    ch->armed = 1;
    if (DMA_TIMING(flags) == TIMING_NOW) {
        if (!Usual(ch))
            RunTransfer(ch);
        ((vu32 *)(REG_ADDR_DMA0 + channel * 12))[2] = control & ~(DMA_ENABLE << 16);
    } else {
        ((vu32 *)(REG_ADDR_DMA0 + channel * 12))[2] = control;
    }
}

/* The channel table is simulation state: DMA_REPEAT and the VBlank/HBlank
 * timings mean an armed channel survives the frame that armed it, and
 * platform/ppu.c drives the HBlank ones from inside the scanline loop.  A
 * rollback that restored the GBA map but not this would re-run a frame with
 * the wrong per-scanline effects still armed -- see platform/port/backend.h.
 *
 * sTransferCount and sBadTransfers are deliberately excluded: they are
 * diagnostic counters, and a rollback that rewound them would make the DMA
 * trace's n= disagree with the number of lines printed. */
/* Totals by shape, for the end-of-run report.  The per-shape cap above keeps
 * the log short; this keeps it honest, because a run that suppressed thirty
 * transfers and one that had three look identical otherwise. */
void PortDmaBadCounts(u32 *total, u32 *srcBad, u32 *destBad, u32 *bothBad)
{
    if (total)   *total   = sBadTransfers;
    if (srcBad)  *srcBad  = sBadByShape[1];
    if (destBad) *destBad = sBadByShape[2];
    if (bothBad) *bothBad = sBadByShape[3];
}

u32 PortDmaStateSize(void)
{
    return (u32)sizeof sChannels;
}

void PortDmaStateSave(void *dest)
{
    memcpy(dest, sChannels, sizeof sChannels);
}

void PortDmaStateLoad(const void *src)
{
    memcpy(sChannels, src, sizeof sChannels);
}

void PortDmaStop(int channel)
{
    if (channel < 0 || channel > 3)
        return;
    sChannels[channel].armed = 0;
    sChannels[channel].flags = 0;
    ((vu32 *)(REG_ADDR_DMA0 + channel * 12))[2] = 0;
}

static void RunTiming(u16 timing)
{
    int i;
    for (i = 0; i < 4; i++) {
        struct DmaChannel *ch = &sChannels[i];
        if (ch->armed && DMA_TIMING(ch->flags) == timing)
            RunTransfer(ch);
    }
}

void PortDmaHBlank(int line)
{
    (void)line;
    RunTiming(TIMING_HBLANK);
}

void PortDmaVBlank(void)
{
    RunTiming(TIMING_VBLANK);
}

#ifdef __cplusplus
}
#endif

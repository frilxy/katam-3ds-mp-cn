/* BIOS syscalls.
 *
 * asm/libagbsyscall.s is 15 one-instruction `swi` wrappers.  Every one of them
 * is a documented, self-contained routine, so this file is a straight
 * reimplementation rather than anything emulated.
 *
 * The one that matters structurally is VBlankIntrWait: on hardware it halts
 * the CPU until the display finishes drawing.  Here it is the frame boundary
 * -- it renders the frame from whatever the game last wrote to VRAM, runs the
 * game's VBlank handler, and yields to the browser.
 */

#include <string.h>

#include "port/port.h"
#include "gba/gba.h"
#include "main.h"
#include "../../../port/core/bios_math.c"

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

unsigned char gPortStopSearch; /* tools/gba_reads.py */
unsigned char gPortSession;
unsigned char gPortWideView;
unsigned char gPortCpuSlots;
#define FOUR(w) w, w, w, w
#define SIXTEEN(w) FOUR(w), FOUR(w), FOUR(w), FOUR(w)
const unsigned gPortBios[64] = { SIXTEEN(0xE3A02004), SIXTEEN(0xE3A02004), SIXTEEN(0xE3A02004), SIXTEEN(0xE3A02004) };

/* Replaced by port/core/katam_core.c. */
__attribute__((weak)) void PortSessionOver(void) {}
__attribute__((weak)) void PortTitle(void) {}
__attribute__((weak)) unsigned char PortMenuLeft(void) { return 0; }
__attribute__((weak)) unsigned char PortMenuRow(void) { return 2; }
__attribute__((weak)) unsigned short PortPressedKeys(void) { return gPressedKeys; }
unsigned gPortSearchesStopped;

/* --- arithmetic ---------------------------------------------------------- */

/* Enemies aim with these, so they give the BIOS's results to the last bit and use no floating point. */
s32 Div(s32 num, s32 denom) { return BiosDiv(num, denom); }
s32 Mod(s32 num, s32 denom) { return BiosMod(num, denom); }
u16 Sqrt(u32 num) { return BiosSqrt(num); }
u16 ArcTan2(s16 x, s16 y) { return BiosArcTan2(x, y); }

/* --- block moves --------------------------------------------------------- */

void CpuSet(const void *src, void *dest, u32 control)
{
    u32 count = control & 0x1FFFFF;
    int fixed = (control & CPU_SET_SRC_FIXED) != 0;
    u32 i;

    PortVBlankConsume(count * ((control & CPU_SET_32BIT) ? 4 : 2));
    PORT_WATCH("CpuSet", dest, count * ((control & CPU_SET_32BIT) ? 4 : 2), src);

    /* Like DMA, the BIOS aligns to the transfer width rather than faulting. */
    if (control & CPU_SET_32BIT) {
        const u32 *s = (const u32 *)((uintptr_t)src & ~(uintptr_t)3);
        u32 *d = (u32 *)((uintptr_t)dest & ~(uintptr_t)3);
        for (i = 0; i < count; i++)
            d[i] = fixed ? *s : s[i];
    } else {
        const u16 *s = (const u16 *)((uintptr_t)src & ~(uintptr_t)1);
        u16 *d = (u16 *)((uintptr_t)dest & ~(uintptr_t)1);
        for (i = 0; i < count; i++)
            d[i] = fixed ? *s : s[i];
    }
}

void CpuFastSet(const void *src, void *dest, u32 control)
{
    /* Hardware moves 8 words at a time and rounds the count up to a multiple
     * of 8.  Callers rely on that rounding. */
    u32 count = ((control & 0x1FFFFF) + 7) & ~7u;
    int fixed = (control & CPU_FAST_SET_SRC_FIXED) != 0;
    const u32 *s = (const u32 *)((uintptr_t)src & ~(uintptr_t)3);
    u32 *d = (u32 *)((uintptr_t)dest & ~(uintptr_t)3);
    u32 i;

    PortVBlankConsume(count * 4);
    PORT_WATCH("CpuFastSet", dest, count * 4, src);

    for (i = 0; i < count; i++)
        d[i] = fixed ? *s : s[i];
}

/* --- decompression -------------------------------------------------------
 * Both formats carry a 4-byte header: type in the low nibble of byte 0,
 * decompressed size in the upper 3 bytes.  The Vram variants exist on hardware
 * only because VRAM cannot take 8-bit writes; here they are the same routine. */

static void LZ77UnComp(const u32 *srcp, void *dest)
{
    const u8 *src = (const u8 *)srcp;
    PORT_WATCH("LZ77UnComp", dest, ((const u8 *)srcp)[1]
               | (((const u8 *)srcp)[2] << 8) | (((const u8 *)srcp)[3] << 16),
               srcp);
    u8 *dst = (u8 *)dest;
    u32 size = (src[1] | (src[2] << 8) | (src[3] << 16));
    u32 written = 0;

    src += 4;
    /* As long as eight whole matches fit, and up to three bytes too much, there is no need to look at
     * the end after every byte. */
    while (size - written >= 8 * 18 + 3) {
        u32 flags = (u32)*src++ << 24;
        u8 *d = dst + written;
        int bit;

        __builtin_prefetch(src + 96); /* the ROM is read in order and is never in the cache */
        if (flags == 0) {
            u32 a = src[0], b = src[1], c = src[2], e = src[3];

            d[0] = a; d[1] = b; d[2] = c; d[3] = e;
            a = src[4]; b = src[5]; c = src[6]; e = src[7];
            d[4] = a; d[5] = b; d[6] = c; d[7] = e;
            src += 8;
            written += 8;
            continue;
        }
        for (bit = 0; bit < 8; bit++, flags <<= 1) {
            if (flags >> 31) {
                u32 b0 = src[0], b1 = src[1];
                u32 len = (b0 >> 4) + 3;
                u32 disp = (((b0 & 0xF) << 8) | b1) + 1;
                const u8 *s = d - disp;
                u8 *e = d + len;

                src += 2;
                /* In whole groups: what is too much is overwritten by the next match. */
                if (disp > 3) {
                    do {
                        u32 p = s[0], q = s[1], r = s[2], t = s[3];

                        s += 4;
                        d[0] = p; d[1] = q; d[2] = r; d[3] = t;
                        d += 4;
                    } while (d < e);
                } else {
                    u32 p = s[0], q = disp == 1 ? p : s[1], r = disp == 3 ? s[2] : p;

                    do { /* over and over the same one, two or three */
                        d[0] = p; d[1] = q; d[2] = r;
                        if (disp != 3)
                            d[3] = q;
                        d += disp == 3 ? 3 : 4;
                    } while (d < e);
                }
                d = e;
            } else {
                *d++ = *src++;
            }
        }
        written = d - dst;
    }
    while (written < size) {
        u8 flags = *src++;
        int bit;

        for (bit = 0; bit < 8 && written < size; bit++) {
            if (flags & 0x80) {
                u32 b0 = *src++;
                u32 b1 = *src++;
                u32 len = (b0 >> 4) + 3;
                u32 disp = (((b0 & 0xF) << 8) | b1) + 1;
                u32 i;

                for (i = 0; i < len && written < size; i++, written++) {
                    dst[written] = dst[written - disp];
                }
            } else {
                dst[written++] = *src++;
            }
            flags <<= 1;
        }
    }
}

void LZ77UnCompWram(const u32 *src, void *dest) { LZ77UnComp(src, dest); }
void LZ77UnCompVram(const u32 *src, u16 *dest) { LZ77UnComp(src, dest); }

static void RLUnComp(const void *srcp, void *dest)
{
    const u8 *src = (const u8 *)srcp;
    u8 *dst = (u8 *)dest;
    u32 size = (src[1] | (src[2] << 8) | (src[3] << 16));
    u32 written = 0;

    src += 4;
    while (written < size) {
        u8 flags = *src++;

        if (flags & 0x80) {
            u32 len = (flags & 0x7F) + 3;
            u8 value = *src++;
            while (len-- && written < size)
                dst[written++] = value;
        } else {
            u32 len = (flags & 0x7F) + 1;
            while (len-- && written < size)
                dst[written++] = *src++;
        }
    }
}

void RLUnCompWram(const u32 *src, void *dest) { RLUnComp(src, dest); }
void RLUnCompVram(const u32 *src, u16 *dest) { RLUnComp(src, dest); }

/* --- system -------------------------------------------------------------- */

void VBlankIntrWait(void)
{
    PortPresentFrame();
}

void SoftReset(u32 resetFlags)
{
    (void)resetFlags;
    /* The game soft-resets on A+B+Start+Select.  Restarting the wasm module is
     * a host concern; report it and keep running rather than dropping into an
     * unreachable state. */
    PortUnimplemented("SoftReset");
}

void RegisterRamReset(u32 resetFlags)
{
    if (resetFlags & RESET_EWRAM)
        memset((void *)GBA_EWRAM_BASE, 0, GBA_EWRAM_SIZE);
    if (resetFlags & RESET_IWRAM)
        memset((void *)GBA_IWRAM_BASE, 0, GBA_IWRAM_SIZE - 0x200);
    if (resetFlags & RESET_PALETTE)
        memset((void *)GBA_PLTT_BASE, 0, GBA_PLTT_SIZE);
    if (resetFlags & RESET_VRAM)
        memset((void *)GBA_VRAM_BASE, 0, GBA_VRAM_SIZE);
    if (resetFlags & RESET_OAM)
        memset((void *)GBA_OAM_BASE, 0, GBA_OAM_SIZE);
}

int MultiBoot(struct MultiBootParam *mp)
{
    (void)mp;
    PortUnimplemented("MultiBoot (link cable)");
    return 1;   /* non-zero: transfer failed */
}

void SoundBiasReset(void) { }
void SoundBiasSet(void) { }

void PortHalt(void)
{
    /* `swi 3` waits for any interrupt.  The only interrupt source the port
     * drives is the frame boundary, so halting is waiting for a frame. */
    PortPresentFrame();
}

#ifdef __cplusplus
}
#endif

// Runs the 160 visible scanlines for the game and has ppu_fast.c draw them. Takes the place of
// katam-port's platform/ppu.c: same entry points, same effects on the game in the same order.
//
// Compile with PPU_PORT_RGBA32=0 on the 3DS: gPortFramebuffer is then left out and only the
// 16-bit picture is made.
#include <string.h>

#include "port/port.h"
#include "port/backend.h"
#include "port/dma.h"
#include "gba/gba.h"
#include "main.h"

#include "ppu_port.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PPU_PORT_RGBA32
#define PPU_PORT_RGBA32 1
#endif

typedef vu16 *Reg16;
typedef vu32 *Reg32;
#define REG(off) (*(Reg16)(GBA_IO_BASE + (off)))
#define REG_WORD(off) (*(Reg32)(GBA_IO_BASE + (off)))

#if PPU_PORT_RGBA32
u32 gPortFramebuffer[PORT_SCREEN_W * PORT_SCREEN_H];
#endif
u32 gPortLayerMask = 0x1F;
u32 gPortLayerForce = 0;

// Where the two affine backgrounds have got to. Game state, unlike everything else here: it
// lasts from one line to the next and is part of a rollback snapshot.
static struct {
    int32_t x[2], y[2];
} sAffine;

static PpuCapture sCapture;
static PpuFrame sFrame;
static PpuWork sWork;
static u32 sPicture32[PORT_SCREEN_W * PORT_SCREEN_H / 2]; // u32 for the alignment
static uint16_t *sOut = (uint16_t *)(void *)sPicture32;
static size_t sStride = PORT_SCREEN_W;
static PpuPortDraw *sDraw;
static void *sDrawUser;
static void (*sEnd)(void);
static uint32_t sCaptured, sImmediate;

void PpuPortSetOutput(uint16_t *out, size_t stride)
{
    sOut = out ? out : (uint16_t *)(void *)sPicture32;
    sStride = out ? stride : PORT_SCREEN_W;
}

const uint16_t *PpuPortPicture(size_t *stride)
{
    if (stride)
        *stride = sStride;
    return sOut;
}

void PpuPortSetDraw(PpuPortDraw *draw, void *user) { sDraw = draw; sDrawUser = user; }
void PpuPortSetEnd(void (*end)(void)) { sEnd = end; }
const PpuCapture *PpuPortCapture(void)
{
    ppu_capture_fill(&sCapture);
    return sCapture.vram ? &sCapture : NULL;
}

void PpuPortCounts(uint32_t *captured, uint32_t *immediate)
{
    *captured = sCaptured;
    *immediate = sImmediate;
}

void PortSetLayerMask(u32 andMask, u32 orMask)
{
    gPortLayerMask = andMask;
    gPortLayerForce = orMask;
}

static u16 EffectiveDispcnt(void)
{
    u32 on = 0x100u * (~gPortLayerMask & 0x1F), force = 0x100u * (gPortLayerForce & 0x1F);

    return (u16)((REG(REG_OFFSET_DISPCNT) & ~on) | force);
}

// A start position register pair: 28 bits, signed.
static int32_t StartPosition(u32 off)
{
    return (int32_t)(REG_WORD(off) << 4) >> 4;
}

u32 PortPpuStateSize(void) { return sizeof sAffine; }
void PortPpuStateSave(void *to) { memcpy(to, &sAffine, sizeof sAffine); }
void PortPpuStateLoad(const void *from) { memcpy(&sAffine, from, sizeof sAffine); }

// Can VRAM, palette or OAM change before the last line? Only an HBlank DMA into them or a
// handler of the game could do it. The game's VCount handler is empty (src/main.c), and its
// HBlank handler does nothing unless callbacks are registered, which no code does.
static int MemoryIsStill(void)
{
    int i;

    if (gNumHBlankIntrs != 0)
        return 0;
    for (i = 0; i < 4; i++) {
        u32 control = REG_WORD(REG_OFFSET_DMA0 + i * 12 + 8) >> 16;

        if ((control & (DMA_ENABLE | 0x3000)) == (DMA_ENABLE | DMA_START_HBLANK)
         && REG_WORD(REG_OFFSET_DMA0 + i * 12 + 4) >> 24 != 0x04)
            return 0;
    }
    return 1;
}

// Does nothing at all happen at the end of the lines: no HBlank DMA and no interrupt that is let through?
static int LinesAreStill(void)
{
    u32 on = REG(REG_OFFSET_IME) & 1 ? REG(REG_OFFSET_IE) : 0, status = REG(REG_OFFSET_DISPSTAT);
    int i;

    if (((status & DISPSTAT_HBLANK_INTR) && (on & INTR_FLAG_HBLANK))
     || ((status & DISPSTAT_VCOUNT_INTR) && (on & INTR_FLAG_VCOUNT)))
        return 0;
    for (i = 0; i < 4; i++)
        if ((REG_WORD(REG_OFFSET_DMA0 + i * 12 + 8) >> 16 & (DMA_ENABLE | 0x3000)) == (DMA_ENABLE | DMA_START_HBLANK))
            return 0;
    return 1;
}

#if PPU_PORT_RGBA32
static void ExpandToRgba32(void)
{
    int x, y;

    for (y = 0; y < PORT_SCREEN_H; y++) {
        const uint16_t *in = sOut + y * sStride;
        u32 *out = &gPortFramebuffer[y * PORT_SCREEN_W];

        for (x = 0; x < PORT_SCREEN_W; x++) {
            u32 c = in[x];
#if PPU_FORMAT == PPU_FMT_RGBA5551
            u32 r = c >> 11 & 31, g = c >> 6 & 31, b = c >> 1 & 31;
#else
            u32 r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
#endif
            out[x] = 0xFF000000u | (b << 3 | b >> 2) << 16 | (g << 3 | g >> 2) << 8 | (r << 3 | r >> 2);
        }
    }
}
#endif

static void Digest(void)
{
    ppu_capture_memory(&sCapture, (const void *)GBA_VRAM_BASE, (const void *)GBA_PLTT_BASE,
                       (const void *)GBA_OAM_BASE);
    ppu_begin(&sFrame, sCapture.vram, sCapture.pal, sCapture.oam, 0);
    ppu_work_begin(&sWork, &sFrame);
}

static int DrawLineNow(int y)
{
    if (memcmp(sCapture.pal, (const void *)GBA_PLTT_BASE, sizeof sCapture.pal) != 0
     || memcmp(sCapture.oam, (const void *)GBA_OAM_BASE, sizeof sCapture.oam) != 0)
        Digest();
    return ppu_line(&sWork, &sFrame, &sCapture.line[y], y, sOut + (size_t)y * sStride);
}

// What the game can notice of a line having been displayed: the affine step, then HBlank with
// its DMA and interrupts. Must happen for every line, whether the frame is drawn or not.
static void EndLine(int y)
{
    u32 status;
    int bg;

    for (bg = 0; bg < 2; bg++) {
        sAffine.x[bg] += (s16)REG(REG_OFFSET_BG2PB + bg * 16);
        sAffine.y[bg] += (s16)REG(REG_OFFSET_BG2PD + bg * 16);
    }
    REG(REG_OFFSET_DISPSTAT) |= DISPSTAT_HBLANK;
    PortDmaHBlank(y);
    if (REG(REG_OFFSET_DISPSTAT) & DISPSTAT_HBLANK_INTR)
        PortDispatchInterrupt(INTR_FLAG_HBLANK);
    status = REG(REG_OFFSET_DISPSTAT); // again: the handler may have changed it
    if ((status & DISPSTAT_VCOUNT_INTR) && status >> 8 == (u32)y)
        PortDispatchInterrupt(INTR_FLAG_VCOUNT);
}

// Optional presentation layer. The game and rollback snapshots always see live VRAM.
extern const uint8_t *game_select_cn_tiles(const uint8_t *, const uint16_t *) __attribute__((weak));

static void RenderFrame(void)
{
    enum { SKIP, LATER, NOW } draw = SKIP;
    int bitmap = 0;
    int y, bg;

    for (bg = 0; bg < 2; bg++) {
        sAffine.x[bg] = StartPosition(REG_OFFSET_BG2X + bg * 16);
        sAffine.y[bg] = StartPosition(REG_OFFSET_BG2X + 4 + bg * 16);
    }
    if (PortRenderEnabled()) {
        draw = MemoryIsStill() ? LATER : NOW;
        if (draw == NOW)
            Digest();
        else
            ppu_capture_memory(&sCapture, (const void *)GBA_VRAM_BASE, (const void *)GBA_PLTT_BASE,
                               (const void *)GBA_OAM_BASE);
    }

    if (draw != SKIP)
        sCapture.same = PPU_LINES_OWN;
    if (draw != NOW && LinesAreStill()) {
        // All lines at once, with the same outcome.
        REG(REG_OFFSET_VCOUNT) = 0;
        REG(REG_OFFSET_DISPSTAT) &= (u16)~(DISPSTAT_VBLANK | DISPSTAT_HBLANK);
        if (draw != SKIP) {
            ppu_capture_line(&sCapture.line[0], (const volatile void *)GBA_IO_BASE, EffectiveDispcnt(), sAffine.x, sAffine.y);
            sCapture.same = PPU_LINES_SAME;
        }
        for (bg = 0; bg < 2; bg++) {
            sAffine.x[bg] += PORT_SCREEN_H * (s16)REG(REG_OFFSET_BG2PB + bg * 16);
            sAffine.y[bg] += PORT_SCREEN_H * (s16)REG(REG_OFFSET_BG2PD + bg * 16);
        }
        REG(REG_OFFSET_VCOUNT) = PORT_SCREEN_H - 1;
        REG(REG_OFFSET_DISPSTAT) |= DISPSTAT_HBLANK;
    } else for (y = 0; y < PORT_SCREEN_H; y++) {
        REG(REG_OFFSET_VCOUNT) = (u16)y;
        REG(REG_OFFSET_DISPSTAT) &= (u16)~(DISPSTAT_VBLANK | DISPSTAT_HBLANK);
        if (draw != SKIP)
            ppu_capture_line(&sCapture.line[y], (const volatile void *)GBA_IO_BASE, EffectiveDispcnt(),
                             sAffine.x, sAffine.y);
        if (draw == NOW)
            bitmap |= DrawLineNow(y);
        EndLine(y);
    }

    if (draw == SKIP)
        return;
    if (draw == NOW) {
        sImmediate++;
    } else {
        sCaptured++;
        if (game_select_cn_tiles)
            sCapture.vram = game_select_cn_tiles(sCapture.vram, sCapture.oam);
        if (sDraw && sDraw(&sCapture, sDrawUser))
            return;
        ppu_capture_fill(&sCapture);
        bitmap = ppu_capture_draw(&sCapture, &sFrame, &sWork, 0, sOut, sStride);
    }
    if (bitmap)
        PortUnimplemented("bitmap display mode");
#if PPU_PORT_RGBA32
    ExpandToRgba32();
#endif
}

void PortRenderFrame(void)
{
    RenderFrame();
    if (sEnd)
        sEnd();
}

#ifdef __cplusplus
}
#endif

// Compiled as port-src/src/paints.c, with the game. See paints.h.
#include "global.h"
#include "main.h"
#include "palette.h"
#include "core/paints.inc"

void PortPaintLoad(uint8_t palette, uint8_t colour, bool ufo) // as sub_08155400 does it
{
    const u16 *from;
    u32 count = ufo ? 11 : 10; // the others are the same in every paint, or belong to the ability

    if (!paint_is_ours(colour))
        return;
    from = (ufo ? kPaintUfo : kPaintBody)[colour - PAINT_OURS] + 2;
    if (gMainFlags & MAIN_FLAG_OBJ_PALETTE_TRANSFORMATION_ENABLE) {
        LoadObjPaletteWithTransformation(from, 0x10 * palette + 2, count);
    } else {
        CpuCopy16(from, &gObjPalette[0x10 * palette + 2], count * sizeof(u16));
        gMainFlags |= MAIN_FLAG_OBJ_PALETTE_SYNC_ENABLE;
    }
}

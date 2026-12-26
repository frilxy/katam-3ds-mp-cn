// One frame of GBA hardware. platform/main.c is included, not linked, because its frame
// counter, VBlank budget and key state are static.
#define PortPresentFrame SharedPresentFrame
#define main PortUnusedMain
#include "platform/main.c"
#undef PortPresentFrame
#undef main
#include "katam_int.h"

u32 gKatamVBlankBudget = 0x7FFFFFFF;

void KatamLatchKeys(u16 keys)
{
    keys &= KATAM_KEYS;
    // A+B+Start+Select resets the cartridge, which the port cannot do; the game would hang.
    if ((keys & 0xF) == 0xF)
        keys &= ~START_BUTTON;
    sKeysDown = keys;
    *(vu16 *)(GBA_IO_BASE + REG_OFFSET_KEYINPUT) = ~keys & KATAM_KEYS;
}

// VBlankIntrWait(): the game has finished a frame. The display flush and the sound follow.
void PortPresentFrame(void)
{
    // On a GBA a VRAM queue too long for one VBlank costs a frame: the next turn of the main
    // loop does no more than drain it. Here it always drains. In a session it has to, because
    // the length of the queue depends on what the local player sees.
    sVBlankBudget = gKatamVBlankBudget;
    *(vu16 *)(GBA_IO_BASE + REG_OFFSET_VCOUNT) = 160;
    *(vu16 *)(GBA_IO_BASE + REG_OFFSET_DISPSTAT) |= DISPSTAT_VBLANK;
    PortDmaVBlank();
    PortDispatchInterrupt(INTR_FLAG_VBLANK);
    sFrameCount++;
}

// A snapshot of EWRAM and video memory without what cannot have changed. The image keeps its full size and layout;
// the parts left out keep what they held. KATAM_LEAN=1 needs the linker's --wrap for KATAM_LEAN_WRAP
// in lean.mk. Without it every byte is copied.
#pragma once
#include "global.h"

#ifndef KATAM_LEAN
#define KATAM_LEAN 0
#endif
#ifndef KATAM_KEEP
#define KATAM_KEEP 0x20000 // for unpacked data, see katam_lean.c
#endif

#define KATAM_VRAM_BLOCK 0x400u

// Belongs to one image. All zero before the first save into it.
struct KatamLean {
    u32 magic;
    u32 heap_top; // above it the heap has never been written since the start, so it is zero
    u32 end_used; // the game got ewram_end instead of memory and may write there
    u32 level;    // new whenever a level map is written. What is copied goes by the numbers of the parts
    u32 vram[0x18000 / KATAM_VRAM_BLOCK]; // equal numbers mean an equal block of video memory. Those with maps have none:
                                          // their places hold the numbers of the parts of EWRAM (kPart in katam_lean.c)
};

typedef void KatamCopy(void *dst, const void *src, u32 bytes); // whole blocks of 32 bytes, both aligned to 4

void KatamLeanStart(void); // EWRAM has just been cleared for a new game
void KatamLeanSave(u8 *ewram, u8 *vram, struct KatamLean *head, KatamCopy *copy); // where the image has each of them
void KatamLeanLoad(const u8 *ewram, const u8 *vram, const struct KatamLean *head, KatamCopy *copy);
extern u32 gKatamLeanMissed; // not 0: this address of video memory changed unnoticed. Everything is copied since then
extern struct KatamLean gKatamLean; // the present
// The numbers of the present for the drawing, which then knows without a look what is still the same. Only below 0x0600B000.
// NULL: do look.
const u32 *KatamLeanVram(void);

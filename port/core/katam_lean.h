// A snapshot of EWRAM without what cannot have changed. The image keeps its full size and layout;
// the parts left out keep what they held. KATAM_LEAN=1 needs the linker's --wrap for KATAM_LEAN_WRAP
// in lean.mk. Without it every byte is copied.
#pragma once
#include "global.h"

#ifndef KATAM_LEAN
#define KATAM_LEAN 0
#endif

// Belongs to one image. All zero before the first save into it.
struct KatamLean {
    u32 magic;
    u32 heap_top; // above it the heap has never been written since the start, so it is zero
    u32 end_used; // the game got ewram_end instead of memory and may write there
    u32 level;    // equal numbers mean equal level maps
};

typedef void KatamCopy(void *dst, const void *src, u32 bytes); // whole blocks of 32 bytes, both aligned to 4

void KatamLeanStart(void); // EWRAM has just been cleared for a new game
void KatamLeanSave(u8 *image, struct KatamLean *head, KatamCopy *copy);
void KatamLeanLoad(const u8 *image, const struct KatamLean *head, KatamCopy *copy);
extern struct KatamLean gKatamLean; // the present

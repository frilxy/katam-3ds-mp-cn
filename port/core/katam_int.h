// Private to port/core.
#pragma once
#include "global.h"
#include "katam_core.h"

struct KatamSession { // part of the snapshot
    u32 frame;        // frames since KatamBoot() or KatamStartSession()
    u8 online : 1; // from KatamStartSession() until the next KatamBoot(), whoever leaves
    u8 over : 1; // play has ended for good, see KatamSessionOver()
    u8 menu : 1; // from KatamStartMenu() until the next KatamBoot()
    u8 menu_begun : 1; // its first page was made
    u8 room : 1; // from KatamStartRoom() until the next KatamBoot()
    u8 player_mask, local_slot;
    u8 ai_slots; // slots of people that have been given a CPU controller
};
extern struct KatamSession gKatam;
extern bool8 gKatamOriginalSearch;

void KatamGameBoot(void);     // GameInit() and the start-up screen
void KatamGameLoopOnce(void); // one turn of the game's main loop
void KatamLatchKeys(u16 keys);

// Tasks that only the local view has live here (SESSION_EDITS in the port's tools/portify.py).
#define KATAM_LOCAL_TASKS 0x03006F00u

// Game core: starting, advancing, saving and hashing one simulation. Shared by the node
// build and the console.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define KATAM_PLAYERS 4
#define KATAM_KEYS 0x3FF // A B Select Start R L U D RB LB, 1 = pressed

enum {
    KATAM_NO_VIDEO = 1,
};

// Once, after the ROM is in place and PortMemInit() has run. sram may be NULL.
void KatamBoot(const uint8_t *sram, uint32_t sram_len);

// After KatamBoot(). Starts play for up to four people without the link-cable lobby.
// player_mask: bit s = slot s is a person. The other slots are CPU from frame 0.
// colour: of the Kirby in each slot, 0..13 as the game counts them, 14..23 for ours (paints.h), or KATAM_OWN_COLOUR. NULL: all have their own.
#define KATAM_OWN_COLOUR 0xFF // the slot's own: 0 pink, 1 yellow, 2 red, 3 green
void KatamStartSession(uint8_t player_mask, uint8_t local_slot, uint32_t seed, const uint8_t colour[KATAM_PLAYERS]);

// After KatamBoot(). Begins on the page that has START GAME, as if the first of the three files had been chosen, without
// the title screen and without the page with the files. Going back there, erasing the file and the title screen after
// the ending are where play is over then, see KatamSessionOver().
void KatamStartMenu(void);

// After KatamBoot(). Only the collection room, with what these treasures (gTreasures) have unlocked, for the player in
// this slot. Leaving it is where play is over. It writes nothing but the colour, see KatamRoomColour().
#define KATAM_TREASURES 36
void KatamStartRoom(const uint8_t treasures[KATAM_TREASURES], uint8_t slot, uint8_t colour);
uint8_t KatamRoomColour(void); // the one the Kirby shows, from the first frame of the spray on; as in KatamStartSession()

// One GBA frame. Outside a session only keys[0] counts and cpu_mask is ignored.
void KatamFrame(const uint16_t keys[KATAM_PLAYERS], uint8_t cpu_mask, uint32_t flags);

// Play has ended for good: the game is at its title screen or in the file menu, after the ending for example.
// No button works there, so the host has to end the session. Part of the snapshot, so ask in confirmed frames.
uint8_t KatamSessionOver(void);

// Snapshot of everything a later frame can depend on.
uint32_t KatamStateSize(void);
void KatamStateSave(void *dst);
void KatamStateLoad(const void *src);

// Desync check, for sessions only. Equal on every console whatever its local slot, and equal in
// the node build and on the console. regions may be NULL; they name the part that differs.
#define KATAM_HASH_REGIONS 12
extern const char *const gKatamHashRegionNames[KATAM_HASH_REGIONS];
uint64_t KatamStateHash(uint32_t regions[KATAM_HASH_REGIONS]);

#ifdef __cplusplus
}
#endif

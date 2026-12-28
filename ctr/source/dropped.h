// Players who dropped out of a running online game: the CPU plays their Kirby from then on. NifPlayer.present
// stays set for the whole game, because the save is described with all the names, so everything that shows who
// is playing has to go by people_here().
#pragma once
#include "net_if.h"

uint8_t people_here(const NifLobby *l, uint8_t cpu_mask); // one bit per player who still plays
// What stands at a Kirby: the player's name, or "CPU" from the first frame that the CPU plays it. The mask is that of the
// frame on the screen, and all consoles got the same frame for it from the server, so this never changes back.
// Only for showing: a player may be called CPU, too.
const char *name_here(const NifLobby *l, uint8_t cpu_mask, int slot);

typedef struct {
    uint8_t told; // whose drop the player was told of
    uint8_t last; // and with the latest news
} Dropped;
void dropped_begin(Dropped *d); // a game begins
// Who has dropped out since the last call, and why, in at most two lines. False if nobody has.
bool dropped_news(Dropped *d, const NifLobby *l, uint8_t cpu_mask, char *out, size_t size);

// Whose small Kirby is sprayed in the lobby: that of another player, in the moment in which they pick a spray paint. The own
// one was sprayed in the collection room. What changed while the lobby was not to be seen is simply there.
#pragma once
#include "net_if.h"

typedef struct {
    NifPlayer was[APP_PLAYERS]; // at the last look
} Paints;

// For each picture of the menus. seen: it shows the lobby, in full brightness. Returns whose Kirby begins to be sprayed now,
// one bit each.
unsigned paints_look(Paints *p, const NifLobby *l, bool seen);

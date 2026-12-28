// The colours of the players in the lobby as they are shown. Who picks a spray paint is sprayed first: small Kirby and name
// keep the old colour until somebody can see that. Any other change is simply there: a save without that paint, a new player.
#pragma once
#include "net_if.h"

typedef struct {
    NifPlayer was[APP_PLAYERS]; // as last shown
} Paints;

// For each picture of the menus. seen: it shows the lobby, in full brightness. Changes the colours in l to those that are shown,
// and returns whose Kirby begins to be sprayed now, one bit each.
unsigned paints_look(Paints *p, NifLobby *l, bool seen);

#include "paints.h"
#include <string.h>

unsigned paints_look(Paints *p, NifLobby *l, bool seen) {
    unsigned sprayed = 0;
    for (int i = 0; i < APP_PLAYERS; i++) {
        NifPlayer *n = &l->player[i];
        const NifPlayer *was = &p->was[i];
        const bool same = n->present && was->present && !strcmp(n->tag, was->tag);
        if (same && n->colour_picks != was->colour_picks) {
            if (seen) sprayed |= 1u << i;
            else n->colour = was->colour, n->colour_picks = was->colour_picks;
        }
        p->was[i] = *n;
    }
    return sprayed;
}

#include "paints.h"
#include <string.h>

unsigned paints_look(Paints *p, const NifLobby *l, bool seen) {
    unsigned sprayed = 0;
    for (int i = 0; i < APP_PLAYERS; i++) {
        const NifPlayer *n = &l->player[i], *was = &p->was[i];
        const bool same = n->present && was->present && !strcmp(n->tag, was->tag);
        if (seen && same && i != l->local_slot && n->colour_picks != was->colour_picks) sprayed |= 1u << i;
        p->was[i] = *n;
    }
    return sprayed;
}

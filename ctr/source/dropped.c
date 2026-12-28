#include "dropped.h"
#include <stdio.h>

uint8_t people_here(const NifLobby *l, uint8_t cpu_mask) {
    uint8_t m = 0;
    for (int i = 0; i < APP_PLAYERS; i++)
        if (l->player[i].present && !(cpu_mask >> i & 1)) m |= (uint8_t)(1 << i);
    return m;
}

const char *name_here(const NifLobby *l, uint8_t cpu_mask, int slot) {
    return people_here(l, cpu_mask) >> slot & 1 ? l->player[slot].tag : "CPU";
}

void dropped_begin(Dropped *d) { *d = (Dropped){0}; }

bool dropped_news(Dropped *d, const NifLobby *l, uint8_t cpu_mask, char *out, size_t size) {
    const uint8_t here = people_here(l, cpu_mask);
    size_t at = 0;
    uint8_t news = 0, left = 0;
    const char *who[APP_PLAYERS];
    int n = 0;
    for (int i = 0; i < APP_PLAYERS; i++) {
        const NifPlayer *p = &l->player[i];
        if (!p->present || i == l->local_slot || (here | d->told) >> i & 1) continue;
        news |= (uint8_t)(1 << i), left += p->gone == NIF_LEFT;
        who[n++] = p->tag;
        if (at < size) at += (size_t)snprintf(out + at, size - at, "%s%s %s.", at ? "\n" : "", p->tag, p->gone == NIF_LEFT ? "left" : "dropped out");
    }
    if (!news) return false;
    d->told |= news, d->last = news;
    if (n == 3) // three lines have no room everywhere
        snprintf(out, size, "%s, %s\nand %s %s.", who[0], who[1], who[2], left == 3 ? "left" : left ? "are gone" : "dropped out");
    return true;
}

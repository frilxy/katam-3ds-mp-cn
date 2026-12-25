/* One player's connection to the server, with bursts: now and then the radio
 * stands still and everything sent meanwhile arrives together, in order.
 *
 * The "home" links follow a measurement between two homes, a computer on Wi-Fi:
 * 41 ms round trip, late packets up to 75 ms on top, nothing lost. How often
 * packets were late was not measured; one stall every 2 s is assumed. "console"
 * is a harsher guess for the weaker radio of a console. "near" is the player in
 * the same home as the server. */
#ifndef KN_TEST_LINK_H
#define KN_TEST_LINK_H
#include "toy.h"
#include <math.h>

enum { LINK_UP, LINK_DOWN };                    /* to the server, from the server */
enum { STALL_BOTH, STALL_UP, STALL_DOWN };      /* which directions stand still */

typedef struct {
    const char *name;
    double way[2], jitter, loss;                /* ms each way, +-ms, fraction per packet */
    double every, shortest, longest;            /* ms between stalls (mean), ms they last */
    int stall;
} link_profile;

typedef struct { double start[2], end[2], last[2]; int begun; } link_state;    /* microseconds */

static const link_profile link_profiles[] = {
    { "home-near",         {  1,  1 }, 1, 0,     2000, 15,  75, STALL_BOTH },
    { "home-far",          { 20, 20 }, 3, 0,     2000, 15,  75, STALL_BOTH },
    { "home-far-up",       { 30, 10 }, 3, 0,     2000, 15,  75, STALL_UP },
    { "home-far-down",     { 10, 30 }, 3, 0,     2000, 15,  75, STALL_DOWN },
    { "console-near",      {  2,  2 }, 3, 0.005, 1000, 20, 150, STALL_BOTH },
    { "console-far",       { 21, 21 }, 5, 0.005, 1000, 20, 150, STALL_BOTH },
    { "console-far-up",    { 31, 11 }, 5, 0.005, 1000, 20, 150, STALL_UP },
    { "console-far-down",  { 11, 31 }, 5, 0.005, 1000, 20, 150, STALL_DOWN },
};

static inline const link_profile *link_find(const char *name)
{
    for (size_t i = 0; i < sizeof link_profiles / sizeof *link_profiles; i++)
        if (!strcmp(link_profiles[i].name, name)) return &link_profiles[i];
    return NULL;
}

static inline double link_unit(uint64_t *r) { return (double)(rnd(r) >> 11) / 9007199254740992.0; }

static inline void link_next_stall(link_state *l, const link_profile *p, int d, double after, uint64_t *r)
{
    l->start[d] = after - log(1 - link_unit(r)) * p->every * 1000;
    l->end[d] = l->start[d] + (p->shortest + link_unit(r) * (p->longest - p->shortest)) * 1000;
}

/* When a packet sent now arrives, or -1 if it is lost. */
static inline double link_arrival(link_state *l, const link_profile *p, int dir, double now, uint64_t *r)
{
    int d = p->stall == STALL_BOTH ? 0 : dir;   /* both directions share one radio */
    if (!l->begun) {
        l->begun = 1;
        link_next_stall(l, p, 0, now, r);
        link_next_stall(l, p, 1, now, r);
    }
    while (now >= l->end[d]) link_next_stall(l, p, d, l->end[d], r);
    if (link_unit(r) < p->loss) return -1;
    double at = now + (p->way[dir] + (link_unit(r) - 0.5) * p->jitter) * 1000;
    int stalls = p->stall == STALL_BOTH || p->stall == (dir == LINK_UP ? STALL_UP : STALL_DOWN);
    if (stalls && now >= l->start[d] && at < l->end[d] + p->way[dir] * 1000) at = l->end[d] + p->way[dir] * 1000;
    if (at < l->last[dir] + 50) at = l->last[dir] + 50;
    return l->last[dir] = at;
}
#endif

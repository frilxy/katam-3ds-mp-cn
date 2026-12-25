// ZL + ZR + START + SELECT: switches the bottom screen without the game noticing.
//
// The GBA has START and SELECT, so they are taken out of the game's buttons from
// the moment ZL and ZR are both down, and stay out until they are let go. This
// looks only at the current sample: normal play is not delayed by it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t hidden; // of start | select
    bool all;
} Combo;

// Returns the buttons the game may see. *fired is true once per press of all four.
static inline uint32_t combo_step(Combo *c, uint32_t held, uint32_t zl_zr, uint32_t start_select, bool *fired) {
    bool shift = (held & zl_zr) == zl_zr;
    if (shift) c->hidden |= held & start_select;
    c->hidden &= held;
    bool all = shift && (held & start_select) == start_select;
    *fired = all && !c->all;
    c->all = all;
    return held & ~c->hidden;
}

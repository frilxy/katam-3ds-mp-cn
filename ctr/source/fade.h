// A quarter of a second to or from black. Only a picture: nothing waits for it
// except the menu, and the game never knows.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FADE_MS 250

typedef struct {
    bool started, out;
    uint64_t since;
    float last; // the last answer
} Fade;

static inline void fade_begin(Fade *f, bool out) { *f = (Fade){.out = out, .last = out ? 0 : 1}; }

// To black from wherever `in` has got to, so that nothing gets brighter first.
static inline void fade_out_from(Fade *f, const Fade *in) {
    *f = (Fade){.out = true, .last = in->last};
}

// How black the picture is, 0 to 1. The clock starts with the first call, so that
// slow work before it (loading a save) does not eat the fade.
static inline float fade_shade(Fade *f, uint64_t now_ms) {
    if (!f->started) f->started = true, f->since = now_ms - (f->out ? (uint64_t)(f->last * FADE_MS) : 0);
    uint64_t t = now_ms - f->since;
    float done = t >= FADE_MS ? 1.0f : (float)t / FADE_MS;
    return f->last = f->out ? done : 1.0f - done;
}

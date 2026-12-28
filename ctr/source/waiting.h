// When an online game stands still: what the players are told, without flicker during short stutters.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { WAITING_NO = -1, WAITING_OWN = -2 }; // WAITING_OWN: this console's own connection is gone. Else the slot everyone waits for
typedef struct {
    bool begun, on;
    int8_t said, next;                  // what the notice says; what it would say now
    uint32_t frame, run;                // the last frame; frames since the last gap
    uint64_t moved_ms, next_ms;         // when the game last moved; since when `next` is the same
} Waiting;

// For each refresh in play. waits_for: slot whose buttons are the oldest, -1 = nobody. silent_ms: since the server or the
// hosting console was last heard. Returns what to say.
int waiting_step(Waiting *w, uint64_t now_ms, uint32_t frame, int waits_for, int silent_ms);

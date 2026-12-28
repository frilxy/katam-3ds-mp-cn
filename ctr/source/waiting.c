#include "waiting.h"

enum {
    STANDS_MS = 1000, // this long without a new frame, then the notice comes
    GAP_MS = 200,     // a shorter wait does not count as standing still again
    GOES_ON = 20,     // the notice goes after this many frames without such a gap
    SILENT_MS = 1000, // packets come many times a second, so the own connection is gone
    CHANGE_MS = 500,  // the notice does not change its mind faster than this
};

int waiting_step(Waiting *w, uint64_t now_ms, uint32_t frame, int waits_for, int silent_ms) {
    if (!w->begun) *w = (Waiting){.begun = true, .said = WAITING_NO, .next = WAITING_NO, .frame = frame, .moved_ms = now_ms, .next_ms = now_ms};
    const int8_t next = silent_ms >= SILENT_MS ? WAITING_OWN : waits_for >= 0 ? (int8_t)waits_for : WAITING_NO;
    if (next != w->next) w->next = next, w->next_ms = now_ms;
    const uint64_t still = now_ms - w->moved_ms;
    if (frame != w->frame) {
        w->run = still > GAP_MS ? 1 : w->run + (frame - w->frame);
        w->frame = frame, w->moved_ms = now_ms;
        if (w->on && w->run >= GOES_ON) w->on = false;
    } else if (!w->on && still >= STANDS_MS && next != WAITING_NO) {
        w->on = true, w->run = 0, w->said = next;
    }
    if (w->on && still > GAP_MS && next != WAITING_NO && now_ms - w->next_ms >= CHANGE_MS) w->said = next;
    return w->on ? w->said : WAITING_NO;
}

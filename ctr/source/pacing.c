#include "pacing.h"
#include <string.h>

// PACE_VBLANK_TICKS / PACE_ARM_HZ seconds of credit against 280896 / 2^24
// seconds of cost, both times 2^24 * PACE_ARM_HZ and divided by 33792.
#define GAIN 2224816128ull
#define COST 2228679803ull
#define ONE 1000000

void pacer_reset(Pacer *p) {
    p->credit = COST * ONE;
    p->ppm = 0;
}

void pacer_set_speed(Pacer *p, int ppm) {
    p->ppm = ppm > PACE_MAX_FASTER ? PACE_MAX_FASTER : ppm < -PACE_MAX_SLOWER ? -PACE_MAX_SLOWER : ppm;
}

int pacer_step(Pacer *p, uint32_t vblanks) {
    if (vblanks > 16) vblanks = 16;
    p->credit += vblanks * GAIN * (uint64_t)(ONE + p->ppm);
    uint64_t n = p->credit / (COST * ONE);
    p->credit -= n * COST * ONE;
    return n > PACE_MAX_FRAMES ? PACE_MAX_FRAMES : (int)n;
}

void late_reset(LateStart *l) { memset(l, 0, sizeof *l); }

void late_record(LateStart *l, uint32_t work_us, bool missed) {
    l->work[l->count++ % LATE_HISTORY] = work_us;
    if (l->count == 2 * LATE_HISTORY) l->count = LATE_HISTORY;
    if (missed) {
        l->backoff_us = l->backoff_us >= 8000 ? 8000 : l->backoff_us + 1000;
        l->good = 0;
    } else if (++l->good >= 600) {
        l->good = 0;
        l->backoff_us = l->backoff_us >= 500 ? l->backoff_us - 500 : 0;
    }
}

uint32_t late_delay_us(const LateStart *l) {
    uint32_t worst = 0;
    if (l->count < LATE_HISTORY) return 0;
    for (int i = 0; i < LATE_HISTORY; i++)
        if (l->work[i] > worst) worst = l->work[i];
    uint64_t need = (uint64_t)worst + LATE_MARGIN_US + l->backoff_us;
    if (need >= PACE_VBLANK_US) return 0;
    uint32_t d = PACE_VBLANK_US - (uint32_t)need;
    return d > LATE_MAX_US ? LATE_MAX_US : d;
}

void leave_out_begin(LeftOut *l, uint32_t over) {
    if (l->now) l->in_row += (int)over;
    if ((uint32_t)l->in_row > l->most) l->most = (uint32_t)l->in_row;
    l->late += over && !l->now && l->why == PICTURE_FITS;
    l->replays = 0;
    l->now = false;
    l->why = PICTURE_PLAIN;
}

static PictureWhy fits(const LeftOut *l, uint32_t used_us) {
    uint32_t dearest = 0, second = 0;
    if (l->count < LEFT_OUT_HISTORY) return PICTURE_UNKNOWN;
    for (int i = 0; i < LEFT_OUT_HISTORY; i++) {
        const uint32_t us = l->cost[i];
        if (us > dearest) second = dearest, dearest = us;
        else if (us > second) second = us;
    }
    return (uint64_t)used_us + second + LEFT_OUT_MARGIN_US <= PACE_VBLANK_US ? PICTURE_FITS : PICTURE_TOO_DEAR;
}

bool leave_out(LeftOut *l, uint32_t used_us) {
    if (l->replays) l->why = fits(l, used_us);
    const bool dear = l->why == PICTURE_TOO_DEAR || l->why == PICTURE_UNKNOWN;
    l->now = dear && l->in_row < LEFT_OUT_MAX;
    l->in_row = l->now ? l->in_row + 1 : 0;
    l->all += l->now;
    l->fitted += l->why == PICTURE_FITS;
    l->forced += dear && !l->now;
    l->unknown += l->now && l->why == PICTURE_UNKNOWN;
    if ((uint32_t)l->in_row > l->most) l->most = (uint32_t)l->in_row;
    return l->now;
}

void leave_out_drew(LeftOut *l, uint32_t us) {
    l->cost[l->count++ % LEFT_OUT_HISTORY] = us;
    if (l->count == 2 * LEFT_OUT_HISTORY) l->count = LEFT_OUT_HISTORY;
}

// When to simulate, and how late in the refresh to start.
//
// Rates (both exact ratios of a console clock):
//   GBA  16777216 Hz / 280896 cycles per frame           = 59.7275 Hz
//   3DS  268111856 Hz / (24 * 451 * 414) ticks per frame = 59.8311 Hz
// The 3DS screen is 0.17% faster. Running one game frame per refresh would be
// smooth but too fast, so every refresh adds a little less than one frame of
// credit and a game frame costs one. About every 9.6 seconds one refresh has no
// credit and the previous picture stays up for one more refresh. Counting
// refreshes, not reading a clock, means wake-up jitter can never cause a
// skip or a double frame. Audio follows the same average rate (audio_ring.h).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PACE_ARM_HZ 268111856u
#define PACE_VBLANK_TICKS (24u * 451u * 414u)
#define PACE_VBLANK_US 16714
#define PACE_MAX_FRAMES 2 // most game frames in one refresh; further debt is dropped
// Limits for the netcode's correction. Up to 1700 ppm faster still means at most
// one game frame per refresh; more would need two in one refresh now and then.
// Whoever is ahead slows down instead.
#define PACE_MAX_FASTER 1700
#define PACE_MAX_SLOWER 20000

typedef struct {
    uint64_t credit;
    int ppm;
} Pacer;

void pacer_reset(Pacer *p); // the next refresh runs a frame
void pacer_set_speed(Pacer *p, int ppm); // small correction asked for by the netcode
int pacer_step(Pacer *p, uint32_t vblanks); // refreshes since the last call -> game frames to run

// Late start: sleep after the refresh so that input is read just before it is
// needed. The delay is what is left of the refresh after the slowest recent
// frame and a margin. A missed refresh shortens it at once and the lost time
// is given back slowly.
#define LATE_HISTORY 64
#define LATE_MARGIN_US 2500 // HID sampling, display copy after the GPU, sleep jitter
#define LATE_MAX_US 12000

typedef struct {
    uint32_t work[LATE_HISTORY];
    uint32_t count, backoff_us, good;
} LateStart;

void late_reset(LateStart *l);
void late_record(LateStart *l, uint32_t work_us, bool missed);
uint32_t late_delay_us(const LateStart *l); // 0 until the history is full

// For a console that cannot always draw in the same refresh as a rollback: if the picture does not fit any more, the frame
// after the rollback is simulated and heard as always, but its picture is left out and the one before stays. What the player
// pressed is then seen one refresh (16.7 ms) later for each picture left out in a row, so for LEFT_OUT_MAX refreshes at most.
// The next one is drawn whatever it costs; it may miss its refresh. A frame without its picture that still took longer than a
// refresh counts with all the refreshes that it took.
// Whether it fits: what the refresh has used so far, plus the second dearest of the last pictures, plus a margin. Until enough
// pictures were measured nothing is known, and every picture after a rollback is left out. A picture that turns out too dear
// misses a refresh, which is what leaving it out would have cost. A single one, as at a door, says nothing about the next;
// two do. The history is short because only drawn pictures are in it: with a rollback in every refresh that is one in three.
#define LEFT_OUT_MAX 2
#define LEFT_OUT_HISTORY 16
#define LEFT_OUT_MARGIN_US 1000
typedef enum { PICTURE_PLAIN, PICTURE_FITS, PICTURE_TOO_DEAR, PICTURE_UNKNOWN } PictureWhy; // no rollback; one, and it fits; it does not; too few measured
typedef struct {
    int replays; // in this refresh, before the frame to be drawn
    int in_row;  // refreshes without a new picture since the last one drawn
    bool now;    // the picture of this refresh is left out
    PictureWhy why;
    uint32_t cost[LEFT_OUT_HISTORY], count; // of the last pictures, us
    uint32_t all, most; // so far, for the log: how many were left out, and the most refreshes in a row
    uint32_t unknown; // of all: because too few were measured
    uint32_t fitted, forced, late; // drawn after a rollback because they fit, or after LEFT_OUT_MAX; late: fitted, but missed the refresh
} LeftOut;

void leave_out_begin(LeftOut *l, uint32_t over); // for each refresh that runs frames; over: refreshes the one before took too long
// For the frame to be drawn, right before it: true = without its picture. used_us: since the refresh began.
bool leave_out(LeftOut *l, uint32_t used_us);
void leave_out_drew(LeftOut *l, uint32_t us); // what it took from there to the end, graphics chip included

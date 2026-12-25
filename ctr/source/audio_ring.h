// Sound between the game thread (writer) and the ndsp thread (reader).
//
// One writer, one reader, no locks: neither side ever waits.
//  - Too little: the reader fades to silence and waits for the target level.
//  - Too much: the reader skips ahead to the target, so delay stays bounded.
//  - Drift: the reader is told to play up to 0.5% faster or slower to hold the
//    target. That is below what is heard as a pitch change, and it also absorbs
//    the refresh the pacer skips every 9.6 s. When the netcode changes the speed
//    of the game, the sound follows by the same amount on top.
// The level swings by one game frame between writes, so the target is an average.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_RING_LEN 8192u // stereo samples, power of two
#define AUDIO_MAX_PPM 5000

typedef struct {
    int16_t buf[AUDIO_RING_LEN][2];
    uint32_t w, r; // free running; atomic
    uint32_t target, high; // in samples
    int32_t speed; // ppm, atomic
    // reader only
    bool priming;
    int16_t last[2];
    int32_t avg; // smoothed level, 1/256 samples
    // counters, for display
    uint32_t underruns, skips, overflows;
} AudioRing;

// rate in Hz; the game writes about rate / 59.73 samples per frame.
void audio_ring_init(AudioRing *a, uint32_t rate); // neither thread may be using it
size_t audio_ring_write(AudioRing *a, const int16_t *stereo, size_t n); // returns how many fitted
void audio_ring_read(AudioRing *a, int16_t *stereo, size_t n); // always fills n
int audio_ring_ppm(const AudioRing *a); // reader: playback rate correction
void audio_ring_speed(AudioRing *a, int ppm); // writer: the game now runs this much faster
uint32_t audio_ring_level(const AudioRing *a);

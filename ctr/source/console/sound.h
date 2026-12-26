// Sound through ndsp. The game thread only writes to a ring and never waits;
// the ndsp thread refills three 5 ms buffers from it (audio_ring.h).
#pragma once
#include "../audio_ring.h"
#include <3ds.h>

const char *sound_init(void); // NULL, or a readable notice: the program runs on in silence
void sound_exit(void);
void sound_start(uint32_t rate);
void sound_stop(void);
bool sound_on(void);      // sound_init() worked
void sound_hush(bool on); // before HOME and sleep: everything goes quiet within 20 ms instead of being cut off. Afterwards it comes back softly
void sound_write(const int16_t *stereo, size_t n);
void sound_set_speed(int ppm); // the game now runs this much faster

typedef struct {
    bool on;
    uint32_t level; // samples waiting
    float level_ms;
    int ppm;
    uint32_t gaps;             // nothing to play
    uint32_t dry;              // the ndsp thread came too late: every buffer had been played
    uint32_t skips, overflows; // sound thrown away: by the reader to catch up, by the writer for lack of room
} SoundStats;
SoundStats sound_stats(void);

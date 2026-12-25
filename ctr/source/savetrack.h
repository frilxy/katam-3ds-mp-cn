// Decides when cartridge save memory should go to the SD card.
//
// The game writes its save memory over several frames, and online those frames
// may still be predictions. So: take a copy when the memory changes, wait until
// it has been still for half a second and the frame it was copied on is
// confirmed, and only then offer that copy for writing.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SAVETRACK_EVERY 16  // compare on every 16th frame
#define SAVETRACK_SETTLE 30 // frames; more than the longest rollback
#define SAVETRACK_RETRY 300 // frames until a failed write is tried again

typedef struct {
    uint8_t *saved, *copy; // size bytes each, owned by the caller
    size_t size;
    uint32_t copy_frame, next_check;
    bool pending, lost; // lost: the last write failed, so the card does not hold `saved`
} SaveTrack;

void savetrack_init(SaveTrack *t, uint8_t *saved, uint8_t *copy, size_t size, const uint8_t *current);
// frame: frames run so far. confirmed: how many of them are final (offline: the same).
// True: write t->copy, then call savetrack_written() if the write was accepted.
bool savetrack_poll(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current);
void savetrack_written(SaveTrack *t);
// After a rollback to this frame: a copy made later may show something that never happened.
void savetrack_rolled_back(SaveTrack *t, uint32_t frame);
void savetrack_failed(SaveTrack *t, uint32_t frame); // that write came to nothing: offer the save again later
// When leaving: anything that is confirmed and unwritten, without the wait.
bool savetrack_finish(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current);

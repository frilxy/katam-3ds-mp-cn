// Decides when cartridge save memory should go to the SD card.
//
// The game writes its save memory over several frames, and online those frames
// may still be predictions. So: take a copy in the frame in which the memory changes,
// wait until it has been still for half a second and the frame it was copied on is
// confirmed, and only then offer that copy for writing.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Since which frame has the game been over? Every console must leave after the same one, however often it rolls back.
typedef struct {
    uint32_t run;  // frames run in a row, up to the last one, after which it was over
    uint32_t from; // after so many frames it was over for the first time; 0 = it is not
    bool all;      // ... after every frame since the last rollback
} OverTrack;
void over_rolled_back(OverTrack *t);          // the state was put back; the frames from there run again
void over_ran(OverTrack *t, bool over);       // a frame ran, for the first time or again
void over_look(OverTrack *t, uint32_t frame); // frames run so far. Sets from

#define SAVETRACK_SETTLE 30 // frames; more than the longest rollback
#define SAVETRACK_RETRY 300 // frames until a failed write is tried again

// Online: what the memory was after each frame that can still turn out to be a guess, and after the last one that
// cannot. So a save is known the moment its frame is confirmed, even if the memory has changed again since.
#define SAVEPAST_COUNT 16 // more than the frames that can be unconfirmed

typedef struct {
    struct {
        uint8_t *mem;
        uint32_t frame, version; // it was this from so many frames on
    } was[SAVEPAST_COUNT];       // [0]: after the last confirmed frame
    int count, dated;            // from [dated] on, frame counts from the last load or look
    uint32_t ran, confirmed;     // ran: frames since then
} SavePast;

typedef struct {
    // size bytes each, owned by the caller. saved: contents that were confirmed and are on the card, unless `lost`.
    uint8_t *saved, *copy;
    size_t size;
    uint32_t copy_frame, saved_frame, retry_at, version;
    bool pending, look; // look: compare even if the version is the same
    bool lost;          // the card does not hold `saved`
    bool stopped;       // savetrack_stop() was called
    bool online;        // savetrack_online() was called: only what `past` knows to be confirmed counts
    SavePast past;
} SaveTrack;

void savetrack_init(SaveTrack *t, uint8_t *saved, uint8_t *copy, size_t size, const uint8_t *current);
// For an online game, right after savetrack_init(). mem: SAVEPAST_COUNT * size bytes, owned by the caller. After this,
// savetrack_poll() and _finish() go by the past and not by the arguments, and need no savetrack_rolled_back().
void savetrack_online(SaveTrack *t, uint8_t *mem, uint32_t version, const uint8_t *current);
void savetrack_ran(SaveTrack *t, uint32_t version, const uint8_t *current); // after every frame, also a repeated one
void savetrack_loaded(SaveTrack *t, uint32_t version);                 // the state was put back
void savetrack_look(SaveTrack *t, uint32_t frame, uint32_t confirmed); // then: frames run so far, and how many are final
// frame: frames run so far. confirmed: how many of them are final (offline: the same).
// version: differs from the last call's if the memory may have changed.
// True: write t->copy, then call savetrack_written() if the write was accepted.
bool savetrack_poll(SaveTrack *t, uint32_t frame, uint32_t confirmed, uint32_t version, const uint8_t *current);
void savetrack_written(SaveTrack *t);
// After a rollback to this frame: a copy made later may show something that never happened.
void savetrack_rolled_back(SaveTrack *t, uint32_t frame);
void savetrack_failed(SaveTrack *t, uint32_t frame); // that write came to nothing: offer the save again later
// From now on nothing is offered any more, also not when leaving: what is on the card stays as it is.
void savetrack_stop(SaveTrack *t);
// When leaving: the newest contents that are confirmed and not on the card, without the wait. True: write t->copy,
// which is from t->copy_frame.
bool savetrack_finish(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current);

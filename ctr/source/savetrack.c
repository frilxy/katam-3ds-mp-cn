#include "savetrack.h"
#include <string.h>

void savetrack_init(SaveTrack *t, uint8_t *saved, uint8_t *copy, size_t size, const uint8_t *current) {
    *t = (SaveTrack){.saved = saved, .copy = copy, .size = size};
    memcpy(saved, current, size);
    memcpy(copy, current, size);
}

static void compare(SaveTrack *t, uint32_t frame, const uint8_t *current) {
    if (!t->lost && memcmp(current, t->saved, t->size) == 0) {
        t->pending = false;
    } else if (!t->pending || memcmp(current, t->copy, t->size) != 0) {
        memcpy(t->copy, current, t->size);
        t->copy_frame = frame;
        t->pending = true;
    }
}

bool savetrack_poll(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current) {
    if ((int32_t)(frame - t->next_check) < 0) return false;
    t->next_check = frame + SAVETRACK_EVERY;
    compare(t, frame, current);
    return t->pending && frame - t->copy_frame >= SAVETRACK_SETTLE && (int32_t)(confirmed - t->copy_frame) >= 0;
}

void savetrack_written(SaveTrack *t) {
    memcpy(t->saved, t->copy, t->size);
    t->pending = t->lost = false;
}

void savetrack_rolled_back(SaveTrack *t, uint32_t frame) {
    if (!t->pending || frame >= t->copy_frame) return;
    t->pending = false;
    t->next_check = frame; // look again at once
}

void savetrack_failed(SaveTrack *t, uint32_t frame) {
    t->lost = true;
    t->next_check = frame + SAVETRACK_RETRY;
}

bool savetrack_finish(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current) {
    if (confirmed == frame) compare(t, frame, current);
    // The copy may hold a prediction that was corrected since. Then it differs from now.
    return t->pending && (int32_t)(confirmed - t->copy_frame) >= 0 && memcmp(current, t->copy, t->size) == 0;
}

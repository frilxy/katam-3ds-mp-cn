#include "savetrack.h"
#include <string.h>

void savetrack_init(SaveTrack *t, uint8_t *saved, uint8_t *copy, size_t size, const uint8_t *current) {
    *t = (SaveTrack){.saved = saved, .copy = copy, .size = size, .look = true};
    memcpy(saved, current, size);
    memcpy(copy, current, size);
}

static bool confirmed_copy(const SaveTrack *t, uint32_t confirmed) {
    return t->pending && (int32_t)(confirmed - t->copy_frame) >= 0;
}

static bool settled(const SaveTrack *t, uint32_t frame) { return frame - t->copy_frame >= SAVETRACK_SETTLE; }

static void compare(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current) {
    if (!t->lost && memcmp(current, t->saved, t->size) == 0) {
        t->pending = false;
    } else if (!t->pending || memcmp(current, t->copy, t->size) != 0) {
        if (confirmed_copy(t, confirmed) && settled(t, frame)) { // still waits for the card; the new one may be a guess
            memcpy(t->saved, t->copy, t->size);
            t->saved_frame = t->copy_frame;
            t->lost = true;
        }
        memcpy(t->copy, current, t->size);
        t->copy_frame = frame;
        t->pending = true;
    }
}

bool savetrack_poll(SaveTrack *t, uint32_t frame, uint32_t confirmed, uint32_t version, const uint8_t *current) {
    if (t->look || version != t->version) compare(t, frame, confirmed, current);
    t->look = false;
    t->version = version;
    return (int32_t)(frame - t->retry_at) >= 0 && settled(t, frame) && confirmed_copy(t, confirmed);
}

void savetrack_written(SaveTrack *t) {
    memcpy(t->saved, t->copy, t->size);
    t->saved_frame = t->copy_frame;
    t->pending = t->lost = false;
}

void savetrack_rolled_back(SaveTrack *t, uint32_t frame) {
    if (!t->pending || frame >= t->copy_frame) return;
    t->pending = false;
    t->look = true;
}

void savetrack_failed(SaveTrack *t, uint32_t frame) {
    t->lost = t->look = true;
    t->retry_at = frame + SAVETRACK_RETRY;
}

bool savetrack_finish(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current) {
    if (confirmed == frame) compare(t, frame, confirmed, current);
    // The copy may hold a prediction that was corrected since. Then it differs from now.
    if (confirmed_copy(t, confirmed) && memcmp(current, t->copy, t->size) == 0) return true;
    if (!t->lost) return false;
    memcpy(t->copy, t->saved, t->size); // older, but it did happen
    t->copy_frame = t->saved_frame;
    return true;
}

void over_rolled_back(OverTrack *t) { t->run = 0, t->all = true; }

void over_ran(OverTrack *t, bool over) {
    t->run = over ? t->run + 1 : 0;
    t->all &= over;
}

void over_look(OverTrack *t, uint32_t frame) {
    uint32_t first = frame - t->run + 1;
    if (!t->run) t->from = 0;
    // If all repeated frames are over, the end may lie before them, where nothing has changed.
    else if (!t->from || !t->all || first < t->from) t->from = first;
    t->all = t->run > 0;
}

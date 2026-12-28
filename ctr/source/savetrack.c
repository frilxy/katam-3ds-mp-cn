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

// --- Online: the past ---

static void remember(SaveTrack *t, uint32_t version, const uint8_t *current) {
    SavePast *p = &t->past;
    if (p->count == SAVEPAST_COUNT) p->count--; // cannot happen while the rollback is limited
    memcpy(p->was[p->count].mem, current, t->size);
    p->was[p->count].version = version;
    p->was[p->count++].frame = p->ran;
}

void savetrack_online(SaveTrack *t, uint8_t *mem, uint32_t version, const uint8_t *current) {
    t->online = true;
    for (int i = 0; i < SAVEPAST_COUNT; i++) t->past.was[i].mem = mem + (size_t)i * t->size;
    remember(t, version, current);
    t->past.dated = 1;
}

void savetrack_ran(SaveTrack *t, uint32_t version, const uint8_t *current) {
    if (!t->online) return;
    t->past.ran++;
    if (t->past.was[t->past.count - 1].version != version) remember(t, version, current);
}

// The state may be from shortly before the last confirmed change. That one is kept, and happens again.
void savetrack_loaded(SaveTrack *t, uint32_t version) {
    SavePast *p = &t->past;
    if (!t->online) return;
    while (p->count > 1 && p->was[p->count - 1].version != version) p->count--;
    p->ran = 0;
    if (p->dated > p->count) p->dated = p->count;
}

void savetrack_look(SaveTrack *t, uint32_t frame, uint32_t confirmed) {
    SavePast *p = &t->past;
    if (!t->online) return;
    // Neither number ever goes back in a game, so these say nothing: the session is gone. The past stays as it was.
    if ((int32_t)(confirmed - p->confirmed) < 0 || frame < p->ran) return;
    for (; p->dated < p->count; p->dated++) p->was[p->dated].frame += frame - p->ran;
    p->ran = 0;
    p->confirmed = confirmed;
    int old = 0;
    while (old + 1 < p->count && (int32_t)(confirmed - p->was[old + 1].frame) >= 0) old++;
    for (; old; old--) { // forget the first; its memory is used again
        uint8_t *mem = p->was[0].mem;
        memmove(&p->was[0], &p->was[1], (SAVEPAST_COUNT - 1) * sizeof p->was[0]);
        p->was[SAVEPAST_COUNT - 1].mem = mem;
        p->count--, p->dated--;
    }
}

// --- Both ---

bool savetrack_poll(SaveTrack *t, uint32_t frame, uint32_t confirmed, uint32_t version, const uint8_t *current) {
    if (t->online) { // it all follows the confirmed frames, as if there were no others
        frame = confirmed = t->past.confirmed, version = t->past.was[0].version, current = t->past.was[0].mem;
    }
    if (t->look || version != t->version) compare(t, frame, confirmed, current);
    t->look = false;
    t->version = version;
    return !t->stopped && (int32_t)(frame - t->retry_at) >= 0 && settled(t, frame) && confirmed_copy(t, confirmed);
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

void savetrack_stop(SaveTrack *t) { t->stopped = true; }

bool savetrack_finish(SaveTrack *t, uint32_t frame, uint32_t confirmed, const uint8_t *current) {
    if (t->stopped) return false;
    if (t->online) frame = confirmed = t->past.confirmed, current = t->past.was[0].mem;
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

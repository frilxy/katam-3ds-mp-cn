#include "audio_ring.h"
#include <string.h>

static uint32_t get(const uint32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void put(uint32_t *p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

void audio_ring_init(AudioRing *a, uint32_t rate) {
    memset(a, 0, sizeof *a);
    uint32_t frame = rate / 60 + 1;
    a->target = frame * 9 / 4; // 7/4 leaves gaps when frame times vary by 13 ms
    a->high = frame * 5;
    if (a->high > AUDIO_RING_LEN * 3 / 4) a->high = AUDIO_RING_LEN * 3 / 4;
    a->avg = (int32_t)(a->target * 256);
    a->priming = true;
}

uint32_t audio_ring_level(const AudioRing *a) { return get(&a->w) - get(&a->r); }

size_t audio_ring_write(AudioRing *a, const int16_t *stereo, size_t n) {
    uint32_t w = a->w, room = AUDIO_RING_LEN - (w - get(&a->r));
    if (n > room) {
        n = room;
        a->overflows++;
    }
    for (size_t i = 0; i < n; i++) memcpy(a->buf[(w + i) % AUDIO_RING_LEN], stereo + i * 2, 4);
    put(&a->w, w + (uint32_t)n);
    return n;
}

void audio_ring_read(AudioRing *a, int16_t *stereo, size_t n) {
    uint32_t r = a->r, level = get(&a->w) - r;
    size_t take = 0;
    if (level > a->high) {
        r += level - a->target;
        level = a->target;
        a->avg = (int32_t)(a->target * 256);
        a->skips++;
    }
    if (a->priming && level >= a->target) {
        a->priming = false;
        a->avg = (int32_t)(a->target * 256);
    }
    if (!a->priming) {
        a->avg += ((int32_t)(level * 256) - a->avg) / 64;
        take = n < level ? n : level;
        for (size_t i = 0; i < take; i++) memcpy(stereo + i * 2, a->buf[(r + i) % AUDIO_RING_LEN], 4);
        if (take) memcpy(a->last, stereo + (take - 1) * 2, 4);
        if (take < n) {
            a->priming = true;
            a->underruns++;
        }
    }
    for (size_t i = take; i < n; i++) { // fade out from the last sample instead of clicking
        a->last[0] = (int16_t)(a->last[0] * 31 / 32);
        a->last[1] = (int16_t)(a->last[1] * 31 / 32);
        memcpy(stereo + i * 2, a->last, 4);
    }
    put(&a->r, r + (uint32_t)take);
}

void audio_ring_speed(AudioRing *a, int ppm) { __atomic_store_n(&a->speed, ppm, __ATOMIC_RELAXED); }

int audio_ring_ppm(const AudioRing *a) {
    int64_t err = (int64_t)a->avg - (int64_t)a->target * 256;
    int64_t ppm = err * AUDIO_MAX_PPM / ((int64_t)a->target * 128); // full correction at half the target off
    if (a->priming) return 0;
    ppm = ppm > AUDIO_MAX_PPM ? AUDIO_MAX_PPM : ppm < -AUDIO_MAX_PPM ? -AUDIO_MAX_PPM : ppm;
    return (int)ppm + __atomic_load_n(&a->speed, __ATOMIC_RELAXED);
}

// The sound ring with two real threads, built with the thread sanitizer.
#include "../source/audio_ring.h"
#include <pthread.h>
#include <stdio.h>

static AudioRing ring;
static int done, bad;

static void *writer(void *arg) {
    int16_t s[512 * 2];
    uint16_t v = 1;
    for (int i = 0; i < 20000; i++) {
        size_t n = (size_t)(i * 37 % 512);
        uint16_t c = v;
        for (size_t k = 0; k < n; k++, c++) s[k * 2] = (int16_t)c, s[k * 2 + 1] = (int16_t)~c;
        v = (uint16_t)(v + audio_ring_write(&ring, s, n));
    }
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
    return arg;
}

int main(void) {
    pthread_t t;
    int16_t out[160 * 2];
    audio_ring_init(&ring, 32768);
    pthread_create(&t, NULL, writer, NULL);
    while (!__atomic_load_n(&done, __ATOMIC_ACQUIRE)) {
        uint32_t gaps = ring.underruns;
        audio_ring_read(&ring, out, 160);
        if (ring.priming || gaps != ring.underruns) continue; // fading out
        for (int i = 0; i < 160; i++) { // pairs never tear, and order holds inside one read
            if (out[i * 2 + 1] != (int16_t)~out[i * 2]) bad++;
            if (i && (uint16_t)(out[i * 2] - out[i * 2 - 2]) != 1) bad++;
        }
    }
    pthread_join(t, NULL);
    printf("ring_threads: %d bad samples\n", bad);
    return bad != 0;
}

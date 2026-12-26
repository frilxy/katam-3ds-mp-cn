#include "sound.h"
#include "menu_music.h"
#include <string.h>

#define BUFS 3
#define BUF_MAX 512

static AudioRing ring;
static ndspWaveBuf bufs[BUFS];
static int16_t *mem; // DSP-visible memory
static u32 rate, chunk, next;
static int applied_ppm;
static u32 dry;
static bool ready;
static bool running; // atomic; read by the ndsp thread
static float master = 1; // volume of everything
static bool hushed;       // atomic
static LightLock lock; // held by the callback; the game thread takes it only to start and stop

static void set_rate(int ppm) {
    applied_ppm = ppm;
    ndspChnSetRate(0, (float)rate * (1.0f + (float)ppm / 1e6f));
}

// On the ndsp thread, about every 4.9 ms. libctru holds no lock while calling
// this, so queueing buffers from here is allowed.
static void refill(void *arg) {
    (void)arg;
    float to = __atomic_load_n(&hushed, __ATOMIC_ACQUIRE) ? 0 : 1;
    if (master != to) {
        master = to < master ? (master > 0.34f ? master - 0.34f : 0) : master < 0.97f ? master + 0.03f : 1;
        ndspSetMasterVol(master);
    }
    menu_music_step();
    LightLock_Lock(&lock);
    if (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
        int done = 0; // new buffers are FREE, so the start does not count
        for (int i = 0; i < BUFS; i++) done += bufs[i].status == NDSP_WBUF_DONE;
        if (done == BUFS) dry++;
        while (bufs[next].status == NDSP_WBUF_FREE || bufs[next].status == NDSP_WBUF_DONE) {
            ndspWaveBuf *b = &bufs[next];
            audio_ring_read(&ring, b->data_pcm16, chunk);
            DSP_FlushDataCache(b->data_pcm16, chunk * 4);
            ndspChnWaveBufAdd(0, b);
            next = (next + 1) % BUFS;
        }
        int ppm = audio_ring_ppm(&ring);
        if (ppm - applied_ppm > 50 || applied_ppm - ppm > 50) set_rate(ppm);
    }
    LightLock_Unlock(&lock);
}

const char *sound_init(void) {
    LightLock_Init(&lock);
    Result r = ndspInit();
    if (R_FAILED(r)) {
        if (R_SUMMARY(r) == RS_NOTFOUND)
            return "No sound: /3ds/dspfirm.cdc is missing. To make it: L + D-Pad Down + SELECT, Miscellaneous options, Dump DSP firmware.";
        return "No sound: the console's sound service did not start.";
    }
    mem = linearAlloc(BUFS * BUF_MAX * 4);
    if (!mem) {
        ndspExit();
        return "No sound: not enough memory.";
    }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspSetCallback(refill, NULL);
    ready = true;
    return NULL;
}

void sound_start(uint32_t hz) {
    if (!ready) return;
    sound_stop();
    LightLock_Lock(&lock);
    rate = hz;
    chunk = hz / 200 + 1 < BUF_MAX ? hz / 200 + 1 : BUF_MAX;
    next = 0;
    dry = 0;
    audio_ring_init(&ring, hz);
    memset(mem, 0, BUFS * BUF_MAX * 4);
    memset(bufs, 0, sizeof bufs);
    for (int i = 0; i < BUFS; i++) {
        bufs[i].data_pcm16 = mem + i * BUF_MAX * 2;
        bufs[i].nsamples = chunk;
    }
    ndspChnReset(0);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    ndspChnSetInterp(0, NDSP_INTERP_POLYPHASE);
    float mix[12] = {1.0f, 1.0f};
    ndspChnSetMix(0, mix);
    set_rate(0);
    __atomic_store_n(&running, true, __ATOMIC_RELEASE);
    LightLock_Unlock(&lock);
}

bool sound_on(void) { return ready; }

void sound_hush(bool on) {
    if (!ready) return;
    __atomic_store_n(&hushed, on, __ATOMIC_RELEASE);
    if (on) svcSleepThread(20000000);
}

void sound_stop(void) {
    if (!ready) return;
    LightLock_Lock(&lock);
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
    ndspChnWaveBufClear(0);
    LightLock_Unlock(&lock);
}

void sound_exit(void) {
    if (!ready) return;
    menu_music_stop();
    sound_stop();
    ndspSetCallback(NULL, NULL);
    ndspExit(); // ends the ndsp thread before the memory goes away
    linearFree(mem);
    menu_music_exit();
    ready = false;
}

void sound_write(const int16_t *stereo, size_t n) {
    if (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) audio_ring_write(&ring, stereo, n);
}

void sound_set_speed(int ppm) { audio_ring_speed(&ring, ppm); }

SoundStats sound_stats(void) { // counters may be one update old; for display and logs only
    if (!ready || !rate) return (SoundStats){0};
    uint32_t level = audio_ring_level(&ring);
    return (SoundStats){true, level, (float)level * 1000.0f / (float)rate, applied_ppm, ring.underruns, dry, ring.skips, ring.overflows};
}

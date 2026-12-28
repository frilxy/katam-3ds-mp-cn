#include "menu_music.h"
#include "diag.h"
#include "input.h"
#include "platform.h"
#include "sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FIRST = 1, VOICES = 4 };   // channel 0 is the game, 1 the music, then the voices of the short sounds
enum { AHEAD = 40, BLOCK = 600 }; // blocks of music that are ready: two thirds of a second. BLOCK: more than one holds
enum { LONGEST = 90 };            // blocks of a short sound
enum { SOUND_MEMORY = 320 * 1024 };  // for all short sounds; they take 298 KB

static Thread thread;
static bool quit; // atomic
static LightEvent wake;
static const uint8_t *rom;
static size_t rom_size;

static int16_t *music; // DSP-visible, like the samples of the sounds
static ndspWaveBuf music_buf[AHEAD];
static u32 gaps; // times the music ran out

// One block for all of them, taken on the main thread: linearAlloc() has no lock, and others use it meanwhile.
static int16_t *sounds;
static size_t sounds_used; // bytes
static struct { int16_t *pcm; u32 n; } sound[MENU_SOUNDS]; // made once
static int made;                                          // atomic: so many of them
static ndspWaveBuf voice[VOICES];
static int next_voice;

// The volume moves on the ndsp thread, one step every 4.9 ms.
static float gain;
static int fade; // atomic: ms to full volume, negative: to silence
static bool wanted; // atomic: by the main thread. Without it the volume only goes down, whatever the other thread is doing

static bool stopping(void) { return __atomic_load_n(&quit, __ATOMIC_ACQUIRE); }
static bool over(const ndspWaveBuf *b) { return b->status == NDSP_WBUF_FREE || b->status == NDSP_WBUF_DONE; }

static bool silent(void) {
    for (int i = 0; i < AHEAD; i++)
        if (!over(&music_buf[i])) return false;
    return true;
}

static void open_channel(int id, float volume) {
    float mix[12] = {volume, volume};
    ndspChnReset(id);
    ndspChnSetFormat(id, NDSP_FORMAT_STEREO_PCM16);
    ndspChnSetInterp(id, NDSP_INTERP_POLYPHASE);
    ndspChnSetRate(id, (float)app_audio_rate());
    ndspChnSetMix(id, mix);
}

void menu_music_step(void) {
    int ms = __atomic_load_n(&wanted, __ATOMIC_ACQUIRE) ? __atomic_load_n(&fade, __ATOMIC_ACQUIRE) : -350;
    if (!ms || (ms > 0 && gain >= 1) || (ms < 0 && gain <= 0)) return;
    gain += 4.9f / (float)ms;
    gain = gain > 1 ? 1 : gain < 0 ? 0 : gain;
    float v = gain * gain, mix[12] = {v, v};
    ndspChnSetMix(FIRST, mix);
}

// One short sound, without the silence at its end.
static bool make(MenuSound s, int16_t *scratch) {
    const int16_t *pcm;
    size_t n = 0, got;
    app_menu_sound_play(s);
    for (int i = 0; i < LONGEST && (got = app_menu_sound_block(&pcm)) != 0; i++) {
        if (stopping()) return false;
        if (got > BLOCK) got = BLOCK;
        memcpy(scratch + n * 2, pcm, got * 4);
        n += got;
    }
    while (n && abs(scratch[n * 2 - 1]) < 8 && abs(scratch[n * 2 - 2]) < 8) n--;
    if (n && sounds_used + n * 4 <= SOUND_MEMORY) {
        sound[s].pcm = sounds + sounds_used / 2;
        sounds_used += (n * 4 + 31) & ~31u;
        memcpy(sound[s].pcm, scratch, n * 4);
        DSP_FlushDataCache(sound[s].pcm, n * 4);
        sound[s].n = (u32)n;
    }
    return true;
}

static void play_on(u64 start) {
    bool begun = false;
    for (int next = 0; !stopping();) {
        ndspWaveBuf *b = &music_buf[next];
        if (!over(b)) {
            if (!begun) {
                begun = true;
                __atomic_store_n(&fade, 700, __ATOMIC_RELEASE);
                diag_event(DIAG_E_NOTE, (s32)((svcGetSystemTick() - start) / (SYSCLOCK_ARM11 / 1000)), (s32)gaps,
                           "menu music starts: ms after it could, gaps so far");
            }
            LightEvent_WaitTimeout(&wake, 50000000);
            continue;
        }
        const int16_t *pcm;
        size_t n = app_menu_sound_block(&pcm);
        if (!n) return;
        if (n > BLOCK) n = BLOCK;
        int16_t *to = music + next * BLOCK * 2;
        memcpy(to, pcm, n * 4);
        DSP_FlushDataCache(to, n * 4);
        if (begun && silent()) gaps++;
        *b = (ndspWaveBuf){.data_pcm16 = to, .nsamples = (u32)n};
        ndspChnWaveBufAdd(FIRST, b);
        next = (next + 1) % AHEAD;
    }
}

static void all_sounds(void) {
    u64 start = svcGetSystemTick();
    if (!app_menu_sound_begin(rom, rom_size)) {
        diag_event(DIAG_E_NOTE, 0, 0, "menu sound: none");
        return;
    }
    s32 ready = (s32)((svcGetSystemTick() - start) / (SYSCLOCK_ARM11 / 1000)), first = 0;
    int16_t *scratch = made < MENU_SOUNDS ? malloc(LONGEST * BLOCK * 4) : NULL;
    while (scratch && made < MENU_SOUNDS && (made == MENU_MUSIC || make((MenuSound)made, scratch))) {
        __atomic_store_n(&made, made + 1, __ATOMIC_RELEASE);
        if (made == MENU_OK + 1) first = (s32)((svcGetSystemTick() - start) / (SYSCLOCK_ARM11 / 1000));
    }
    if (scratch) {
        diag_event(DIAG_E_NOTE, ready, first, "menu sound: ms until it could begin, until cursor and OK were there");
        diag_event(DIAG_E_NOTE, (s32)((svcGetSystemTick() - start) / (SYSCLOCK_ARM11 / 1000)), (s32)sounds_used, "menu sound: ms until all were there, bytes");
    }
    free(scratch);
    while (!stopping() && !silent() && gain > 0) svcSleepThread(5000000); // the last music is still fading
    if (!stopping()) {
        ndspChnWaveBufClear(FIRST);
        __atomic_store_n(&fade, 0, __ATOMIC_RELEASE);
        gain = 0;
        memset(music_buf, 0, sizeof music_buf);
        open_channel(FIRST, 0);
        app_menu_sound_play(MENU_MUSIC);
        play_on(start);
    }
    app_menu_sound_end();
}

static void run(void *arg) {
    (void)arg;
    all_sounds();
    diag_thread_done(); // a new thread comes with each return to the menu, and the log has room for a few only
}

void menu_music_start(const uint8_t *data, size_t size) {
    __atomic_store_n(&wanted, true, __ATOMIC_RELEASE);
    if (thread || !sound_on() || !app_menu_sound_begin || !data) return;
    __atomic_store_n(&fade, -350, __ATOMIC_RELEASE); // what may still play, until the new music is ready
    if (!music) {
        music = linearAlloc(AHEAD * BLOCK * 4);
        sounds = linearAlloc(SOUND_MEMORY);
        if (!music || !sounds) {
            linearFree(music), linearFree(sounds);
            music = sounds = NULL;
            return;
        }
        for (int i = 0; i < VOICES; i++) open_channel(FIRST + 1 + i, 1);
    }
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    rom = data, rom_size = size;
    __atomic_store_n(&quit, false, __ATOMIC_RELEASE);
    LightEvent_Init(&wake, RESET_ONESHOT);
    if (platform_is_new3ds()) thread = threadCreate(run, NULL, 0x4000, prio - 1, 2, false); // before the SD card's thread, which can wait
    if (!thread) thread = threadCreate(run, NULL, 0x4000, prio + 1, -2, false);
}

void menu_music_fade(void) { __atomic_store_n(&wanted, false, __ATOMIC_RELEASE); }

void menu_music_stop(void) {
    if (!thread) return;
    __atomic_store_n(&quit, true, __ATOMIC_RELEASE);
    LightEvent_Signal(&wake);
    threadJoin(thread, U64_MAX);
    threadFree(thread);
    thread = NULL;
    menu_music_fade();
}

void menu_sound_play(MenuSound s) {
#ifdef AUTOTEST
    static const char *const name[MENU_SOUNDS] = {"music", "cursor", "ok", "back", "error", "join", "start", "spray"};
    char line[40];
    snprintf(line, sizeof line, "sound: %s%s", name[s], (int)s < made && sound[s].n ? "" : ", not there yet");
    autotest_note(line);
#endif
    if ((int)s <= MENU_MUSIC || (int)s >= __atomic_load_n(&made, __ATOMIC_ACQUIRE) || !sound[s].n) return;
    ndspWaveBuf *b = &voice[next_voice];
    int id = FIRST + 1 + next_voice;
    next_voice = (next_voice + 1) % VOICES;
    if (!over(b)) ndspChnWaveBufClear(id); // the oldest of four at once
    *b = (ndspWaveBuf){.data_pcm16 = sound[s].pcm, .nsamples = sound[s].n};
    ndspChnWaveBufAdd(id, b);
}

void menu_music_exit(void) { // after the DSP has stopped
    linearFree(sounds);
    linearFree(music);
}

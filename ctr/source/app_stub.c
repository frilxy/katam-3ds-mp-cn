// Stand-in game: four balls on a moving pattern, one per slot. It exercises
// every part of app.h and is deterministic, so rollback can be tried on it.
//   D-Pad moves, A plays a note, B grows, START adds one to a number kept in
//   save memory (shown as white squares, binary, along the bottom).
#include "app.h"
#include "nametag.h"
#include "stub/app_wide_stub.h"
#include <stdio.h>
#include <string.h>

#define RATE 32768u
#define SRAM_SIZE 32768u
#define SAMPLES_MAX 560

const bool app_is_stub = true;

static struct {
    uint32_t frame, rng, audio_rest, phase[APP_PLAYERS];
    int32_t x[APP_PLAYERS], y[APP_PLAYERS]; // 1/16 pixel
    uint16_t keys[APP_PLAYERS], cpu_keys[APP_PLAYERS];
    uint8_t sram[SRAM_SIZE];
    bool over;
} st;

static uint16_t fb[APP_FB_W * APP_FB_H] __attribute__((aligned(4)));
static int16_t audio[SAMPLES_MAX][2];
static size_t audio_count;

size_t app_sram_size(void) { return SRAM_SIZE; }
const uint8_t *app_sram(void) { return st.sram; }
uint32_t app_sram_version(void) { return st.sram[0]; } // the only byte that changes
bool app_session_over(void) { return st.over; }
uint32_t app_audio_rate(void) { return RATE; }
const uint16_t *app_framebuffer(void) { return fb; }

bool app_init(const AppInit *in, char *err, size_t err_size) {
    if (in->sram && in->sram_size != SRAM_SIZE) {
        snprintf(err, err_size, "This save is damaged.");
        return false;
    }
    memset(&st, 0, sizeof st);
    memset(fb, 0, sizeof fb);
    audio_count = 0;
    st.rng = in->seed | 1;
    if (in->sram) memcpy(st.sram, in->sram, SRAM_SIZE);
    for (int i = 0; i < APP_PLAYERS; i++) {
        st.x[i] = (48 + 48 * i) * 16;
        st.y[i] = 100 * 16;
    }
    return true;
}

void app_exit(void) {}

static uint32_t rnd(void) {
    st.rng ^= st.rng << 13;
    st.rng ^= st.rng >> 17;
    return st.rng ^= st.rng << 5;
}

static int radius(int i) { return st.keys[i] & 2 ? 13 : 9; }

static uint16_t bgr(int r, int g, int b) { return (uint16_t)(r >> 3 | g >> 3 << 5 | b >> 3 << 10); }

static void draw(void) {
    for (int y = 0; y < APP_FB_H; y++)
        for (int x = 0; x < APP_FB_W; x++) {
            int c = ((x + (int)(st.frame % 32)) >> 4 ^ y >> 4) & 1 ? 56 : 32;
            bool edge = x == 0 || y == 0 || x == APP_FB_W - 1 || y == APP_FB_H - 1; // shows any cropping
            fb[y * APP_FB_W + x] = edge ? 0x7FFF : bgr(c, c + y / 4, c + 40);
        }
    for (int i = APP_PLAYERS - 1; i >= 0; i--) {
        int cx = st.x[i] / 16, cy = st.y[i] / 16, r = radius(i);
        const uint8_t *c = name_colour(i, 0xFF);
        for (int y = -r; y <= r; y++)
            for (int x = -r; x <= r; x++) {
                int px = cx + x, py = cy + y;
                if (x * x + y * y > r * r || px < 0 || py < 0 || px >= APP_FB_W || py >= APP_FB_H) continue;
                fb[py * APP_FB_W + px] = x * x + y * y > (r - 2) * (r - 2) ? 0 : bgr(c[0], c[1], c[2]);
            }
    }
    for (int bit = 0; bit < 8; bit++)
        for (int y = 148; y < 154; y++)
            for (int x = 0; x < 6; x++) fb[y * APP_FB_W + 170 + bit * 8 + x] = st.sram[0] >> (7 - bit) & 1 ? 0x7FFF : 0;
}

static void sound(bool mute) {
    static const uint32_t hz[APP_PLAYERS] = {523, 659, 784, 988};
    st.audio_rest += 548 * 16 + 10; // 2^15 Hz * 280896 / 2^24 = 548.625 samples per frame, in 1/16
    size_t n = st.audio_rest / 16;
    st.audio_rest %= 16;
    for (size_t s = 0; s < n; s++) {
        int v = 0;
        for (int i = 0; i < APP_PLAYERS; i++) {
            if (!(st.keys[i] & 1)) continue;
            st.phase[i] += hz[i] * 65536 / RATE;
            int p = (int)(st.phase[i] & 0xFFFF) - 32768;
            v += (p < 0 ? -p : p) / 8 - 2048; // triangle
        }
        audio[s][0] = audio[s][1] = (int16_t)v;
    }
    audio_count = mute ? 0 : n;
}

void app_run_frame(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags) {
    for (int i = 0; i < APP_PLAYERS; i++) {
        uint16_t k = keys[i] & APP_KEYS_MASK;
        if (cpu_mask >> i & 1) {
            if (st.frame % 32 == (uint32_t)i * 8) st.cpu_keys[i] = (uint16_t)(rnd() >> 8 & 0xF2); // no notes
            k = st.cpu_keys[i];
        }
        if (k & ~st.keys[i] & 8) st.sram[0]++;
        if ((k & 0x303) == 0x303) st.over = true; // L+R+A+B
        st.keys[i] = k;
        st.x[i] += ((k >> 4 & 1) - (k >> 5 & 1)) * 24;
        st.y[i] += ((k >> 7 & 1) - (k >> 6 & 1)) * 24;
        st.x[i] = st.x[i] < 0 ? 0 : st.x[i] > 239 * 16 ? 239 * 16 : st.x[i];
        st.y[i] = st.y[i] < 0 ? 0 : st.y[i] > 159 * 16 ? 159 * 16 : st.y[i];
    }
    st.frame++;
    sound(flags & APP_NO_AUDIO);
    if (!(flags & APP_NO_VIDEO)) draw(), app_wide_stub_draw();
}

size_t app_audio(const int16_t **stereo) {
    *stereo = audio[0];
    return audio_count;
}

bool app_player_pos(int slot, AppPlayerPos *out) {
    if (slot < 0 || slot >= APP_PLAYERS) return false;
    *out = (AppPlayerPos){(int16_t)(st.x[slot] / 16), (int16_t)(st.y[slot] / 16 - radius(slot)), true};
    return true;
}

int app_help(uint16_t palette[16]) { (void)palette; return -1; }

size_t app_state_size(void) { return sizeof st; }
void app_state_save(void *dst) { memcpy(dst, &st, sizeof st); }
void app_state_save_again(void *dst) { app_state_save(dst); }
void app_state_load(const void *src) { memcpy(&st, src, sizeof st); }

uint64_t app_state_hash(void) { // FNV-1a
    const uint8_t *p = (const uint8_t *)&st;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < sizeof st; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

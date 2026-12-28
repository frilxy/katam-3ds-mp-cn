#include "transfer_test.h"
#include "../speedtest.h"
#include "old3ds.h"
#include "picture_gx.h"
#include "video.h"
#include <stdlib.h>
#include <string.h>

#define TICKS_PER_US (SYSCLOCK_ARM11 / 1e6)
#define RUNS 20
#define FRAMES 12   // for each amount of work
#define LEAST 4.0   // ms of work; slowed down to an Old 3DS the processor needs much of the rest
#define MOST 16.4
#define HALVINGS 5  // steps of 0.39 ms
#define LONGEST_MS 10000 // for all of it; then what is known so far has to do
#define STUCK_MS 5000 // for one step, which takes a second at most
#define OLD_TEXEL 0x5A2C // in the texture before the chip writes
#define SPOT 8      // pixels in the middle that change. All else stays black: no flashing
extern u32 __ctru_linear_heap, __ctru_linear_heap_size;

static u16 *plain;  // as the painters make it today, the longest lines
static u16 *ready;  // for the chip
static C3D_Tex wide_tex, classic_tex;
static bool made;
static double low, high, reach[2];
static float chip[2];
static int kind, halving;
static u64 started;

static u32 seed = 1;
static u32 rnd(void) { return seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; }
static u16 turned(u32 c) { return (u16)((c & 0x1F) << 11 | (c & 0x3E0) << 1 | (c & 0x7C00) >> 9); }
static double us(u64 ticks) { return (double)ticks / TICKS_PER_US; }
static u64 since(u64 t) { return svcGetSystemTick() - t; }
static void flush_heap(void) { GSPGPU_FlushDataCache((void *)__ctru_linear_heap, __ctru_linear_heap_size); } // as C3D_FrameEnd(0)

static void drop(void) {
    if (wide_tex.data) C3D_TexDelete(&wide_tex);
    if (classic_tex.data) C3D_TexDelete(&classic_tex);
    memset(&wide_tex, 0, sizeof wide_tex), memset(&classic_tex, 0, sizeof classic_tex);
    free(plain), linearFree(ready);
    plain = ready = NULL;
    made = false;
}

static bool make(void) {
    plain = malloc(GX_WIDE_BYTES), ready = linearAlloc(GX_WIDE_BYTES);
    made = plain && ready && C3D_TexInit(&wide_tex, VTEX_WIDE_W, VTEX_WIDE_H, GPU_RGBA5551) &&
           C3D_TexInit(&classic_tex, VTEX_SIZE, VTEX_SIZE, GPU_RGBA5551);
    return made;
}

// How the texture is made in order(). CHIP_FRAME is how a picture is made in play: queued in a frame, and the only
// cache flush is the one of C3D_FrameEnd(). CHIP_EARLY is the control: it reads without waiting for the chip.
enum { CHIP_FRAME, CHIP_ALONE, CHIP_EARLY, CHIP_WAYS };
#define LINE_TEXELS 16 // a cache line

typedef struct { u32 wrong, lines, whole, old, first, last; } Diff; // whole: lines without a right texel; old: still what was there before

static Diff compare(const u16 *out, const u16 *want, u32 n, bool opaque) {
    Diff d = {.first = n};
    for (u32 i = 0; i < n; i += LINE_TEXELS) {
        u32 bad = 0;
        for (u32 k = i; k < i + LINE_TEXELS; k++) {
            const u16 is = out[k];
            if ((is | !opaque) == want[k]) continue;
            bad++, d.old += is == OLD_TEXEL;
            if (k < d.first) d.first = k;
            d.last = k;
        }
        d.wrong += bad, d.lines += bad != 0, d.whole += bad == LINE_TEXELS;
    }
    return d;
}

static void say_diff(const char *when, const Diff *d, u32 line) { // the place in tiles of 8x8, as they lie in the texture
    speedtest_say(false, "  %s: %lu pixels in %lu cache lines, %lu of them whole, %lu as before; tile %lu,%lu to %lu,%lu", when, d->wrong, d->lines, d->whole,
                  d->old, d->first / 64 % (line / 8), d->first / 64 / (line / 8), d->last / 64 % (line / 8), d->last / 64 / (line / 8));
}

static u64 back_after, done_after; // CHIP_EARLY: when the call was back, and when the chip was done

static void make_by_chip(int way, C3D_Tex *t, bool wide, u32 bytes, u32 all) {
    if (way == CHIP_FRAME) {
        C3D_FrameBegin(0);
        picture_gx_start(ready, t, wide);
        C3D_FrameEnd(0);
        picture_gx_wait();
    } else {
        GSPGPU_FlushDataCache(ready, bytes);
        GSPGPU_FlushDataCache(t->data, all);
        const u64 from = svcGetSystemTick();
        if (way == CHIP_EARLY) picture_gx_start(ready, t, wide);
        else picture_gx(ready, t, wide);
        back_after = since(from);
    }
}

// Every bit of the texture against the processor's, for both values of the alpha bit. What differs is looked at again:
// after the chip had more time and the cache was emptied once more, and after the same transfer a second time.
//  right after more time          the program did not wait for the chip, or read an old line of the cache
//  right after the second time    the chip read or wrote before the cache was written back
//  wrong as before                the chip orders the pixels differently
static void order(bool wide) {
    static const char *const how[] = {"in a frame", "alone", "read too early"};
    const int w = wide ? APP_WIDE_W : APP_FB_W, h = wide ? APP_WIDE_H : APP_FB_H, line = wide ? VTEX_WIDE_W : VTEX_SIZE;
    const u32 bytes = wide ? GX_WIDE_BYTES : GX_CLASSIC_BYTES, all = wide ? VTEX_WIDE_W * VTEX_WIDE_H * 2 : VTEX_SIZE * VTEX_SIZE * 2;
    C3D_Tex *t = wide ? &wide_tex : &classic_tex;
    u16 *want = malloc(all), *out = t->data;
    if (!want) { speedtest_say(true, "Picture by the chip: not enough memory"); return; }
    for (int way = 0; way < CHIP_WAYS; way++) {
        Diff d[2];
        for (int alpha = 0; alpha < 2; alpha++) {
            for (u32 i = 0; i < all / 2; i++) want[i] = 1; // opaque black, as video.c leaves it
            for (u32 i = 0; i < bytes / 2; i++) ready[i] = 1;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    u32 c = rnd() >> 8;
                    plain[y * w + x] = (u16)c;
                    ready[y * line + x] = turned(c) | alpha;
                }
            if (wide) video_tile_wide(plain, w, h, w, want);
            else video_tile(plain, want), picture_gx_edges(ready);
            for (u32 i = 0; i < all / 2; i++) out[i] = i < bytes / 2 ? OLD_TEXEL : 1; // below the picture nothing is written
            make_by_chip(way, t, wide, bytes, all);
            GSPGPU_InvalidateDataCache(out, all);
            d[alpha] = compare(out, want, all / 2, alpha);
            picture_gx_wait(); // nothing left to wait for, except for CHIP_EARLY
            if (!d[alpha].wrong || way == CHIP_EARLY) continue;
            say_diff("first look", &d[alpha], line);
            svcSleepThread(5000000);
            GSPGPU_InvalidateDataCache(out, all);
            Diff again = compare(out, want, all / 2, alpha);
            say_diff("after 5 ms more", &again, line);
            if (!again.wrong) continue;
            make_by_chip(CHIP_ALONE, t, wide, bytes, all);
            GSPGPU_InvalidateDataCache(out, all);
            again = compare(out, want, all / 2, alpha);
            say_diff("transferred again", &again, line);
        }
        const bool bad = d[0].wrong | d[1].wrong;
        // The control may well be right: then the chip was faster than the reading.
        speedtest_say(bad && way != CHIP_EARLY, "%s picture by the chip, %s: %s, %lu and %lu of %lu pixels differ", wide ? "Wide" : "Classic", how[way],
                      !bad ? "same texture" : way == CHIP_EARLY ? "as expected" : "WRONG", d[0].wrong, d[1].wrong, all / 2);
    }
    // Without looking at the texture: how long citro3d waits, and how long the chip needs.
    for (int i = 0; i < 2; i++) { // the first one is sure to leave its event behind
        const u64 from = svcGetSystemTick();
        make_by_chip(CHIP_EARLY, t, wide, bytes, all);
        picture_gx_wait();
        done_after = since(from);
    }
    speedtest_say(false, " the library was back after %.0f us, cache flush and chip took %.0f", us(back_after), us(done_after));
    free(want);
}

static void times(bool wide) {
    C3D_Tex *t = wide ? &wide_tex : &classic_tex;
    const u32 bytes = wide ? GX_WIDE_BYTES : GX_CLASSIC_BYTES;
    u64 sum[5] = {0}, worst = 0;
    for (int r = 0; r < RUNS; r++) {
        for (u32 i = 0; i < bytes / 2; i++) plain[i] = ready[i] = (u16)(i + (u32)r) | 1; // both in the cache as after painting
        flush_heap();
        u64 a = svcGetSystemTick();
        picture_gx(ready, t, wide);
        a = since(a), sum[0] += a;
        if (a > worst) worst = a;
        for (int both = 1; both >= 0; both--) { // with a flush of its own, and only the one that ends every frame, as in play
            a = svcGetSystemTick();
            if (wide) video_tile_wide(plain, APP_WIDE_W, APP_WIDE_H, APP_WIDE_W, t->data);
            else video_tile(plain, t->data);
            sum[1] += since(a);
            a = svcGetSystemTick();
            if (both) GSPGPU_FlushDataCache(t->data, bytes), sum[2] += since(a), a = svcGetSystemTick();
            flush_heap();
            sum[both ? 3 : 4] += since(a);
        }
    }
    speedtest_say(false, "%s picture to texture: chip %.0f us, worst %.0f; processor %.0f us", wide ? "Wide" : "Classic", us(sum[0]) / RUNS, us(worst),
                  us(sum[1]) / RUNS / 2);
    speedtest_say(false, " cache flush: of the texture %.0f us, then at the end of the frame %.0f; only at the end %.0f", us(sum[2]) / RUNS,
                  us(sum[3]) / RUNS, us(sum[4]) / RUNS);
}

// The colour in the middle of what the display is reading, from its registers; -1: not readable.
static int on_display(void) {
    static const u8 *known[2]; // gfxGetFramebuffer() gives them in turn
    u32 at[2], select;
    u16 h, w;
    const u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &h, &w);
    if (fb != known[0] && fb != known[1]) known[known[0] != NULL] = fb;
    if (R_FAILED(GSPGPU_ReadHWRegs(0x400468, at, 8)) || R_FAILED(GSPGPU_ReadHWRegs(0x400478, &select, 4))) return -1;
    for (int i = 0; i < 2; i++)
        if (known[i] && osConvertVirtToPhys(known[i]) == at[select & 1]) {
            const u8 *p = known[i] + (200 * 240 + 120) * 3;
            GSPGPU_InvalidateDataCache((void *)((u32)p & ~31u), 64);
            return p[0] >> 3 | p[1] >> 3 << 5 | p[2] >> 3 << 10; // blue, green, red
        }
    return -1;
}

// A frame as in play: wake at a refresh, work, hand the picture over, draw it. Is it on the display after the very
// next refresh? Returns how many of them were not.
static int late(int way, double work_us) {
    int bad = 0;
    float gpu = 0;
    for (int f = -2; f < FRAMES; f++) { // the first two only show both buffers to on_display()
        const u32 c = (u32)(f * 3 + 7) % 32 | (u32)(f * 7 + way * 11 + 16) % 32 << 5 | (u32)(f * 5 + 13) % 32 << 10;
        const u16 spot = way ? turned(c) : (u16)c;
        const int line = way ? VTEX_WIDE_W : APP_WIDE_W;
        video_wait_refresh();
        const u64 begun = svcGetSystemTick();
        video_begin();
        u16 *p = way ? ready : plain;
        memset(p, 0, GX_WIDE_BYTES); // leaves the cache as a painted picture does
        for (int y = (APP_WIDE_H - SPOT) / 2; y < (APP_WIDE_H + SPOT) / 2; y++)
            for (int x = (APP_WIDE_W - SPOT) / 2; x < (APP_WIDE_W + SPOT) / 2; x++) p[y * line + x] = spot;
        while (us(since(begun)) < work_us) {}
        if (way) {
            picture_gx(ready, &wide_tex, true);
        } else {
            video_tile_wide(plain, APP_WIDE_W, APP_WIDE_H, APP_WIDE_W, wide_tex.data);
        }
        video_top(C2D_Color32(0, 0, 0, 255));
        static const Tex3DS_SubTexture part = {APP_WIDE_W, APP_WIDE_H, 0, 1, (float)APP_WIDE_W / VTEX_WIDE_W, 1 - (float)APP_WIDE_H / VTEX_WIDE_H};
        C2D_Flush();
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO); // the alpha bit may be 0
        C2D_DrawImageAt((C2D_Image){&wide_tex, &part}, 0, 0, 0.5f, NULL, 1, 1);
        C2D_Flush();
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
        video_end();
        const bool next = video_wait_refresh() == 1;
        svcSleepThread(4000000); // the registers are set by now, and it is still the same refresh
        const int is = next ? on_display() : -1;
        const u32 want = (c >> 10 & 31) | (c & 0x3E0) | (c & 31) << 10;
        if (f < 0) continue;
        bad += is != (int)want;
        gpu += video_gpu_ms();
    }
    chip[way] = gpu / FRAMES;
    return bad;
}

static bool work(int step) {
    static const char *const by[] = {"processor", "chip"};
    if (step == 0) {
        started = svcGetSystemTick();
        if (!make()) {
            drop();
            speedtest_say(true, "Picture by the chip: not enough memory");
            return false;
        }
        return true;
    }
    if (!made) return false;
    if (step <= 2) { order(step == 1); return true; }
    if (step <= 4) { times(step == 3); return true; }
    if (step == 5) {
        kind = halving = 0;
        for (int way = 0; way < 2; way++) {
            const int bad = late(way, 6000);
            speedtest_say(false, "Picture by the %s, 6 ms of work: %d of %d came later than the next refresh, chip busy for %.2f ms", by[way], bad, FRAMES, (double)chip[way]);
        }
        const float kept = chip[1]; // the control: this has to be noticed
        speedtest_say(false, " and with 17.5 ms of work, which is too much: %d of %d", late(1, 17500), FRAMES);
        chip[1] = kept;
        low = LEAST, high = MOST;
        return true;
    }
    // The most work with which all of them still arrive.
    const double middle = (low + high) / 2;
    *(late(kind, middle * 1000) ? &high : &low) = middle;
    const bool out = us(since(started)) > LONGEST_MS * 1000.0;
    if (++halving < HALVINGS && !out) return true;
    if (out) speedtest_say(false, "The time is over: the next line knows the %s only to %.1f ms", by[kind], high - low);
    reach[kind] = low;
    halving = 0, low = LEAST, high = MOST;
    if (++kind < 2) return true;
    speedtest_say(false, "Next refresh reached with up to %.1f ms of other work, by the chip %.1f (%+.1f); %.1f means less", reach[0], reach[1],
                  reach[1] - reach[0], LEAST);
    return false;
}

// --- If the chip never answers ---------------------------------------------------

static u64 step_from; // atomic; 0: no step is running
static Thread watcher;
static bool quit;
static const char *file;

static void watch(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&quit, __ATOMIC_ACQUIRE)) {
        svcSleepThread(200000000); // looking costs a few microseconds
        const u64 from = __atomic_load_n(&step_from, __ATOMIC_ACQUIRE);
        if (!from || us(since(from)) < STUCK_MS * 1000.0) continue;
        // The other thread waits inside citro3d and will not come back, so this one may do as it likes.
        speedtest_say(false, "STOPPED: the graphics chip did not answer for five seconds, %.1f s", us(since(from)) / 1e6);
        old3ds_plain_page("E5", "The graphics chip did not answer.\n\n  All other results are saved.", file);
        old3ds_end("E5");
        svcExitProcess();
    }
}

static void watch_begin(void) {
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    __atomic_store_n(&quit, false, __ATOMIC_RELEASE);
    watcher = threadCreate(watch, NULL, 0x4000, prio - 1, -2, false); // it sleeps unless something is wrong
}

bool transfer_test(int step, const char *report) {
    file = report;
    if (step == 0) watch_begin();
    if (!watcher) {
        speedtest_say(false, "Picture by the chip: not tested, no thread to watch it");
        return false;
    }
    __atomic_store_n(&step_from, svcGetSystemTick(), __ATOMIC_RELEASE);
#ifdef AUTOTEST
    if (step == 3 && old3ds_pretend("E5")) svcSleepThread(U64_MAX >> 1);
#endif
    const bool more = work(step);
    __atomic_store_n(&step_from, 0, __ATOMIC_RELEASE);
    return more;
}

void transfer_test_end(void) {
    if (watcher) {
        __atomic_store_n(&quit, true, __ATOMIC_RELEASE);
        threadJoin(watcher, U64_MAX), threadFree(watcher);
        watcher = NULL;
    }
    drop();
    video_forget_refreshes();
}

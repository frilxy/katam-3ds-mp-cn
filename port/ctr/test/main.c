// Test program for the game library alone, without the console shell.
//   sdmc:/3ds/katam/katam.gba  ROM          sdmc:/3ds/katam/keys.txt  "frame mask" per line, hex mask
//   sdmc:/3ds/katam/test.cfg   what to do, one step per line, in order:
//     compare N K      N frames of single play with the buttons in K.txt, hashes after each to trace-K.txt
//     sound N K        N frames of single play with K.txt and sound; the check sum of all samples has to
//                      be the one test/songs_play.js prints; the sum after each frame in sound-K.txt
//     keepsave         the next single games start with the save memory as it is now
//     nosave           back to an empty save
//     dump F           with compare: write EWRAM and IWRAM after frame F
//     shot F           with compare: write the picture of frame F
//     rollback N D     N frames of single play, each drawn and again as a replay after a D-frame detour
//     junk 0|1         fill the unused stack before replayed frames (default 1)
//     online N         N frames as slot 0 and again as slot 1, same input; hashes must match
//     tour S D N [M]   repeat tourN.bin (test/tour.js), or its first M frames, as slot S, comparing with
//                      what the node build got; D > 0 checks each frame like rollback
//     pictures S N [M] the same with every frame drawn wide: each picture has to be the one that
//                      test/pictures.js got from the node build, in picN-S.bin
//     menusound N      plays the menu's sounds before games of N frames: single play and online, several times,
//                      with and without closing them. Every byte of the first state, and every later state,
//                      sound and picture have to be those of a game without them
//     bench F D N      from frame F: N times restore, D replayed frames with snapshots, one drawn frame,
//                      results in bench.txt
//     wide 0|1         the wide view (default 0); must not change anything but the picture
//     copies N         N random block transfers and N / 4 random packed blocks, compared with plain loops
//     lean S N [M]     tourN.bin as slot S with a ring of short snapshots, restores and wrong guesses: all memory has to be
//                      as in a whole snapshot of the frame. Several of them share the ring
//     division         divides by zero
//     hang F           only in test/diag.3dsx: the game hangs in frame F, for port/diag to report
// Results: sdmc:/3ds/katam/test.txt, last line DONE. Speeds mean something on a console only.
#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "app_wide.h"
#include "diag.h"
#include "gbamap.h"

#define DIR_ "sdmc:/3ds/katam/"
extern bool gCtrNoSoundDevice;
extern u32 gCtrStackFill;
extern char gCtrLog[4096];
u32 CtrStateAddress(u32 at);
u32 ctr_any_set(u32 address, u32 bytes);
uint64_t KatamStateHash(u32 *regions);
extern const char *const gKatamHashRegionNames[12];
extern u8 sub_080551FC(void *kirby, u16 room, u8 x, u8 y); // the game's own warp
extern char gUbsanLog[] __attribute__((weak));
extern u32 gUbsanPlaces __attribute__((weak)), gUbsanTotal __attribute__((weak));

static FILE *out, *trace;
static u8 *rom;
static struct { u32 frame; u16 mask; } keys[4096];
static int nkeys, dumps[16], ndumps, shots[32], nshots;
static u32 frame;
static bool stack_junk = true;

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
    fputc('\n', out);
    fflush(out);
}

#ifndef REAL_DIAG
// The library reports through port/diag/diag.h; here its events go to the result file.
void diag_timer_start(enum diag_timer t) { (void)t; }
void diag_timer_stop(enum diag_timer t) { (void)t; }
void diag_count(enum diag_counter c, int32_t v) { (void)c, (void)v; }
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text)
{
    static int left = 40;
    if (e != DIAG_E_ROOM && e != DIAG_E_DEATH && left > 0 && left--)
        say("event %d in frame %lu: %ld %ld %s", e, frame, a, b, text);
}
void diag_second_stack(const void *base, uint32_t size) { (void)base, (void)size; }
#endif

static u16 key_at(u32 f)
{
    u16 m = 0;
    for (int i = 0; i < nkeys && keys[i].frame <= f; i++) m = keys[i].mask;
    return m;
}

static u32 fnv(const void *p, u32 n)
{
    const u8 *b = p;
    u32 h = 2166136261u;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}

static void write_file(const char *name, const void *a, u32 na, const void *b, u32 nb)
{
    FILE *f = fopen(name, "wb");
    if (!f) { say("cannot write %s", name); return; }
    fwrite(a, 1, na, f);
    if (nb) fwrite(b, 1, nb, f);
    fclose(f);
}

static void trace_frame(void)
{
    char name[64];
    fprintf(trace, "%lu %08lX %08lX %08lX %08lX\n", frame, fnv((void *)0x06000000, 0x18000),
            fnv((void *)0x05000000, 0x400), fnv((void *)0x07000000, 0x400), *(u32 *)0x030068D8);
    for (int i = 0; i < ndumps; i++)
        if ((u32)dumps[i] == frame) {
            snprintf(name, sizeof name, DIR_ "dump-%lu.bin", frame);
            write_file(name, (void *)0x02000000, 0x40000, (void *)0x03000000, 0x8000);
        }
}

static u8 *save; // single play starts with it
static bool start(bool online, int slot, u32 seed)
{
    char err[160] = "";
    AppInit in = {.rom = rom, .rom_size = 0x1000000, .seed = seed, .player_mask = online ? 3 : 1,
                  .local_slot = slot, .online = online};
    if (save && !online) in.sram = save, in.sram_size = app_sram_size();
    app_exit();
    if (app_init(&in, err, sizeof err)) return true;
    say("app_init: %s", err);
    return false;
}

// The files and the reference have the GBA's colours.
static const u16 *in_gba_colours(const AppPicture *p, const u16 *pixels)
{
    static u16 out[400 * 240];
    for (int y = 0; y < p->height; y++)
        for (int x = 0; x < p->width; x++) out[y * p->width + x] = app_bgr555(p, pixels[y * p->stride + x]) & 0x7FFF;
    return out;
}

static const u16 *classic(void)
{
    AppPicture p;
    app_picture(&p);
    p.width = p.stride = 240, p.height = 160;
    return in_gba_colours(&p, app_framebuffer());
}

static u32 wide_frames, drawn_frames;
static void show(void)
{
    u16 w, h;
    u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &w, &h);
    AppPicture p;
    app_picture(&p);
    drawn_frames++, wide_frames += p.reason == APP_WIDE_OK;
    memset(fb, 0, 400 * 240 * 3);
    for (int x = 0; x < p.width; x++)
        for (int y = 0; y < p.height; y++) {
            u16 c = app_bgr555(&p, p.pixels[y * p.stride + x]);
            u8 *d = fb + ((x + (400 - p.width) / 2) * 240 + (239 - (240 - p.height) / 2 - y)) * 3;
            d[0] = (c >> 10 & 31) << 3, d[1] = (c >> 5 & 31) << 3, d[2] = (c & 31) << 3;
        }
    gfxFlushBuffers();
    gfxSwapBuffers();
}

static void read_keys(const char *file)
{
    char line[64], name[64];
    u32 a, b;
    snprintf(name, sizeof name, DIR_ "%s.txt", file);
    FILE *f = fopen(name, "r");
    nkeys = 0;
    if (!f) return;
    while (nkeys < 4096 && fgets(line, sizeof line, f))
        if (sscanf(line, "%lu %lx", &a, &b) == 2) keys[nkeys].frame = a, keys[nkeys++].mask = b;
    fclose(f);
}

// Says when nametags come and go: in normal play only.
static void watch_tags(bool first)
{
    static bool shown;
    AppPlayerPos p;
    bool now = app_player_pos(0, &p) && p.visible;
    if (first || now != shown) say("tags: %s at frame %lu", now ? "shown" : "hidden", frame);
    shown = now;
}

static void compare(u32 n, const char *file)
{
    char name[64];
    read_keys(file);
    u16 k[4] = {0};
    gCtrNoSoundDevice = true;
    if (!start(false, 0, 0)) return;
    snprintf(name, sizeof name, DIR_ "trace-%s.txt", file);
    trace = fopen(name, "w");
    wide_frames = drawn_frames = 0;
    for (frame = 0; frame < n; frame++) {
        k[0] = key_at(frame);
        app_run_frame(k, 0, 0);
        trace_frame();
        watch_tags(frame == 0);
        fprintf(trace, "p%lu %08lX\n", frame, fnv(classic(), 240 * 160 * 2));
        for (int i = 0; i < nshots; i++)
            if ((u32)shots[i] == frame) {
                snprintf(name, sizeof name, DIR_ "shot-%lu.bin", frame);
                write_file(name, classic(), 240 * 160 * 2, NULL, 0);
            }
        if (frame % 16 == 0) show();
        if (frame % 500 == 0) say("compare: at frame %lu", frame);
        if ((frame + 1) % 100 == 0 || frame + 1 == n)
            say("hash: %s %lu %016llx", file, frame + 1, app_state_hash());
    }
    fclose(trace);
    say("compare: %lu frames run with %s, %lu of %lu shown frames wide", n, file, wide_frames, drawn_frames);
    read_keys("keys");
    gCtrNoSoundDevice = false;
}

static void sound(u32 n, const char *file)
{
    u16 k[4] = {0};
    char name[64];
    u32 h = 2166136261u;
    read_keys(file);
    if (!start(false, 0, 0)) return;
    snprintf(name, sizeof name, DIR_ "sound-%s.txt", file);
    FILE *each = fopen(name, "w");
    for (frame = 0; frame < n; frame++) {
        const int16_t *pcm;
        k[0] = key_at(frame);
        app_run_frame(k, 0, APP_NO_VIDEO);
        size_t count = 2 * app_audio(&pcm);
        for (size_t i = 0; i < count; i++) h = (h ^ (u16)pcm[i]) * 16777619u;
        fprintf(each, "%lu %08lX\n", frame, h);
    }
    fclose(each);
    say("sound: %s %lu %08lX, state %016llx", file, n, h, app_state_hash());
    read_keys("keys");
}

// Runs the frame drawn and with sound; then goes back, makes wrong guesses, goes back again and runs it
// as a replay. Both must leave the same state, byte for byte, whatever is left on the unused stack.
static u32 *before, *drawn, *replayed;
extern const u32 gCtrStateOwn;
static u32 checked_frame(const u16 *k, u8 cpu, u32 depth, int local)
{
    u32 size = app_state_size(), bad = 0;
    static u32 told;
    if (!before) {
        before = memalign(32, size), drawn = memalign(32, size), replayed = memalign(32, size);
        if (!before || !drawn || !replayed) { say("no memory for snapshots"); exit(1); }
        memset(before, 0, size), memset(drawn, 0, size), memset(replayed, 0, size); // the header has unused words
    }
    app_state_save_again(before); // the one that rollbacks use; what is compared is whole
    app_run_frame(k, cpu, 0);
    app_state_save(drawn);
    app_state_load(before);
    for (u32 d = 0; d < depth; d++) {
        u16 g[4];
        for (int i = 0; i < 4; i++) g[i] = k[i] ^ (i == local ? 0 : 0x10 << (frame + d + i) % 4 ^ (d & 1));
        if (stack_junk) gCtrStackFill = 0xA5A50000 + frame * 16 + d;
        app_run_frame(g, cpu, APP_NO_VIDEO | APP_NO_AUDIO);
    }
    app_state_load(before);
    app_run_frame(k, cpu, frame & 1 ? APP_NO_VIDEO : APP_NO_VIDEO | APP_NO_AUDIO);
    gCtrStackFill = 0;
    app_state_save(replayed);
    for (u32 i = gCtrStateOwn; i < size / 4; i++)
        if (drawn[i] != replayed[i] && !bad++ && told < 40 && ++told)
            say("replay of frame %lu differs at %08lX (snapshot +%lX): %08lX, drawn %08lX", frame, CtrStateAddress(i * 4),
                i * 4, replayed[i], drawn[i]);
    return bad;
}

static void rollback(u32 n, u32 depth)
{
    u32 bad = 0;
    u16 k[4] = {0};
    if (!start(false, 0, 0)) return;
    for (frame = 0; frame < n; frame++) {
        k[0] = key_at(frame);
        bad += checked_frame(k, 0, depth, -1) != 0;
    }
    say("rollback: %lu frames, detour %lu, %lu frames differ, state %u bytes", frame, depth, bad, app_state_size());
}

static void online(u32 n)
{
    u64 *h = malloc(8 * n);
    u32 f, bad = 0;
    u16 k[4] = {0};
    char name[64];
    for (int slot = 0; slot < 2; slot++) {
        if (!h || !start(true, slot, 0x1234567)) return;
        for (f = 0; f < n; f++) {
            u8 cpu = f > n * 3 / 4 ? 2 : 0; // the second player leaves
            gCtrStackFill = slot ? 0xDEAD0000 + f : 0;
            k[0] = f % 90 < 60 ? 0x10 | (f % 40 < 4) : f % 7 ? 0x20 : 2;
            k[1] = f % 130 < 70 ? 0x20 | (f % 30 < 4) : f % 9 ? 0x10 : 2;
            app_run_frame(k, cpu, f % 60 == 59 ? 0 : APP_NO_VIDEO);
            u64 v = app_state_hash();
            if (!slot) h[f] = v;
            else if (h[f] != v && !bad++) say("online: FIRST DIFFERENCE at frame %lu", f);
            if (f == 59 || f == n / 2 / 60 * 60 + 59 || f == n / 60 * 60 - 1) {
                snprintf(name, sizeof name, DIR_ "online-%d-%lu.bin", slot, f);
                write_file(name, classic(), 240 * 160 * 2, NULL, 0);
                for (int s = 0; s < 4; s++) {
                    AppPlayerPos p;
                    bool there = app_player_pos(s, &p);
                    say("online: view %d frame %lu slot %d: %d at %d,%d visible %d", slot, f, s, there, p.x, p.y, p.visible);
                }
            }
        }
    }
    gCtrStackFill = 0;
    say("online: %lu frames twice, %lu differences, last hash %016llX", n, bad, h[n - 1]);
    free(h);
}

static u32 rnd(u32 below)
{
    static u32 x = 2463534242u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x % below;
}

struct TourFrame {
    u16 keys[4];
    u8 cpu, pad[3];
    struct { u16 room; u8 x, y; } warp[4];
    u32 parts[12];
    struct { u32 address, word; } write[28]; // 12 of them in a "TOU2" file, all in a "TOU3" file
};

static u32 picture_sum(void)
{
    AppPicture p;
    app_picture(&p);
    u32 h = 2166136261u ^ (u32)(p.width << 16 | p.height);
    for (int y = 0; y < p.height; y++)
        for (int x = 0; x < p.width; x++) h = (h ^ (app_bgr555(&p, p.pixels[y * p.stride + x]) & 0x7FFF)) * 16777619;
    return h;
}

static void tour(int slot, u32 depth, u32 number, u32 most, bool pictures)
{
    FILE *want = NULL;
    u32 wrong = 0, sum;
    char name[64];
    static struct TourFrame now;
    u32 head[4], parts[12], seen[12] = {0}, f, i, bad = 0;
    u32 broken = 0, turns[8] = {0}, writes;
    u64 ticks[8] = {0};
    snprintf(name, sizeof name, DIR_ "tour%lu.bin", number);
    FILE *in = fopen(name, "rb");
    char err[160] = "";

    if (!in || fread(head, 4, 4, in) != 4) { say("tour: cannot read %s", name); return; }
    setvbuf(in, NULL, _IOFBF, 0x10000);
    AppInit start = {.rom = rom, .rom_size = 0x1000000, .seed = head[2], .player_mask = head[3],
                     .local_slot = slot, .online = head[3] != 0}; // no players: single play from the title on
    if (!start.online) start.player_mask = 1;
    app_exit();
    if (!app_init(&start, err, sizeof err)) { say("app_init: %s", err); return; }
    if (pictures) {
        snprintf(name, sizeof name, DIR_ "pic%lu-%d.bin", number, slot);
        want = fopen(name, "rb");
        if (!want) { say("pictures: cannot read %s", name); fclose(in); return; }
        setvbuf(want, NULL, _IOFBF, 0x4000);
        app_wide_set(true);
    }
    writes = memcmp(head, "TOU3", 4) ? 12 : 28;
    if (writes == 12 && memcmp(head, "TOU2", 4)) { say("%s is not a tour", name); fclose(in); return; }
    if (most && most < head[1]) head[1] = most;
    for (f = 0; f < head[1]; f++) {
        if (fread(&now, offsetof(struct TourFrame, write) + writes * 8, 1, in) != 1) break;
        for (i = 0; i < 4; i++)
            if (now.warp[i].room != 0xFFFF)
                sub_080551FC((void *)(0x02020EE0 + i * 0x1A8), now.warp[i].room, now.warp[i].x, now.warp[i].y);
        for (i = 0; i < writes && now.write[i].address; i++)
            *(volatile u32 *)now.write[i].address = now.write[i].word;
        frame = f;
        if (pictures) {
            app_run_frame(now.keys, now.cpu, 0);
            if (fread(&sum, 4, 1, want) != 1) { say("pictures: only %lu expected", f); break; }
            u32 got = picture_sum();
            if (got != sum && !wrong++) {
                AppPicture p;
                app_picture(&p);
                say("pictures: tour %lu slot %d first differs at frame %lu: %08lX, expected %08lX, %dx%d", number, slot, f, got, sum, p.width, p.height);
                snprintf(name, sizeof name, DIR_ "pic%lu-%d-frame.bin", number, slot);
                write_file(name, in_gba_colours(&p, p.pixels), (size_t)p.width * p.height * 2, NULL, 0);
            }
        } else if (depth) broken += checked_frame(now.keys, now.cpu, depth, slot) != 0;
        else {
            u64 t = svcGetSystemTick();
            app_run_frame(now.keys, now.cpu, f % 64 ? APP_NO_VIDEO | APP_NO_AUDIO : 0);
            if (f % 64) ticks[f % 8] += svcGetSystemTick() - t, turns[f % 8]++;
        }
        if (f % 64 == 0) show();
        KatamStateHash(parts);
        // Part 9 holds effects.
        for (i = 0; i < 12; i++)
            if (parts[i] != now.parts[i]) {
                if (!seen[i]++) {
                    say("tour: slot %d first differs in %s at frame %lu", slot, gKatamHashRegionNames[i], f);
                    if (i == 9) write_file(DIR_ "tour-effects.bin", (void *)0x02000000, 0x40000, (void *)0x03000000, 0x8000);
                    if (i != 9 && !bad++) write_file(DIR_ "tour-dump.bin", (void *)0x02000000, 0x40000, (void *)0x03000000, 0x8000);
                } else if (i != 9 && seen[i] == 200) f = head[1] - 1; // no point in going on
            }
        if (f % 6000 == 0) say("tour: at frame %lu", f);
    }
    fclose(in);
    if (want) {
        fclose(want);
        say("pictures: tour %lu slot %d, %lu frames, %lu pictures differ from node", number, slot, f, wrong);
        app_wide_set(false);
        depth = 1; // no speeds
    }
    gCtrStackFill = 0;
    say("tour %lu: slot %d, detour %lu, %lu frames, %lu parts differ, effects differ in %lu frames, rollback differs in %lu, "
        "%lu of %lu shown frames wide", number, slot, depth, f, bad, seen[9], broken, wide_frames, drawn_frames);
    if (!depth) { // in an emulator this counts instructions, not time
        char line[160];
        int at = 0;
        for (i = 0; i < 8; i++) at += snprintf(line + at, sizeof line - at, " %.1f", turns[i] ? (double)ticks[i] / turns[i] / 1000 : 0);
        say("ticks: tour %lu slot %d, thousands for an undrawn frame, by frame number modulo 8:%s", number, slot, line);
    }
    wide_frames = drawn_frames = 0;
}

// ---- Cost of a frame ------------------------------------------------------------------------------

static int by_size(const void *a, const void *b) { return *(const u32 *)a < *(const u32 *)b ? -1 : 1; }

// A recorded session from frame `from` on. way: 0 no picture, 1 classic, 2 wide. An emulator counts instructions.
static void cost(u32 number, int slot, u32 way, u32 from, u32 to)
{
    static struct TourFrame now;
    static u32 took[8192];
    char name[64], err[160] = "";
    u32 head[4], f, i, n = 0;
    u64 all = 0;

    snprintf(name, sizeof name, DIR_ "tour%lu.bin", number);
    FILE *in = fopen(name, "rb");
    if (!in || fread(head, 4, 4, in) != 4) { say("cost: cannot read %s", name); return; }
    setvbuf(in, NULL, _IOFBF, 0x10000);
    AppInit start = {.rom = rom, .rom_size = 0x1000000, .seed = head[2], .player_mask = head[3] ? head[3] : 1,
                     .local_slot = slot, .online = head[3] != 0};
    app_exit();
    if (!app_init(&start, err, sizeof err)) { say("app_init: %s", err); return; }
    app_wide_set(way == 2);
    for (f = 0; f < head[1] && f < to; f++) {
        u32 writes = memcmp(head, "TOU3", 4) ? 12 : 28;
        if (fread(&now, offsetof(struct TourFrame, write) + writes * 8, 1, in) != 1) break;
        for (i = 0; i < 4; i++)
            if (now.warp[i].room != 0xFFFF)
                sub_080551FC((void *)(0x02020EE0 + i * 0x1A8), now.warp[i].room, now.warp[i].x, now.warp[i].y);
        for (i = 0; i < writes && now.write[i].address; i++) *(volatile u32 *)now.write[i].address = now.write[i].word;
        u64 t = svcGetSystemTick();
        app_run_frame(now.keys, now.cpu, way ? APP_NO_AUDIO : APP_NO_VIDEO | APP_NO_AUDIO);
        t = svcGetSystemTick() - t;
        if (f >= from && n < 8192) took[n++] = t, all += t;
    }
    fclose(in);
    app_wide_set(false);
    if (!n) return;
    qsort(took, n, 4, by_size);
    say("cost: tour %lu slot %d from %lu, %s: %lu frames, thousand ticks: mean %.1f, 99%% %.1f, worst %.1f", number, slot, from,
        way == 0 ? "no picture" : way == 1 ? "classic" : "wide", n, all / 1000.0 / n, took[(n - 1) * 99 / 100] / 1000.0, took[n - 1] / 1000.0);
}

// ---- Screens without a room ------------------------------------------------------------------------

void StartInGameInterlude(u16);
void sub_08020428(void (*)(void));
void sub_08025A80(void);
void sub_08025AD0(void);
void sub_08032E98(void);
void sub_0814EBE4(void);
static void start_screen(u32 n) // as ScreensStart() in port/ppu/test/screens_node.c
{
    if (n < 100) StartInGameInterlude(n);
    else sub_08020428(n == 100 ? sub_08025A80 : n == 101 ? sub_08025AD0 : n == 102 ? sub_08032E98 : sub_0814EBE4);
}

// Repeats scr-NAME.bin of test/screens.js.
static void screens(const char *part)
{
    struct { u16 keys; u8 cpu, draw; u32 ops, parts[12], sum; } now;
    char name[64], err[160] = "";
    u32 head[6], parts[12], op[3], f, i, wrong = 0, drawn = 0, states = 0;
    u16 k[4] = {0};
    void *sram = NULL;

    snprintf(name, sizeof name, DIR_ "scr-%s.bin", part);
    FILE *in = fopen(name, "rb");
    if (!in || fread(head, 4, 6, in) != 6 || memcmp(head, "SCR1", 4)) { say("screens: cannot read %s", name); return; }
    setvbuf(in, NULL, _IOFBF, 0x10000);
    AppInit start = {.rom = rom, .rom_size = 0x1000000, .seed = head[2], .player_mask = head[3] ? head[3] : 1,
                     .local_slot = head[4], .online = head[3] != 0};
    if (head[5]) {
        FILE *s = fopen(DIR_ "scr.sav", "rb");
        sram = malloc(app_sram_size());
        if (!s || !sram || fread(sram, 1, app_sram_size(), s) != app_sram_size()) { say("screens: cannot read scr.sav"); return; }
        fclose(s);
        start.sram = sram, start.sram_size = app_sram_size();
    }
    app_exit();
    app_wide_set(true);
    if (!app_init(&start, err, sizeof err)) { say("app_init: %s", err); return; }
    for (f = 0; f < head[1]; f++) {
        if (fread(&now, sizeof now, 1, in) != 1) break;
        for (i = 0; i < now.ops && fread(op, 4, 3, in) == 3; i++) {
            if (op[0] == 0) *(volatile u32 *)op[1] = op[2];
            else if (op[0] == 1) sub_080551FC((void *)(0x02020EE0 + (op[1] >> 16) * 0x1A8), op[1], op[2] >> 8, op[2]);
            else start_screen(op[1]);
        }
        frame = f;
        k[0] = now.keys;
        app_run_frame(k, now.cpu, now.draw ? 0 : APP_NO_VIDEO | APP_NO_AUDIO);
        KatamStateHash(parts);
        for (i = 0; i < 12; i++)
            if (parts[i] != now.parts[i] && i != 9 && !states++) say("screens: %s first differs in %s at frame %lu", part, gKatamHashRegionNames[i], f);
        if (!now.draw) continue;
        drawn++;
        if (f % 64 == 0) show();
        u32 got = picture_sum();
        if (got != now.sum && !wrong++) {
            AppPicture p;
            app_picture(&p);
            say("screens: %s first picture differs at frame %lu: %08lX, expected %08lX, %dx%d", part, f, got, now.sum, p.width, p.height);
            snprintf(name, sizeof name, DIR_ "scr-%s-frame.bin", part);
            write_file(name, in_gba_colours(&p, p.pixels), (size_t)p.width * p.height * 2, NULL, 0);
        }
    }
    fclose(in);
    app_wide_set(false);
    app_exit();
    free(sram);
    say("screens: %s, %lu of %lu frames, %lu states differ, %lu of %lu pictures differ from node", part, f, head[1], states, wrong, drawn);
}

// ---- Sound of the shell's menus --------------------------------------------------------------------

void ctr_call_on(void (*fn)(void), u32 *stack_top);
static u32 menu_sums[MENU_SOUNDS], menu_blocks[MENU_SOUNDS], menu_ticks, menu_most;
static void menu_all(void) // the music last, and in the middle of it the game starts
{
    for (int s = MENU_SOUNDS - 1; s >= 0; s--) {
        const int16_t *pcm;
        u32 blocks = 0, sum = 2166136261u;
        app_menu_sound_play(s);
        while (blocks < 777) {
            u32 t = (u32)svcGetSystemTick();
            size_t n = app_menu_sound_block(&pcm);
            t = (u32)svcGetSystemTick() - t;
            if (!n) break;
            if (s == MENU_MUSIC) menu_ticks += t / 777, menu_most = t > menu_most ? t : menu_most;
            for (size_t i = 0; i < 2 * n; i++) sum = (sum ^ (u16)pcm[i]) * 16777619;
            blocks++;
        }
        menu_sums[s] = sum, menu_blocks[s] = blocks;
    }
}

static u32 menu_play(bool online, u32 n, u8 *first, u64 (*all)[3], bool compare)
{
    u32 size = app_state_size(), bad = 0;
    u16 k[4] = {0};
    static u32 *now;
    if (!start(online, 0, 0x1234567)) return 1;
    if (!now) now = memalign(32, size);
    app_state_save(now);
    if (!compare) memcpy(first, now, size);
    for (u32 i = gCtrStateOwn; compare && i < size / 4; i++)
        if (now[i] != ((u32 *)first)[i] && bad++ < 8)
            say("menusound: first state differs at %08lX: %08lX, expected %08lX", CtrStateAddress(i * 4), now[i], ((u32 *)first)[i]);
    for (frame = 0; frame < n; frame++) {
        const int16_t *pcm;
        k[0] = online ? frame % 90 < 60 ? 0x10 | (frame % 40 < 4) : 0x20 : key_at(frame);
        k[1] = online && frame % 130 < 70 ? 0x20 : 0;
        app_run_frame(k, 0, 0);
        app_state_save(now);
        size_t c = app_audio(&pcm);
        u64 v[3] = {fnv(now + gCtrStateOwn, size - gCtrStateOwn * 4), fnv(pcm, c * 4), picture_sum()};
        if (!compare) memcpy(all[frame], v, sizeof v);
        else if (memcmp(all[frame], v, sizeof v) && bad++ < 8)
            say("menusound: frame %lu differs: state %d sound %d picture %d", frame, all[frame][0] != v[0], all[frame][1] != v[1], all[frame][2] != v[2]);
    }
    return bad;
}

static void menusound(u32 n)
{
    static u32 stack[0x4000] __attribute__((aligned(32)));
    u8 *first = malloc(app_state_size());
    u64 (*all)[3] = malloc(n * sizeof *all);
    const int16_t *pcm;
    u32 used = 0;
    if (!first || !all) { say("menusound: no memory"); return; }
    app_exit();
    for (int online = 0; online < 2; online++) {
        u32 bad = menu_play(online, n, first, all, false);
        bool refused = !app_menu_sound_begin(rom, 0x1000000);
        app_exit();
        u32 again = menu_play(online, n, first, all, true);
        app_exit();
        for (int round = 0; round < 3; round++) {
            bool open = app_menu_sound_begin(round == 1 ? (u8 *)0x08000000 : rom, 0x1000000);
            memset(stack, 0xA5, sizeof stack);
            menu_ticks = menu_most = 0;
            ctr_call_on(menu_all, stack + 0x4000);
            u32 i = 0;
            while (i < 0x4000 && stack[i] == 0xA5A5A5A5) i++;
            if ((0x4000 - i) * 4 > used) used = (0x4000 - i) * 4;
            if (round != 2) app_menu_sound_end(); // the last time nobody closes it
            u32 diff = menu_play(online, n, first, all, true);
            bool silent = !app_menu_sound_block(&pcm);
            app_exit();
            bad += diff + !open + !silent;
            say("menusound: %s, round %d: open %d, %lu differences in the game after it, silent in the game %d", online ? "online" : "single play", round, open, diff, silent);
        }
        say("menusound: %s %s, %lu frames, %lu without menu sounds differ, %lu with, refused while a game runs %d", online ? "online" : "single play",
            bad || again || !refused ? "FAILED" : "OK", n, again, bad, refused);
    }
    for (int s = 0; s < MENU_SOUNDS; s++) say("menusound: sound %d: %lu blocks, sum %08lX", s, menu_blocks[s], menu_sums[s]);
    say("menusound: stack %lu bytes; music: %lu ticks a block, at most %lu", used, menu_ticks, menu_most);
    free(first), free(all);
}

// The short snapshots as rollbacks use them, in a ring that nobody clears between sessions. Next to each one there is
// a whole copy of the same frame, and after each restore all memory has to be as in that copy.
enum { RING = 13 };
#define NONE 0xFFFFFFFFu
static void tour_step(const struct TourFrame *t, const u16 *keys, u32 writes, int flags)
{
    for (int i = 0; i < 4; i++)
        if (t->warp[i].room != 0xFFFF) sub_080551FC((void *)(0x02020EE0 + i * 0x1A8), t->warp[i].room, t->warp[i].x, t->warp[i].y);
    for (u32 i = 0; i < writes && t->write[i].address; i++) *(volatile u32 *)t->write[i].address = t->write[i].word;
    app_run_frame(keys, t->cpu, flags);
}

static void lean(int slot, u32 number, u32 most)
{
    static u32 *ring[RING], *whole[RING], *now;
    static struct TourFrame past[RING];
    static u32 game;
    u32 holds[RING]; // the frame of the image in each place, NONE after a guess
    u32 size = app_state_size(), head[4], parts[12], f, i, bad = 0, wrong = 0, restores = 0, shorts = 0, guesses = 0, deep = 0;
    char name[64], err[160] = "";

    for (i = 0; i < RING && !now; i++) {
        ring[i] = memalign(32, size), whole[i] = memalign(32, size);
        if (!ring[i] || !whole[i]) { say("lean: no memory"); return; }
        memset(ring[i], 0, size);
    }
    if (!now && !(now = memalign(32, size))) { say("lean: no memory"); return; }
    snprintf(name, sizeof name, DIR_ "tour%lu.bin", number);
    FILE *in = fopen(name, "rb");
    if (!in || fread(head, 4, 4, in) != 4) { say("lean: cannot read %s", name); return; }
    setvbuf(in, NULL, _IOFBF, 0x10000);
    AppInit start = {.rom = rom, .rom_size = 0x1000000, .seed = head[2], .player_mask = head[3] ? head[3] : 1,
                     .local_slot = slot, .online = head[3] != 0};
    app_exit();
    if (!app_init(&start, err, sizeof err)) { say("app_init: %s", err); fclose(in); return; }
    u32 writes = memcmp(head, "TOU3", 4) ? 12 : 28;
    if (most && most < head[1]) head[1] = most;
    memset(holds, 0xFF, sizeof holds);
    for (f = 0; f < head[1]; f++) {
        struct TourFrame *t = &past[f % RING];
        if (fread(t, offsetof(struct TourFrame, write) + writes * 8, 1, in) != 1) break;
        u32 from = f, what = rnd(8);
        app_state_save_again(ring[f % RING]), holds[f % RING] = f;
        app_state_save(whole[f % RING]);
        if (what == 0 && f) { // back to an earlier frame
            u32 depth = 1 + rnd(f < RING - 1 ? f : RING - 1);
            from = f - depth;
            if (depth > deep) deep = depth;
        } else if (what == 1) { // wrong guesses first, which leave their own images behind
            u16 k[4];
            for (u32 d = 1 + rnd(RING - 1), n = 1; n <= d; n++) {
                for (i = 0; i < 4; i++) k[i] = t->keys[i] ^ (0x10u << rnd(4)) ^ rnd(4);
                app_run_frame(k, t->cpu, APP_NO_VIDEO | APP_NO_AUDIO);
                if (n < d) app_state_save_again(ring[(f + n) % RING]), holds[(f + n) % RING] = NONE;
            }
            guesses++;
        }
        if (what < 2 && (what || f)) {
            bool is_short = rnd(8) && holds[from % RING] == from;
            shorts += is_short;
            app_state_load(is_short ? ring[from % RING] : whole[from % RING]);
            app_state_save(now);
            restores++;
            for (i = gCtrStateOwn; i < size / 4; i++)
                if (now[i] != whole[from % RING][i]) {
                    if (!wrong++) say("lean: tour %lu frame %lu, back to %lu: %08lX holds %08lX, not %08lX", number, f, from, CtrStateAddress(i * 4), now[i], whole[from % RING][i]);
                    break;
                }
            for (u32 g = from; g < f; g++) { // the guesses may have taken the places of these frames
                app_state_save_again(ring[g % RING]), holds[g % RING] = g;
                tour_step(&past[g % RING], past[g % RING].keys, writes, APP_NO_VIDEO | APP_NO_AUDIO);
            }
            if (from != f) app_state_save_again(ring[f % RING]), holds[f % RING] = f;
        }
        tour_step(t, t->keys, writes, f % 64 ? APP_NO_VIDEO | APP_NO_AUDIO : 0);
        KatamStateHash(parts);
        for (i = 0; i < 12; i++)
            if (parts[i] != t->parts[i]) { if (!bad++) say("lean: tour %lu differs in %s at frame %lu", number, gKatamHashRegionNames[i], f); break; }
        if (bad > 200) break;
        if (f % 64 == 0) show();
    }
    fclose(in);
    say("lean: game %lu, tour %lu slot %d, %lu frames, %lu differ, %lu restores, %lu of them short, %lu after wrong guesses, up to %lu deep, %lu differ", ++game, number, slot, f, bad, restores, shorts, guesses, deep, wrong);
}

#ifdef REAL_DIAG
// Runs N frames under the real diagnostics, then ties the game's task list into a loop: TasksExec()
// never returns and the watchdog has to say where. Nothing after this runs.
static void hang(u32 n)
{
    static const uint8_t build[16] = {1}, sha[20] = {1};
    struct diag_config c = {.dir = DIR_ "hang", .build_hash = build, .git_commit = "test"};
    struct diag_session s = {.rom_sha1 = sha, .save = app_sram(), .save_size = app_sram_size(), .player_mask = 3, .online = 1};
    u16 k[4] = {0};
    say("hang: diagnostics %d", diag_init(&c));
    if (!start(true, 0, 1)) return;
    diag_session_start(&s);
    for (frame = 0;; frame++) {
        diag_frame_begin(frame);
        diag_input(frame, k, 0);
        if (frame == n) {
            u8 *first = *(u8 **)0x03002560;                      // gTaskPtrs[0]
            *(volatile u16 *)(first + 4) = (u16)(u32)first;       // its next task: itself
            say("hang: now");
        }
        diag_timer_start(DIAG_T_SIM);
        app_run_frame(k, 0, 0);
        diag_timer_stop(DIAG_T_SIM);
        diag_frame_end();
        gspWaitForVBlank();
    }
}
#endif

// On a GBA a division by zero gives 0 and goes on. The library must not end the program either.
static void division(void)
{
    volatile s32 zero = 0, seven = 7;
    volatile u32 uzero = 0, useven = 7;
    s32 q = seven / zero;
    u32 uq = useven / uzero;
    say("division by zero: signed %ld, unsigned %lu, and the program goes on", q, uq);
}

static double ms(u64 t) { return t / 268111.856; }

static void bench(u32 at, u32 depth, u32 n)
{
    void *st[2] = {memalign(32, app_state_size()), memalign(32, app_state_size())};
    u64 t, load = 0, save = 0, run = 0, draw = 0, worst = 0;
    u16 k[4] = {0};
    if (!st[0] || !st[1] || !start(false, 0, 0)) { say("bench: no memory"); return; }
    for (u32 f = 0; f < at; f++) {
        k[0] = key_at(f);
        app_run_frame(k, 0, APP_NO_VIDEO | APP_NO_AUDIO);
    }
    app_state_save(st[0]);
    for (u32 i = 0; i < n; i++) {
        u64 begin = svcGetSystemTick();
        app_state_load(st[0]);
        load += svcGetSystemTick() - begin;
        for (u32 d = 0; d < depth; d++) {
            t = svcGetSystemTick();
            app_run_frame(k, 0, APP_NO_VIDEO | APP_NO_AUDIO);
            run += svcGetSystemTick() - t;
            t = svcGetSystemTick();
            app_state_save(st[1]);
            save += svcGetSystemTick() - t;
        }
        t = svcGetSystemTick();
        app_run_frame(k, 0, 0);
        const int16_t *snd;
        app_audio(&snd);
        u64 end = svcGetSystemTick();
        draw += end - t;
        if (end - begin > worst) worst = end - begin;
    }
    // What the check of the page at address 0 costs after each frame, on memory of the same size.
    static u32 page[1024] __attribute__((aligned(32)));
    u64 check = 0;
    for (u32 i = 0; i < 100; i++) {
        app_state_save(st[1]); // pushes the page out of the first-level cache, as in play
        t = svcGetSystemTick();
        if (ctr_any_set((u32)page, sizeof page)) say("bench: impossible");
        check += svcGetSystemTick() - t;
    }
    FILE *result = out;
    out = fopen(DIR_ "bench.txt", "w");
    if (!out) out = result;
    say("bench: frame %lu, %lu rounds of 1 restore + %lu replays with snapshots + 1 full frame", at, n, depth);
    say("bench: restore %.3f ms, replayed frame %.3f ms, snapshot %.3f ms, frame with picture and sound %.3f ms",
        ms(load) / n, ms(run) / n / depth, ms(save) / n / depth, ms(draw) / n);
    say("bench: a whole round %.2f ms on average, %.2f ms at worst, budget 16.74 ms",
        ms(load + run + save + draw) / n, ms(worst));
    say("bench: check of page 0 %.1f us", ms(check) * 10);
    if (out != result) fclose(out), out = result;
    free(st[0]);
    free(st[1]);
}

// Random block transfers and packed blocks, compared with plain loops. Memory next to a target has to stay as it is.
void PortDmaSet(int channel, const void *src, void *dest, u32 control);
void LZ77UnCompWram(const u32 *src, void *dest);
void LZ77UnCompVram(const u32 *src, u16 *dest);
enum { WINDOW = 0x4000 };
static u8 *const window[2] = {(u8 *)0x02020000, (u8 *)0x06004000}, *const packed = (u8 *)0x02030000;
static u8 model[2][WINDOW];

static u32 unlike(void)
{
    return (memcmp(model[0], window[0], WINDOW) != 0) + (memcmp(model[1], window[1], WINDOW) != 0);
}

static void copies(u32 n)
{
    u32 wrong = 0, wrong_packed = 0, bytes = 0;
    AppInit in = {.rom = rom, .rom_size = 0x1000000, .player_mask = 1, .local_slot = 0};
    char err[160] = "";
    app_exit();
    if (!app_init(&in, err, sizeof err)) { say("app_init: %s", err); return; }
    for (int w = 0; w < 2; w++)
        for (u32 i = 0; i < WINDOW; i++) window[w][i] = model[w][i] = rnd(256);
    for (u32 t = 0; t < n; t++) {
        u32 unit = rnd(2) ? 4 : 2, count = 1 + rnd(rnd(4) ? 40 : 1000), size = count * unit;
        u32 from = rnd(4), to = rnd(4) ? 0 : rnd(3), a = rnd(2), b = rnd(2);
        u32 s = rnd(WINDOW - size), d = rnd(WINDOW - size), local = rnd(0x10000) * 0x10001u ^ rnd(0x10000);
        if (from == 3) from = 2, a = 2; // a fixed value outside the console's memory
        if (from == 1) s += size - unit;
        if (to == 1) d += size - unit;
        PortDmaSet(3, a == 2 ? (void *)&local : window[a] + s, window[b] + d, (0x8000 | (unit == 4 ? 0x400 : 0) | from << 7 | to << 5) << 16 | count);
        s &= ~(unit - 1), d &= ~(unit - 1);
        for (u32 i = 0; i < count; i++) {
            memcpy(model[b] + d, a == 2 ? (u8 *)&local : model[a] + s, unit);
            s += from == 0 ? unit : from == 1 ? -unit : 0;
            d += to == 0 ? unit : to == 1 ? -unit : 0;
        }
        bytes += size;
        if (unlike() && !wrong++) say("copies: transfer %lu differs: unit %lu count %lu from %lu to %lu", t, unit, count, from, to);
        for (int w = 0; wrong && w < 2; w++) memcpy(window[w], model[w], WINDOW);
    }
    // A source at the very end of the address space is no memory: nothing is written.
    for (u32 t = 0; t < 8; t++) {
        u32 unit = t & 1 ? 4 : 2;
        PortDmaSet(3, (void *)(0u - unit), window[t >> 2] + 64, (0x8000 | (unit == 4 ? 0x400 : 0) | (t & 2 ? 2 << 7 : 0)) << 16 | (t & 2 ? 100 : 1));
        if (unlike() && !wrong++) say("copies: a source at %08lX is read", 0u - unit);
    }
    for (u32 t = 0; t < n / 4; t++) {
        u32 size = 1 + rnd(rnd(3) ? 0x3000 : 200), b = rnd(2), d = rnd(WINDOW - size) & ~3u, done = 0, at = 4, literal = rnd(9), near = rnd(2) ? 5 : 4096;
        if (b) size = (size + 1) & ~1u; // video memory takes two bytes at a time
        *(u32 *)packed = 0x10 | size << 8;
        while (done < size) {
            u32 flags = at++;
            packed[flags] = 0;
            for (u32 bit = 0; bit < 8 && done < size; bit++) {
                if (done < 2 || rnd(8) < literal) {
                    model[b][d + done++] = packed[at++] = rnd(256);
                } else {
                    u32 most = done < near ? done : near, back = most < 3 ? 2 : 1 + b + rnd(most - b), len = 3 + rnd(16);
                    packed[flags] |= 0x80 >> bit;
                    packed[at++] = (len - 3) << 4 | (back - 1) >> 8;
                    packed[at++] = back - 1;
                    while (len-- && done < size) model[b][d + done] = model[b][d + done - back], done++;
                }
            }
        }
        if (b) LZ77UnCompVram((u32 *)packed, (u16 *)(window[b] + d));
        else LZ77UnCompWram((u32 *)packed, window[b] + d);
        if (unlike() && !wrong_packed++) say("copies: packed block %lu differs: %lu bytes to %p", t, size, window[b] + d);
        for (int w = 0; wrong_packed && w < 2; w++) memcpy(window[w], model[w], WINDOW);
    }
    app_exit();
    say("copies: %lu transfers, %lu bytes, %lu differ; %lu packed blocks, %lu differ", n, bytes, wrong, n / 4, wrong_packed);
}

int main(void)
{
    char line[128], file[16];
    FILE *f;
    u32 a, b, c, d;

    osSetSpeedupEnable(true);
    gfxInitDefault();
    out = fopen(DIR_ "test.txt", "w");
    if (!out) return 1;
    say("test program started");
    // Without the page at address 0, so that the emulator reports every access through NULL.
    if (!gbamap_init(GBAMAP_AUTO | GBAMAP_NO_ZERO_PAGE)) { say("memory: %s", gbamap_error()); goto end; }
    say("memory: mirrors %d, page 0 %d, mirror check %s", gbamap_has_mirrors(), gbamap_has_zero_page(),
        gbamap_check_mirrors() ? "WRONG" : "ok");
    rom = malloc(0x1000000);
    f = fopen(DIR_ "katam.gba", "rb");
    if (!rom || !f || fread(rom, 1, 0x1000000, f) != 0x1000000) { say("cannot read the ROM"); goto end; }
    fclose(f);
    read_keys("keys");
    if (!(f = fopen(DIR_ "test.cfg", "r"))) { say("no test.cfg"); goto end; }
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "dump %lu", &a) == 1 && ndumps < 16) dumps[ndumps++] = a;
        if (sscanf(line, "shot %lu", &a) == 1 && nshots < 32) shots[nshots++] = a;
        if (sscanf(line, "wide %lu", &a) == 1) app_wide_set(a);
        if (sscanf(line, "junk %lu", &a) == 1) stack_junk = a;
        if (!strncmp(line, "keepsave", 8) && (save || (save = malloc(app_sram_size())))) memcpy(save, app_sram(), app_sram_size());
        if (!strncmp(line, "nosave", 6)) free(save), save = NULL;
        if (!strncmp(line, "division", 8)) division();
        if (sscanf(line, "compare %lu %15s", &a, file) == 2) compare(a, file);
        if (sscanf(line, "sound %lu %15s", &a, file) == 2) sound(a, file);
        if (sscanf(line, "rollback %lu %lu", &a, &b) == 2) rollback(a, b);
        u32 way, to;
        if (sscanf(line, "cost %lu %lu %lu %lu %lu", &a, &b, &way, &c, &to) == 5) cost(a, b, way, c, to);
        if (sscanf(line, "screens %15s", file) == 1) screens(file);
        if (sscanf(line, "menusound %lu", &a) == 1) menusound(a);
        if (sscanf(line, "copies %lu", &a) == 1) copies(a);
        d = 0;
        if (sscanf(line, "lean %lu %lu %lu", &a, &b, &d) >= 2) lean(a, b, d);
        if (sscanf(line, "online %lu", &a) == 1) online(a);
        d = 0;
        if (sscanf(line, "tour %lu %lu %lu %lu", &a, &b, &c, &d) >= 3) tour(a, b, c, d, false);
        if (sscanf(line, "pictures %lu %lu %lu", &a, &b, &d) >= 2) tour(a, 0, b, d, true);
#ifdef REAL_DIAG
        if (sscanf(line, "hang %lu", &a) == 1) hang(a);
#endif
        if (sscanf(line, "bench %lu %lu %lu", &a, &b, &c) == 3) bench(a, b, c);
    }
    fclose(f);
    say("free: heap %lu of %lu KB, linear %lu of %lu KB, application region %lu of %lu KB",
        (envGetHeapSize() - mallinfo().uordblks) >> 10, envGetHeapSize() >> 10, linearSpaceFree() >> 10, envGetLinearHeapSize() >> 10,
        osGetMemRegionFree(MEMREGION_APPLICATION) >> 10, osGetMemRegionSize(MEMREGION_APPLICATION) >> 10);
end:
    say("log: %.4000s", gCtrLog);
    if (gUbsanLog) say("checks: %lu places, %lu times\n%s", gUbsanPlaces, gUbsanTotal, gUbsanLog);
    say("DONE");
    fclose(out);
    gfxExit();
    return 0;
}

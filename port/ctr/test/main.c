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
//     bench F D N      from frame F: N times restore, D replayed frames with snapshots, one drawn frame,
//                      results in bench.txt
//     wide 0|1         the wide view (default 0); must not change anything but the picture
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
            u16 c = p.pixels[y * p.stride + x];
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
    for (frame = 0; frame < n; frame++) {
        k[0] = key_at(frame);
        app_run_frame(k, 0, 0);
        trace_frame();
        watch_tags(frame == 0);
        fprintf(trace, "p%lu %08lX\n", frame, fnv(app_framebuffer(), 240 * 160 * 2));
        for (int i = 0; i < nshots; i++)
            if ((u32)shots[i] == frame) {
                snprintf(name, sizeof name, DIR_ "shot-%lu.bin", frame);
                write_file(name, app_framebuffer(), 240 * 160 * 2, NULL, 0);
            }
        if (frame % 16 == 0) show();
        if (frame % 500 == 0) say("compare: at frame %lu", frame);
        if ((frame + 1) % 100 == 0 || frame + 1 == n)
            say("hash: %s %lu %016llx", file, frame + 1, app_state_hash());
    }
    fclose(trace);
    say("compare: %lu frames run with %s", n, file);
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
static u32 checked_frame(const u16 *k, u8 cpu, u32 depth, int local)
{
    u32 size = app_state_size(), bad = 0;
    static u32 told;
    if (!before) {
        before = memalign(32, size), drawn = memalign(32, size), replayed = memalign(32, size);
        if (!before || !drawn || !replayed) { say("no memory for snapshots"); exit(1); }
        memset(drawn, 0, size), memset(replayed, 0, size); // the header has unused words
    }
    app_state_save(before);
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
    for (u32 i = 2; i < size / 4; i++) // after magic and the save counter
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
                write_file(name, app_framebuffer(), 240 * 160 * 2, NULL, 0);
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

struct TourFrame {
    u16 keys[4];
    u8 cpu, pad[3];
    struct { u16 room; u8 x, y; } warp[4];
    u32 parts[12];
    struct { u32 address, word; } write[28]; // 12 of them in a "TOU2" file, all in a "TOU3" file
};

static void tour(int slot, u32 depth, u32 number, u32 most)
{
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
        if (depth) broken += checked_frame(now.keys, now.cpu, depth, slot) != 0;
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
        if (sscanf(line, "online %lu", &a) == 1) online(a);
        d = 0;
        if (sscanf(line, "tour %lu %lu %lu %lu", &a, &b, &c, &d) >= 3) tour(a, b, c, d);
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

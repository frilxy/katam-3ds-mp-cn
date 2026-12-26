#include "speedtest_ctr.h"
#include "../../../port/ppu/ppu_bench.h"
#include "../../../port/ppu/ppu_port.h"
#include "../../../probe/gbamap.h"
#include "input.h"
#include "ui_draw.h"
#include "video.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define REPORT "sdmc:/3ds/katam/speedtest.txt"
#define TICKS_PER_US (SYSCLOCK_ARM11 / 1e6)

// Only a build with the real game has these.
#pragma weak gbamap_regions
#pragma weak gbamap_luma_version
#pragma weak gbamap_check_mirrors
#pragma weak gbamap_has_zero_page
#pragma weak gbamap_warning
#pragma weak PpuPortCapture
#pragma weak ppu_bench
#pragma weak app_wide_set
#pragma weak app_picture
extern void CtrCleanZeroPage(void); // port/ctr/app.c
extern unsigned char gCtrZeroPageByHand;
#pragma weak CtrCleanZeroPage
#pragma weak gCtrZeroPageByHand
extern void PpuGlideSet(bool on);
extern void PpuGlideOffset(int kirby, int *dx, int *dy);
#pragma weak PpuGlideSet
#pragma weak PpuGlideOffset
extern u8 sub_080551FC(void *kirby, u16 room, u8 x, u8 y); // the game's own warp
#pragma weak sub_080551FC
_Static_assert(SPEED_SCENES == 7, "six rooms and one mixed scene");

static bool emulator, new_report;

// Opened and closed for each line, so that a freeze loses nothing.
static void write_line(const char *line) {
    FILE *f = fopen(REPORT, new_report ? "w" : "a");
    new_report = false;
    if (!f) return;
    fprintf(f, "%s\n", line);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
}

static double us(u64 ticks) { return (double)ticks / TICKS_PER_US; }

// --- Clock and cache ----------------------------------------------------------

// One dependent pair of instructions per count: the same number of cycles at any clock.
static u32 __attribute__((noinline)) spin(u32 n) {
    __asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n) : : "cc");
    return n;
}

static double spin_us(void) {
    u64 best = ~0ull;
    for (int i = 0; i < 5; i++) {
        u64 t = svcGetSystemTick();
        spin(400000);
        t = svcGetSystemTick() - t;
        if (t < best) best = t;
    }
    return us(best);
}

// Reads only. Each address depends on the last value read, so nothing can overlap.
static double random_ns(const u32 *mem, u32 size) {
    static volatile u32 sink;
    u32 mask = size / 4 - 1, x = 1;
    u64 t = svcGetSystemTick();
    for (u32 i = 0; i < 100000; i++) x = x * 1664525u + 1013904223u + ((const volatile u32 *)mem)[(x >> 8) & mask];
    t = svcGetSystemTick() - t;
    sink = x;
    (void)sink;
    return us(t) * 1000 / 100000;
}

static void test_clock(void) {
    enum { SIZE = 0x100000 }; // larger than the first cache, smaller than L2
    u32 *buf = calloc(1, SIZE);
    if (!buf) {
        speedtest_say(true, "Clock: not enough memory to test.");
        return;
    }
    double now = spin_us(), now_random = random_ns(buf, SIZE);
    speedtest_say(false, "Clock as the game runs: loop %.0f us, random reads in 1 MB %.0f ns", now, now_random);
    if (R_FAILED(ptmSysmInit())) {
        speedtest_say(true, "Clock: no permission to compare.");
        free(buf);
        return;
    }
    static const char *const name[] = {"268 MHz", "804 MHz", "268 MHz with L2", "804 MHz with L2"};
    double loop[4], random[4];
    for (u8 v = 0; v < 4; v++) {
        Result rc = PTMSYSM_ConfigureNew3DSCPU(v);
        svcSleepThread(5000000);
        loop[v] = spin_us(), random[v] = random_ns(buf, SIZE);
        speedtest_say(false, " set to %-15s (%08lX): loop %.0f us, random reads %.0f ns", name[v], rc, loop[v], random[v]);
    }
    ptmSysmExit();
    osSetSpeedupEnable(true);
    svcSleepThread(5000000);
    free(buf);
    double mhz = loop[0] / now * 268.1;
    // Nearer to the reading with L2 than to the one without it, at the full clock.
    bool l2 = now_random * now_random < random[1] * random[3], known = random[1] > random[3] * 1.3;
    if (emulator) speedtest_say(true, "Clock: unknown in an emulator.");
    else speedtest_say(true, "Clock: %.0f MHz%s, L2 cache %s", mhz, mhz > 700 ? "" : " (SLOW)", !known ? "unclear" : l2 ? "on" : "OFF");
}

// --- Cores --------------------------------------------------------------------

typedef struct {
    int ran_on;
    double loop;
} CoreJob;

static void core_job(void *arg) {
    CoreJob *j = arg;
    j->loop = spin_us();
    j->ran_on = svcGetProcessorID();
}

static bool run_on(int core, s32 prio) {
    CoreJob *j = calloc(1, sizeof *j); // not on this stack: a stuck thread may outlive the call
    if (!j) return false;
    j->ran_on = -1;
    Thread t = threadCreate(core_job, j, 0x4000, prio, core, false);
    if (!t) {
        speedtest_say(false, "Core %d: refused", core);
        free(j);
        return false;
    }
    if (threadJoin(t, 3000000000ull) != 0) { // a timeout is a positive result code
        speedtest_say(false, "Core %d: the thread was created but did not finish in 3 s", core);
        return false; // it is left alone, with its memory
    }
    threadFree(t);
    bool ok = emulator || j->ran_on == core; // the emulator cannot tell the core
    if (emulator) speedtest_say(false, "Core %d: ran, core number unknown in an emulator", core);
    else speedtest_say(false, "Core %d: ran on core %d, loop %.0f us", core, j->ran_on, j->loop);
    free(j);
    return ok;
}

static void test_cores(void) {
    s32 prio = 0x30;
    u32 limit = 0;
    char s[24] = "";
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    bool had_limit = R_SUCCEEDED(APT_GetAppCpuTimeLimit(&limit));
    speedtest_say(false, "Core 1 time limit before: %lu%%", limit);
    if (!limit) APT_SetAppCpuTimeLimit(30); // without a limit core 1 takes no threads
    for (int core = 0; core < 4; core++)
        if (run_on(core, prio - 1)) snprintf(s + strlen(s), sizeof s - strlen(s), " %d", core);
    if (had_limit && !limit) APT_SetAppCpuTimeLimit(0);
    speedtest_say(true, "Cores that run our threads:%s%s", s[0] ? s : " none", emulator ? " (assumed)" : "");
}

// --- Memory ---------------------------------------------------------------------

#define LOW_REGIONS 6 // the ones the game writes; ROM and save follow

// Changes every word and puts it back. The first word of each page then gets a mark of
// its own, all at the same time, which shows up two addresses that share memory.
static const char *wrong_area(void) {
    static u32 kept[128];
    const char *wrong = NULL;
    int n = 0;
    for (int i = 0; i < LOW_REGIONS; i++) {
        const GbamapRegion *r = &gbamap_regions[i];
        for (u32 a = r->base; a < r->base + r->size; a += 4) {
            volatile u32 *p = (volatile u32 *)a;
            u32 was = *p;
            *p = ~was;
            if (*p != ~was) wrong = r->name;
            *p = was;
            if (*p != was) wrong = r->name;
        }
    }
    for (int pass = 0; pass < 3; pass++) {
        n = 0;
        for (int i = 0; i < LOW_REGIONS; i++)
            for (u32 a = gbamap_regions[i].base; a < gbamap_regions[i].base + gbamap_regions[i].size && n < 128; a += 0x1000, n++) {
                volatile u32 *p = (volatile u32 *)a;
                if (pass == 0) kept[n] = *p, *p = a ^ 0x5A17C3FF;
                else if (pass == 2) *p = kept[n];
                else if (*p != (a ^ 0x5A17C3FF)) wrong = gbamap_regions[i].name;
            }
    }
    return wrong;
}

static const char *page_line(void) { return gbamap_has_zero_page && gbamap_has_zero_page() ? "Page at address 0: yes" : "Page at address 0: no"; }

static void test_map(void) {
    if (!gbamap_regions) {
        speedtest_say(true, "Memory map: not in this build.");
        return;
    }
    const char *wrong = NULL;
    for (int i = 0; i < GBAMAP_NUM_REGIONS; i++) {
        const GbamapRegion *r = &gbamap_regions[i];
        MemInfo m = {0};
        PageInfo p;
        Result rc = svcQueryMemory(&m, &p, r->base);
        bool ok = R_SUCCEEDED(rc) && (m.perm & MEMPERM_READ) && m.base_addr + m.size >= r->base + r->size;
        speedtest_say(false, " %-8s %08lX, %5lu KB: %s, state %lu, access %lu", r->name, r->base, r->size >> 10, ok ? "there" : "MISSING",
                      (u32)m.state, (u32)m.perm);
        if (!ok) wrong = r->name;
    }
    u64 t = svcGetSystemTick();
    if (!wrong) wrong = wrong_area();
    speedtest_say(false, " every word changed and put back: %.1f ms", us(svcGetSystemTick() - t) / 1000);
    if (!wrong) wrong = gbamap_check_mirrors();
    speedtest_say(false, " mirrors: %s", *gbamap_warning() ? gbamap_warning() : "all there");
    speedtest_say(false, "%s", page_line());
    speedtest_say(true, "Memory map: %s%s", wrong ? "WRONG in " : "good", wrong ? wrong : "");
}

static double copy_us(void *dst, const void *src, u32 size) {
    u64 t = svcGetSystemTick();
    for (int i = 0; i < 20; i++) memcpy(dst, src, size);
    return us(svcGetSystemTick() - t) / 20;
}

// The game's memory should be as fast as the heap. Uncached it would be many times slower.
static void test_memory_speed(void) {
    if (!gbamap_regions) return;
    double out = 0, in = 0, heap = 0;
    u32 total = 0;
    u8 *a = memalign(32, 0x40000), *b = memalign(32, 0x40000);
    if (a && b) {
        memset(b, 1, 0x40000);
        for (int i = 0; i < LOW_REGIONS; i++) {
            const GbamapRegion *r = &gbamap_regions[i];
            out += copy_us(a, (const void *)r->base, r->size);
            in += copy_us((void *)r->base, a, r->size); // the same bytes again
            heap += copy_us(a, b, r->size);
            total += r->size;
        }
        double rom = copy_us(a, (const void *)GBAMAP_ROM, 0x40000), heap256 = copy_us(a, b, 0x40000);
        double re = random_ns((const u32 *)GBAMAP_EWRAM, 0x40000), rh = random_ns((const u32 *)b, 0x40000);
        speedtest_say(false, "Copying %lu KB: heap to heap %.0f us, game to heap %.0f, heap to game %.0f", total >> 10, heap, out, in);
        speedtest_say(false, "Copying 256 KB: heap to heap %.0f us, ROM to heap %.0f", heap256, rom);
        speedtest_say(false, "Random reads in 256 KB: heap %.0f ns, game %.0f", rh, re);
        double worst = out > in ? out / heap : in / heap;
        if (re / rh > worst) worst = re / rh;
        speedtest_say(true, "Game memory: %.2fx the time of heap%s", worst, emulator ? "" : worst > 1.5 ? " (SLOW)" : " (good)");
    } else {
        speedtest_say(true, "Memory speed: not enough memory.");
    }
    free(a);
    free(b);
}

static bool hardware(int step) {
    switch (step) {
    case 0: {
        u32 k = osGetKernelVersion(), luma = gbamap_luma_version ? gbamap_luma_version() : 0;
        speedtest_say(false, "Host: %s, kernel %lu.%lu-%lu, Luma3DS %lu.%lu.%lu", emulator ? "EMULATOR" : "console", k >> 24, k >> 16 & 255,
                      k >> 8 & 255, luma >> 16, luma >> 8 & 255, luma & 255);
        speedtest_say(false, "Free memory: %lu KB heap, %ld KB unclaimed",
                      (envGetHeapSize() - (u32)mallinfo().uordblks) >> 10, (s32)osGetMemRegionFree(MEMREGION_APPLICATION) / 1024);
        return true;
    }
    case 1: write_line("Clock and L2 cache"); test_clock(); return true;
    case 2: write_line("Cores"); test_cores(); return true;
    case 3: write_line("Memory map"); test_map(); return true;
    case 4: write_line("Memory speed"); test_memory_speed(); return true;
    default: return false;
    }
}

// --- Game -------------------------------------------------------------------------

// Rooms with much going on, as room, x, y of an entrance. The view can be wide in those
// of at least 416x288, or 268x160 in somewhat smaller ones; the rooms of the three bosses are smaller still.
static const struct { u16 room; u8 x, y; } rooms[] = {
    {0x2E2, 14, 7}, // Mega Titan
    {0x2C6, 5, 5},  // King Golem
    {0x33D, 3, 5},  // 268x160, many sprites
    {0x3CA, 15, 6}, // wide, 464x512, the most sprites and tasks
    {0x203, 2, 3},  // wide, 496x688, Bonkers and flying enemies
    {0x144, 4, 19}, // Kracko
};
#define ROOMS (int)(sizeof rooms / sizeof rooms[0])

#define WIDE_ROOM 3

// Everybody into one room; in the last scene each player into another one, the first
// player, whose view is drawn, into a wide one. The game
// refuses for somebody who just lost a life. After two seconds most of them will do.
static int scene_now, tries;
static bool arrived[4];
static bool scene(int i) {
    int there = 0;
    if (scene_now != i) memset(arrived, 0, sizeof arrived), tries = 0;
    scene_now = i;
    for (int s = 0; s < 4; s++) {
        int r = i < ROOMS ? i : (s + WIDE_ROOM) % 4;
        // Mega Titan's arms read through NULL, which stops a console without a page there.
        if (r == 0 && !emulator && !(gbamap_has_zero_page && gbamap_has_zero_page())) r = 1;
        if (!arrived[s]) arrived[s] = sub_080551FC((void *)(0x02020EE0 + s * 0x1A8), rooms[r].room, rooms[r].x, rooms[r].y);
        there += arrived[s];
    }
    return there == 4 || (++tries > 120 && there >= 2);
}

static void zero_by_hand(bool on) { gCtrZeroPageByHand = on; }

static void misplace(void) {
    // To both sides: a wall may push one of them back at once.
    for (int s = 1; s < 4; s++) *(s32 *)(0x02020EE0 + s * 0x1A8 + 0x40) += (s & 1 ? -16 : 16) * 256;
}

static bool gliding(void) {
    bool any = false;
    for (int i = 0; i < 4; i++) {
        int dx, dy;
        PpuGlideOffset(i, &dx, &dy);
        any |= dx || dy;
    }
    return any;
}

static void bench_line(const char *line) { speedtest_say(false, " %s", line); }

static bool renderer(void) {
    const PpuCapture *c = PpuPortCapture ? PpuPortCapture() : NULL;
    if (!ppu_bench || !c) return false;
    if (ppu_bench(c, svcGetSystemTick, SYSCLOCK_ARM11, bench_line) != 0) speedtest_say(false, " not enough memory");
    return true;
}

// --- Page -------------------------------------------------------------------------

static UiView view;

static unsigned show(void) { // returns what was tapped, MK_*
    touchPosition t = {0};
    bool down = input_held() & KEY_TOUCH;
    if (down) input_touch(&t);
    const MapInput finger = {down, (int16_t)t.px, (int16_t)t.py};
    Menu none = {0};
    view.icon = UI_ICON_SETTINGS;
    video_begin();
    int tapped = ui_draw(&view, &finger, 0);
    video_end();
    return ui_keys(&view, tapped, &none);
}

static void results(const char *why) {
    char body[sizeof view.text] = "";
    size_t n = 0;
    // The verdicts come first, then the table. All of it is in the file.
    for (int i = 0; !why && i < speedtest_line_count() && !strchr(speedtest_line(i), '\t') && n < 140; i++)
        n += (size_t)snprintf(body + n, sizeof body - n, "%.70s\n", speedtest_line(i));
    if (!why && gbamap_regions) n += (size_t)snprintf(body + n, sizeof body - n, "%s\n", page_line());
    if (!why) snprintf(body + n, sizeof body - n, "\nEverything is in /3ds/katam/speedtest.txt");
    ui_page(&view, "Speed test", why ? why : body, "Back", NULL);
}

void speedtest_page(const SpeedGame *game) {
    s64 v = 0;
    emulator = R_SUCCEEDED(svcGetSystemInfo(&v, 0x20000, 0)) && v != 0;
    new_report = true;
    scene_now = -1;
    SpeedHost host = {
        .ticks = svcGetSystemTick, .ticks_per_ms = SYSCLOCK_ARM11 / 1000.0, .emulator = emulator, .write = write_line,
        .hardware = hardware, .picture = video_upload_picture, .picture_ticks = video_upload_ticks, .renderer = renderer,
        .wide_set = app_wide_set, .get_picture = app_picture,
        .scenes = sub_080551FC ? ROOMS + 1 : 0, .scene = scene,
    };
    if (PpuGlideSet && PpuGlideOffset) host.glide_set = PpuGlideSet, host.misplace = misplace, host.gliding = gliding;
    if (CtrCleanZeroPage && &gCtrZeroPageByHand && gbamap_has_zero_page && gbamap_has_zero_page())
        host.zero_check = CtrCleanZeroPage, host.zero_by_hand = zero_by_hand;
    const char *why = speedtest_start(&host, game);
    bool shown = false;
    unsigned tapped = 0;
    while (aptMainLoop()) {
        video_wait_refresh();
        input_scan();
        u32 down = input_down();
        if (speedtest_running()) {
            if (down & KEY_B || tapped & MK_B) speedtest_cancel();
            else speedtest_step();
            ui_page(&view, "Speed test", speedtest_stage(), NULL, "Cancel");
            view.progress = (int)(speedtest_progress() * 100);
        } else {
            if (shown && (down & (KEY_A | KEY_B) || tapped & MK_A)) break;
            if (!shown) results(why);
            shown = true;
        }
        tapped = show();
    }
    speedtest_cancel(); // the program is being closed
    video_forget_refreshes();
}

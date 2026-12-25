// Hardware probe: can this console hold the GBA memory map, and how fast is it?
// Results go to the screen and to sdmc:/3ds/katam/probe.txt.
#include <3ds.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "autoinput.h"
#include "gbamap.h"

#define DIR_PATH "sdmc:/3ds/katam"
#define TICKS_PER_US 268.111856

extern u32 __ctru_heap, __ctru_linear_heap;

static PrintConsole sTop, sBottom;
static FILE *sFile;
static int sPass, sFail;
static char sEcho[64];
static bool sAutoExit;

static void say(const char *fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    consoleSelect(&sTop);
    printf("%s\n", line);
    if (sFile) { fprintf(sFile, "%s\n", line); fflush(sFile); fsync(fileno(sFile)); }
    gfxFlushBuffers(); gfxSwapBuffers(); gspWaitForVBlank();
}

static void check(bool ok, const char *fmt, ...) {
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    say("[%s] %s", ok ? "PASS" : "FAIL", line);
    if (ok) sPass++;
    else {
        sFail++;
        consoleSelect(&sBottom);
        printf("\x1b[31mFAIL\x1b[0m %.100s\n", line);
    }
}

static double us(u64 ticks) { return ticks / TICKS_PER_US; }

// --- timing -----------------------------------------------------------------

// One dependent SUBS+BNE pair per count: the same number of CPU cycles at any clock.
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

static double copy_us(void *dst, const void *src, u32 size) {
    u64 total = 0;
    for (int i = 0; i < 20; i++) {
        u64 t = svcGetSystemTick();
        memcpy(dst, src, size);
        total += svcGetSystemTick() - t;
    }
    return us(total) / 20;
}

// Each address depends on the last value read, so nothing can be overlapped.
static volatile u32 sSink;
static double random_ns(u32 *mem, u32 size) {
    u32 mask = size / 4 - 1, x = 1;
    for (u32 i = 0; i <= mask; i++) mem[i] = 0;
    u64 t = svcGetSystemTick();
    for (u32 i = 0; i < 100000; i++) {
        x = x * 1664525u + 1013904223u + mem[(x >> 8) & mask];
        mem[(x >> 9) & mask] = 0;
    }
    t = svcGetSystemTick() - t;
    sSink = x;
    return us(t) * 1000 / 100000;
}

// --- memory map listing -----------------------------------------------------

static const char *const kState[] = { "free", "reserved", "io", "static", "code", "private",
    "shared", "linear", "aliased", "alias", "aliascode", "locked" };

static void list_map(const char *title) {
    say("%s", title);
    u32 addr = 0;
    while (addr < 0x40000000) {
        MemInfo mi; PageInfo pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, addr)) || !mi.size) break;
        if (mi.state != MEMSTATE_FREE)
            say(" %08lX-%08lX %6luK %s p%lX", mi.base_addr, mi.base_addr + mi.size, mi.size >> 10,
                mi.state < 12 ? kState[mi.state] : "?", (u32)mi.perm);
        u32 next = mi.base_addr + mi.size;
        if (next <= addr) break;
        addr = next;
    }
}

// Is anything other than our own map inside the GBA window?
static int window_blocks(void) {
    int n = 0;
    u32 addr = GBAMAP_EWRAM;
    while (addr < GBAMAP_HEAP_BASE) {
        MemInfo mi; PageInfo pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return -1;
        if (mi.state != MEMSTATE_FREE) n++;
        u32 next = mi.base_addr + mi.size;
        if (next <= addr) return -1;
        addr = next;
    }
    return n;
}

static bool mapped(u32 addr) {
    MemInfo mi; PageInfo pi;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, addr)) && mi.state != MEMSTATE_FREE;
}

// Every page of every copy: a mark of its own in the original, read through all addresses.
static void test_copies(const char *name, u32 first, u32 unit) {
    int bad = 0, there = 0, all = 0x1000000 / unit;
    for (u32 p = 0; p < unit; p += 0x1000) *(volatile u32 *)(first + p) = first ^ p ^ 0x5A17C3FF;
    for (u32 a = first; a < first + 0x1000000; a += unit) {
        if (!mapped(a)) continue;
        there++;
        for (u32 p = 0; p < unit; p += 0x1000)
            if (*(volatile u32 *)(a + p) != (first ^ p ^ 0x5A17C3FF)) bad++;
    }
    for (u32 p = 0; p < unit; p += 0x1000) *(volatile u32 *)(first + p) = 0;
    check(!bad && there == gbamap_copies(first), "%s: %d of %d copies are there, %d wrong pages", name, there, all, bad);
}

// The addresses a GBA answers beyond its eight areas.
static void test_extras(void) {
    if (*gbamap_warning()) say("[INFO] %s", gbamap_warning());
    check(mapped(0x02040000) && mapped(0x02080000) && mapped(0x020C0000) && mapped(0x02FC0000) && mapped(0x03008000) &&
          mapped(0x030F8000) && mapped(0x03FF8000) && mapped(0x06018000), "the mirrors that are always tried are mapped");
    const char *wrong = gbamap_check_mirrors();
    check(!wrong, "every mirror shows the same memory%s%s", wrong ? ", but not in " : "", wrong ? wrong : "");
    test_copies("EWRAM", GBAMAP_EWRAM, 0x40000);
    test_copies("IWRAM", GBAMAP_IWRAM, 0x8000);
    if (mapped(0x02080000)) {
        *(volatile u32 *)0x02009D24 = 0x12345678;
        check(*(volatile u8 *)0x02089D26 == 0x34, "02089D26 reads as 02009D26");
        *(volatile u32 *)0x02009D24 = 0;
    }
    if (mapped(0x03FF8000)) {
        *(volatile u32 *)0x03007FFC = 0x08000101;
        check(*(volatile u32 *)0x03FFFFFC == 0x08000101, "03FFFFFC reads as 03007FFC");
        *(volatile u32 *)0x03007FFC = 0;
    }
    volatile u32 null = 0; // hides from the compiler that this is a NULL pointer
    if (gbamap_has_zero_page()) check(*(volatile u8 *)(null + 0xC4) == 0, "000000C4 reads as 0");
    say("[INFO] page at address 0: %s", gbamap_has_zero_page() ? "yes" : "refused, reads through NULL will stop the program");
}

static bool zero_page_free(void) {
    MemInfo mi; PageInfo pi;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, 0)) && mi.state == MEMSTATE_FREE;
}

static void report_memory(const char *when) {
    say("Free memory %s: app %ldK, system %luK, base %luK, linear heap %luK", when,
        (s32)osGetMemRegionFree(MEMREGION_APPLICATION) / 1024, osGetMemRegionFree(MEMREGION_SYSTEM) >> 10,
        osGetMemRegionFree(MEMREGION_BASE) >> 10, (u32)linearSpaceFree() >> 10);
}

// --- pattern over the whole map ---------------------------------------------

static u32 pat(u32 addr, u32 seed) { return (addr * 2654435761u) ^ seed; }

static void fill_map(u32 seed) {
    for (int r = 0; r < GBAMAP_NUM_REGIONS; r++)
        for (u32 a = gbamap_regions[r].base; a < gbamap_regions[r].base + gbamap_regions[r].size; a += 4)
            *(volatile u32 *)a = pat(a, seed);
}

static int verify_map(u32 seed) {
    int bad = 0;
    for (int r = 0; r < GBAMAP_NUM_REGIONS; r++) {
        int here = 0;
        for (u32 a = gbamap_regions[r].base; a < gbamap_regions[r].base + gbamap_regions[r].size; a += 4)
            if (*(volatile u32 *)a != pat(a, seed)) here++;
        if (here) say("  %s: %d wrong words", gbamap_regions[r].name, here);
        bad += here;
    }
    return bad;
}

// --- CPU clock --------------------------------------------------------------

static void test_clock(bool isNew) {
    static u32 *buf;
    buf = malloc(0x100000);
    double slow = 0;
    say("CPU at launch: spin %.0f us, random 1 MB %.0f ns", spin_us(), random_ns(buf, 0x100000));
    if (isNew && R_SUCCEEDED(ptmSysmInit())) {
        static const char *const name[4] = { "268 MHz", "804 MHz", "268 MHz + L2", "804 MHz + L2" };
        for (u8 v = 0; v < 4; v++) {
            Result rc = PTMSYSM_ConfigureNew3DSCPU(v);
            svcSleepThread(5000000);
            double s = spin_us();
            if (v == 0) slow = s;
            say(" set %-13s %08lX: spin %.0f us (x%.2f), random 1 MB %.0f ns", name[v], rc, s,
                slow / s, random_ns(buf, 0x100000));
        }
        ptmSysmExit();
    }
    osSetSpeedupEnable(true);
    svcSleepThread(5000000);
    double fast = spin_us();
    say("CPU used below: x%.2f of 268 MHz = %.0f MHz", slow / fast, slow / fast * 268.1);
    free(buf);
}

// --- mapping and its speed --------------------------------------------------

static bool test_route(GbamapRoute route, const char *name) {
    say("--- Route: %s", name);
    if (!gbamap_init(route)) {
        if (route == GBAMAP_UNSAFE) say("[INFO] spare route not available: %s", gbamap_error());
        else check(false, "map all regions: %s", gbamap_error());
        return false;
    }
    check(true, "all 8 regions mapped with %s", gbamap_route_name());
    fill_map(0x12345678);
    check(verify_map(0x12345678) == 0, "write and read back every word");

    u32 size = 390 * 1024;
    u8 *a = memalign(0x1000, size), *b = memalign(0x1000, size);
    // 390 KB in one run only exists in the ROM area; the low regions are copied
    // as the game would hold them: EWRAM, IWRAM, VRAM and the small ones.
    double heap = copy_us(a, b, size), to_rom = copy_us((void *)GBAMAP_ROM, a, size),
           from_rom = copy_us(a, (void *)GBAMAP_ROM, size);
    double to_low = 0, from_low = 0;
    u32 low = 0;
    for (int r = 0; r < 6; r++) {
        const GbamapRegion *g = &gbamap_regions[r];
        to_low += copy_us((void *)g->base, a + low, g->size);
        from_low += copy_us(a + low, (void *)g->base, g->size);
        low += g->size;
    }
    say("memcpy 390 KB: heap>heap %.0f us, heap>ROM %.0f, ROM>heap %.0f", heap, to_rom, from_rom);
    say("memcpy %lu KB low regions: heap>GBA %.0f us, GBA>heap %.0f", low >> 10, to_low, from_low);
    double rh = random_ns((u32 *)a, 0x40000), re = random_ns((u32 *)GBAMAP_EWRAM, 0x40000);
    double rh2 = random_ns((u32 *)a, 0x8000), ri = random_ns((u32 *)GBAMAP_IWRAM, 0x8000);
    say("random access: 256 KB heap %.0f ns, EWRAM %.0f; 32 KB heap %.0f, IWRAM %.0f", rh, re, rh2, ri);
    // Uncached memory is many times slower than the heap, not a few percent.
    double k = 390.0 * 1024 / low;
    check(to_low * k < heap * 1.5 && from_low * k < heap * 1.5 && re < rh * 1.5 && ri < rh2 * 1.5,
          "low regions are as fast as heap (cached)");
    free(a); free(b);
    return true;
}

// The same map with up to 1 MB of mirrors per call. The game does not do this. Last of the mapping
// tests, because no emulator accepts it and nobody knows what a console does.
static void test_big_calls(void) {
    say("--- Large mapping calls (experiment, the game does not use them)");
    u64 t = svcGetSystemTick();
    bool ok = gbamap_init(GBAMAP_ALIAS | GBAMAP_BIG_CALLS);
    t = svcGetSystemTick() - t;
    if (!ok) say("[INFO] large calls: accepted but WRONG: %s", gbamap_error());
    else if (!gbamap_big_calls()) say("[INFO] large calls: refused");
    else {
        say("[INFO] large calls: accepted, %.2f ms", us(t) / 1000);
        test_copies("EWRAM", GBAMAP_EWRAM, 0x40000);
        test_copies("IWRAM", GBAMAP_IWRAM, 0x8000);
    }
    gbamap_exit();
    check(window_blocks() == 0 && zero_page_free(), "unmaps cleanly after them");
}

// --- everything running at once ---------------------------------------------

static volatile bool sStop;
static volatile u32 sWork;
static void busy_thread(void *arg) {
    (void)arg;
    u8 *buf = malloc(0x10000);
    while (!sStop) { memset(buf, (int)sWork, 0x10000); sWork++; svcSleepThread(200000); }
    free(buf);
}

static int net_echo(int sock, const struct sockaddr_in *to, int count) {
    int got = 0;
    for (int i = 0; i < count; i++) {
        u32 msg[2] = { 0x4b415450, (u32)i }, back[2] = { 0, 0 };
        sendto(sock, msg, sizeof msg, 0, (const struct sockaddr *)to, sizeof *to);
        for (int t = 0; t < 50; t++) {
            if (recvfrom(sock, back, sizeof back, 0, NULL, NULL) == sizeof back && back[1] == (u32)i) { got++; break; }
            svcSleepThread(2000000);
        }
    }
    return got;
}

static void test_together(void) {
    say("--- Conflicts: stack, linear heap, GPU, sound, network, thread");
    u32 seed = 0xA5A50000;
    fill_map(seed);

    // Main stack, heap and linear heap must be outside the window.
    u32 here = (u32)&seed, heap = (u32)malloc(16), lin = (u32)linearAlloc(0x1000);
    check(here >= GBAMAP_HEAP_BASE && heap >= GBAMAP_HEAP_BASE && lin >= GBAMAP_HEAP_BASE,
          "stack %08lX, heap %08lX, linear %08lX are above the GBA window", here, heap, lin);

    // GPU: fill VRAM with a colour, copy it to linear memory, compare.
    u32 *gpu_out = linearAlloc(256 * 256 * 4), *gpu_vram = vramAlloc(256 * 256 * 4);
    bool gpu = gpu_out && gpu_vram;
    if (gpu) {
        memset(gpu_out, 0, 256 * 256 * 4);
        GSPGPU_FlushDataCache(gpu_out, 256 * 256 * 4);
        GX_MemoryFill(gpu_vram, 0x5A17C3FF, gpu_vram + 256 * 256, GX_FILL_TRIGGER | GX_FILL_32BIT_DEPTH,
                      NULL, 0, NULL, 0);
        gspWaitForPSC0();
        GX_TextureCopy(gpu_vram, 0, gpu_out, 0, 256 * 256 * 4, 8);
        gspWaitForPPF();
        GSPGPU_InvalidateDataCache(gpu_out, 256 * 256 * 4);
        gpu = gpu_out[0] == 0x5A17C3FF && gpu_out[256 * 256 - 1] == 0x5A17C3FF;
    }
    check(gpu, "GPU fill and copy");

    // Sound: one second of a quiet square wave, looped.
    Result snd = ndspInit();
    s16 *pcm = linearAlloc(32728 * 2);
    static ndspWaveBuf wave;
    if (R_SUCCEEDED(snd)) {
        for (int i = 0; i < 32728; i++) pcm[i] = (i / 37 & 1) ? 1500 : -1500;
        DSP_FlushDataCache(pcm, 32728 * 2);
        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        ndspChnSetRate(0, 32728);
        ndspChnSetFormat(0, NDSP_FORMAT_MONO_PCM16);
        memset(&wave, 0, sizeof wave);
        wave.data_vaddr = pcm; wave.nsamples = 32728; wave.looping = true;
        ndspChnWaveBufAdd(0, &wave);
    }

    // Network: libctru's socket service with the usual 1 MB buffer.
    u32 *soc = memalign(0x1000, 0x100000);
    Result net = soc ? socInit(soc, 0x100000) : -1;
    int sock = R_SUCCEEDED(net) ? socket(AF_INET, SOCK_DGRAM, 0) : -1;
    struct sockaddr_in me = { .sin_family = AF_INET };
    bool bound = sock >= 0 && bind(sock, (struct sockaddr *)&me, sizeof me) == 0;
    if (sock >= 0) fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
    u32 ip = R_SUCCEEDED(net) ? (u32)gethostid() : 0; // not printed: results get shared
    check(bound, "network (needs Wi-Fi on): init %08lX, UDP socket %d, %s", net, sock,
          ip && ip != 0xFFFFFFFF && ip != 0x0100007F ? "has an address" : "NO address");

    sStop = false;
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    Thread th = threadCreate(busy_thread, NULL, 0x4000, prio - 1, -2, false);
    check(th != NULL, "extra thread on the main core");

    for (int f = 0; f < 180; f++) {
        if (gpu) GX_MemoryFill(gpu_vram, f, gpu_vram + 256 * 256, GX_FILL_TRIGGER | GX_FILL_32BIT_DEPTH, NULL, 0, NULL, 0);
        consoleSelect(&sBottom);
        printf("\r running together %3d/180 ", f + 1);
        gfxFlushBuffers(); gfxSwapBuffers(); gspWaitForVBlank();
    }
    printf("\n");
    if (R_SUCCEEDED(snd))
        check(ndspChnIsPlaying(0) && ndspChnGetSamplePos(0) > 0, "sound plays (position %lu)", ndspChnGetSamplePos(0));
    else
        say("[INFO] sound not tested: ndspInit %08lX. A console needs sdmc:/3ds/dspfirm.cdc "
            "(make it once with the DSP1 app or Rosalina).", snd);

    if (sEcho[0] && bound) {
        char host[48]; unsigned port = 0;
        struct sockaddr_in to = { .sin_family = AF_INET };
        if (sscanf(sEcho, "%47[^:]:%u", host, &port) == 2 && inet_aton(host, &to.sin_addr)) {
            to.sin_port = htons(port);
            int got = net_echo(sock, &to, 20);
            check(got == 20, "UDP echo with the test server: %d of 20", got);
        }
    }
    sStop = true;
    if (th) { threadJoin(th, U64_MAX); threadFree(th); }
    check(verify_map(seed) == 0, "GBA memory untouched while everything ran");

    if (sock >= 0) closesocket(sock);
    if (R_SUCCEEDED(net)) socExit();
    if (R_SUCCEEDED(snd)) { ndspChnWaveBufClear(0); ndspExit(); }
    free(soc);
    linearFree(pcm); linearFree(gpu_out); linearFree((void *)lin); free((void *)heap);
    if (gpu_vram) vramFree(gpu_vram);
}

// --- cores ------------------------------------------------------------------

typedef struct { int ran_on; double spin, copy; } CoreJob;
static void core_job(void *arg) {
    CoreJob *j = arg;
    j->ran_on = svcGetProcessorID();
    j->spin = spin_us();
    u8 *a = memalign(32, 0x20000), *b = memalign(32, 0x20000);
    j->copy = a && b ? copy_us(a, b, 0x20000) : -1;
    free(a); free(b);
}

static bool run_on(int core, const char *label, s32 prio) {
    CoreJob *j = calloc(1, sizeof *j); // not on this stack: a stuck thread may outlive the call
    if (!j) return false;
    j->ran_on = -1;
    Thread t = threadCreate(core_job, j, 0x4000, prio, core, false);
    if (!t) {
        // libctru hides the kernel's reason, so ask again directly.
        static u8 stack[0x1000] __attribute__((aligned(8)));
        Handle h = 0;
        Result rc = svcCreateThread(&h, (ThreadFunc)svcExitThread, 0, (u32 *)(stack + sizeof stack), prio, core);
        if (R_SUCCEEDED(rc)) svcCloseHandle(h);
        say("%s: refused, %08lX", label, rc);
        free(j);
        return false;
    }
    if (threadJoin(t, 5000000000ull) != 0) { // a timeout is a positive result code
        say("%s: created, but did not finish in 5 s", label);
        return false; // leave it alone; the process ends soon
    }
    threadFree(t);
    // Azahar 2127 cannot say which core a thread is on; there, "it ran" is all we learn.
    int ran_on = gbamap_is_emulator() ? core : j->ran_on;
    say("%s: ran on core %d%s, spin %.0f us, 128 KB memcpy %.0f us", label, ran_on,
        gbamap_is_emulator() ? " (assumed)" : "", j->spin, j->copy);
    free(j);
    return ran_on == core;
}

static void parallel_spin(void *arg) { (void)arg; spin(8000000); }

static void test_cores(bool isNew) {
    say("--- Cores");
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    run_on(0, "core 0", prio - 1);
    bool c1 = run_on(1, "core 1, no time limit set", prio - 1);
    static const u32 pct[] = { 30, 80 };
    for (int i = 0; i < 2; i++) {
        u32 now = 0;
        Result rc = APT_SetAppCpuTimeLimit(pct[i]);
        APT_GetAppCpuTimeLimit(&now);
        char label[48];
        snprintf(label, sizeof label, "core 1, %lu%% asked (%08lX), %lu%% given", pct[i], rc, now);
        c1 |= run_on(1, label, prio - 1);
    }
    say("[INFO] core 1 (shared with the system): %s", c1 ? "usable" : "not usable");
    APT_SetAppCpuTimeLimit(30); // give the system its share back
    if (!isNew) return;
    bool c2 = run_on(2, "core 2", prio - 1);
    check(c2, "core 2 runs our threads");
    say("[INFO] core 3: %s", run_on(3, "core 3", prio - 1) ? "usable" : "refused, as documented for applications");
    if (c2) {
        u64 t = svcGetSystemTick();
        spin(8000000); spin(8000000);
        double serial = us(svcGetSystemTick() - t);
        t = svcGetSystemTick();
        Thread h = threadCreate(parallel_spin, NULL, 0x1000, prio - 1, 2, false);
        spin(8000000);
        if (h) { threadJoin(h, U64_MAX); threadFree(h); }
        double both = us(svcGetSystemTick() - t);
        check(serial / both > 1.6, "cores 0 and 2 in parallel: %.0f us against %.0f us, x%.2f", both, serial, serial / both);
    }
}

// --- synthetic rollback -----------------------------------------------------

#define SNAP_SIZE (400 * 1024)
#define RING 13
static u8 *sRing[RING], *sNative;
static u32 sLow;

static void snap_save(u8 *s) {
    for (int r = 0; r < 6; r++) {
        memcpy(s, (void *)gbamap_regions[r].base, gbamap_regions[r].size);
        s += gbamap_regions[r].size;
    }
    memcpy(s, sNative, SNAP_SIZE - sLow);
}

static void snap_restore(const u8 *s) {
    for (int r = 0; r < 6; r++) {
        memcpy((void *)gbamap_regions[r].base, s, gbamap_regions[r].size);
        s += gbamap_regions[r].size;
    }
    memcpy(sNative, s, SNAP_SIZE - sLow);
}

static void test_rollback(void) {
    say("--- Rollback memory cost: 400 KB snapshot, ring of 13 (no game code)");
    sLow = 0;
    for (int r = 0; r < 6; r++) sLow += gbamap_regions[r].size;
    sNative = memalign(0x1000, SNAP_SIZE - sLow);
    bool ok = sNative != NULL;
    for (int i = 0; i < RING; i++) ok &= (sRing[i] = memalign(0x1000, SNAP_SIZE)) != NULL;
    if (!ok) { check(false, "allocate 5.2 MB ring"); return; }

    u64 save = 0, save_max = 0, rest = 0, rest_max = 0;
    for (int i = 0; i < 260; i++) {
        *(u32 *)GBAMAP_EWRAM = i;
        u64 t = svcGetSystemTick();
        snap_save(sRing[i % RING]);
        t = svcGetSystemTick() - t;
        save += t; if (t > save_max) save_max = t;
    }
    for (int i = 0; i < 130; i++) {
        u64 t = svcGetSystemTick();
        snap_restore(sRing[i % RING]);
        t = svcGetSystemTick() - t;
        rest += t; if (t > rest_max) rest_max = t;
    }
    // Slot 0 was last written on pass 247.
    snap_restore(sRing[0]);
    check(*(u32 *)GBAMAP_EWRAM == 247, "restore brings back the right frame");
    say("save    avg %.0f us, worst %.0f us", us(save) / 260, us(save_max));
    say("restore avg %.0f us, worst %.0f us", us(rest) / 130, us(rest_max));
    static const int depth[] = { 8, 12 };
    for (int d = 0; d < 2; d++) {
        u64 total = 0, worst = 0;
        for (int n = 0; n < 30; n++) {
            u64 t = svcGetSystemTick();
            snap_restore(sRing[n % RING]);
            for (int k = 1; k <= depth[d]; k++) snap_save(sRing[(n + k) % RING]);
            t = svcGetSystemTick() - t;
            total += t; if (t > worst) worst = t;
        }
        double avg = us(total) / 30;
        say("rollback %2d: avg %.2f ms, worst %.2f ms; leaves %.2f ms of 16.74 for %d frames of game",
            depth[d], avg / 1000, us(worst) / 1000, 16.74 - avg / 1000, depth[d] + 1);
    }
    for (int i = 0; i < RING; i++) free(sRing[i]);
    free(sNative);
}

// --- main -------------------------------------------------------------------

static void read_config(void) {
    FILE *f = fopen(DIR_PATH "/probe.cfg", "r");
    char line[96];
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        sscanf(line, "echo=%63s", sEcho);
        if (!strncmp(line, "autoexit=1", 10)) sAutoExit = true;
    }
    fclose(f);
}

int main(void) {
    gfxInitDefault();
    consoleInit(GFX_TOP, &sTop);
    consoleInit(GFX_BOTTOM, &sBottom);
    printf("KATAM probe. Please wait, about 20 s.\n\n");
    mkdir("sdmc:/3ds", 0777);
    mkdir(DIR_PATH, 0777);
    sFile = fopen(DIR_PATH "/probe.txt", "w");
    read_config();
    bool script = autoinput_load(DIR_PATH "/input.txt");

    bool isNew = false;
    APT_CheckNew3DS(&isNew);
    u32 luma = gbamap_luma_version(), kv = osGetKernelVersion();
    say("KATAM probe, built " __DATE__ " " __TIME__);
    say("Host: %s, kernel %lu.%lu-%lu, Luma3DS %lu.%lu.%lu, %s", gbamap_is_emulator() ? "EMULATOR" : "console",
        kv >> 24, kv >> 16 & 255, kv >> 8 & 255, luma >> 16, luma >> 8 & 255, luma & 255,
        envIsHomebrew() ? "from the Homebrew Launcher" : "started directly");
    check(isNew, "New 3DS family");
    if (!sFile) check(false, "write to the SD card");
    say("Memory mode %u, app region %luK; heap %08lX+%luK, linear %08lX+%luK",
        OS_KernelConfig->app_memtype, osGetMemRegionSize(MEMREGION_APPLICATION) >> 10,
        __ctru_heap, envGetHeapSize() >> 10, __ctru_linear_heap, envGetLinearHeapSize() >> 10);
    report_memory("before mapping");
    int before = window_blocks();
    check(before == 0, "GBA window 02000000-0A000000 is empty at launch (%d blocks)", before);
    list_map("Memory at launch:");

    test_clock(isNew);

    test_route(GBAMAP_UNSAFE, "svcControlMemoryUnsafe (spare)");
    gbamap_exit();
    check(window_blocks() == 0, "spare route unmaps cleanly");

    if (test_route(GBAMAP_ALIAS, "svcMapProcessMemoryEx (preferred)")) {
        report_memory("after mapping");
        test_extras();
        Result rc = gbamap_protect_rom(true);
        say("[INFO] ROM read-only: %08lX", rc);
        if (R_SUCCEEDED(rc)) gbamap_protect_rom(false);
        test_together();
        test_cores(isNew);
        test_rollback();
        list_map("Memory while mapped:");
        gbamap_exit();
        check(window_blocks() == 0 && zero_page_free(), "unmaps cleanly");
        // Again and again: does the kernel get everything back that it uses for a mapping?
        u32 base = osGetMemRegionFree(MEMREGION_BASE), system = osGetMemRegionFree(MEMREGION_SYSTEM);
        s32 app = (s32)osGetMemRegionFree(MEMREGION_APPLICATION);
        u64 in = 0, out = 0;
        int done = 0, ewram = 0, iwram = 0;
        for (; done < 50; done++) {
            u64 t = svcGetSystemTick();
            if (!gbamap_init(GBAMAP_AUTO)) break;
            in += svcGetSystemTick() - t;
            if (!done) report_memory("while mapped again");
            ewram = gbamap_copies(GBAMAP_EWRAM), iwram = gbamap_copies(GBAMAP_IWRAM);
            t = svcGetSystemTick();
            gbamap_exit();
            out += svcGetSystemTick() - t;
            if (window_blocks() || !zero_page_free()) break;
        }
        check(done == 50, "maps and unmaps %d of 50 times", done);
        if (done) say("[INFO] map, clear and check %.2f ms, unmap %.2f ms", us(in) / done / 1000, us(out) / done / 1000);
        say("[INFO] copies in the last one: EWRAM %d of 64, IWRAM %d of 512", ewram, iwram);
        say("[INFO] memory not returned: app %ld, system %ld, base %ld bytes",
            app - (s32)osGetMemRegionFree(MEMREGION_APPLICATION), (s32)(system - osGetMemRegionFree(MEMREGION_SYSTEM)),
            (s32)(base - osGetMemRegionFree(MEMREGION_BASE)));
        test_big_calls();
    }
    report_memory("at the end");
    say("RESULT: %d passed, %d failed", sPass, sFail);
    say("END");
    if (sFile) fclose(sFile);
    sFile = NULL;

    consoleSelect(&sBottom);
    printf("\n%d passed, %d failed\n\nSaved to SD: /3ds/katam/probe.txt\n\nPress START to exit.\n", sPass, sFail);
    const char *left = "closed from the HOME menu";
    for (u32 frame = 0; aptMainLoop(); frame++) {
        hidScanInput();
        u32 held = hidKeysHeld() | autoinput_step(frame);
        autoinput_shots();
        if (held & KEY_START) { left = "START"; break; }
        if (autoinput_should_exit() || (sAutoExit && !script)) { left = "test script"; break; }
        gfxFlushBuffers(); gfxSwapBuffers(); gspWaitForVBlank();
    }
    if ((sFile = fopen(DIR_PATH "/probe.txt", "a"))) { fprintf(sFile, "LEFT: %s\n", left); fclose(sFile); }
    gfxExit();
    return 0;
}

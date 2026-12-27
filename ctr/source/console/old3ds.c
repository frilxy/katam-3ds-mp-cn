#include "old3ds.h"
#include "input.h"
#include "platform.h"
#include "romload.h"
#ifdef AUTOTEST
#include "../menu.h"
#endif
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG "sdmc:/3ds/katam/old3ds.txt"
#define BEFORE "sdmc:/3ds/katam/old3ds-before.txt"

extern u32 gbamap_luma_version(void); // only in a build with the real game
#pragma weak gbamap_luma_version

static LightLock lock;
static u64 begun, step_begun;
static const char *step;
static bool active;

static double ms_since(u64 tick) { return (double)(svcGetSystemTick() - tick) * 1000 / SYSCLOCK_ARM11; }

static void write_line(const char *s) {
    LightLock_Lock(&lock);
    FILE *f = fopen(LOG, "a");
    if (f) {
        fprintf(f, "%8.0f  %s\n", ms_since(begun), s);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
    LightLock_Unlock(&lock);
}

void old3ds_log(const char *fmt, ...) {
    char s[300];
    va_list ap;
    if (!active) return;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    write_line(s);
}

static void memory(char *s, size_t size) {
    struct mallinfo m = mallinfo();
    snprintf(s, size, "free: heap %lu KB, textures and sound %lu KB, video %lu KB, unclaimed %ld KB", (envGetHeapSize() - (u32)m.uordblks) >> 10,
             linearSpaceFree() >> 10, vramSpaceFree() >> 10, (s32)osGetMemRegionFree(MEMREGION_APPLICATION) / 1024);
}

void old3ds_step(const char *what) {
    step = what, step_begun = svcGetSystemTick();
    old3ds_log("begin  %s", what);
}

void old3ds_done(void) {
    char s[160];
    double ms = ms_since(step_begun);
    memory(s, sizeof s);
    old3ds_log("done   %s: %.1f ms; %s", step ? step : "", ms, s);
    step = NULL;
}

// --- HOME, sleep and closing ----------------------------------------------------

static aptHookCookie cookie;
static void on_apt(APT_HookType type, void *arg) {
    static const char *const name[] = {[APTHOOK_ONSUSPEND] = "suspended", [APTHOOK_ONRESTORE] = "back again", [APTHOOK_ONSLEEP] = "sleep",
                                       [APTHOOK_ONWAKEUP] = "awake", [APTHOOK_ONEXIT] = "the system closes the program"};
    (void)arg;
    if (type == APTHOOK_ONRESTORE || type == APTHOOK_ONWAKEUP) romload_pause(false);
    else romload_pause(true);
    old3ds_log("%s", (unsigned)type < sizeof name / sizeof *name ? name[type] : "?");
}

// --- The console ----------------------------------------------------------------

static u32 __attribute__((noinline)) spin(u32 n) {
    __asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n) : : "cc");
    return n;
}

static void say_console(void) {
    static const char *const name[] = {"Old 3DS", "Old 3DS XL", "New 3DS", "Old 2DS", "New 3DS XL", "New 2DS XL"};
    u8 model = 255;
    char s[160];
    if (R_SUCCEEDED(cfguInit())) {
        if (R_FAILED(CFGU_GetSystemModel(&model))) model = 255;
        cfguExit();
    }
    s64 luma = 0, limit = 0, emulator = 0;
    svcGetSystemInfo(&luma, 0x10000, 0);
    if (R_FAILED(svcGetSystemInfo(&emulator, 0x20000, 0))) emulator = 0;
    Handle h;
    ResourceLimitType type = RESLIMIT_COMMIT;
    if (R_SUCCEEDED(svcGetResourceLimit(&h, CUR_PROCESS_HANDLE))) {
        svcGetResourceLimitLimitValues(&limit, h, &type, 1);
        svcCloseHandle(h);
    }
    u32 k = osGetKernelVersion(), v = (u32)luma;
    old3ds_log("console: %s (%u)%s, kernel %lu.%lu-%lu, Luma3DS %lu.%lu.%lu", model < 6 ? name[model] : "unknown", model, emulator ? ", EMULATOR" : "", k >> 24,
               k >> 16 & 255, k >> 8 & 255, v >> 24, v >> 16 & 255, v >> 8 & 255);
    u64 best = ~0ull;
    for (int i = 0; i < 3; i++) {
        u64 t = svcGetSystemTick();
        spin(400000);
        t = svcGetSystemTick() - t;
        if (t < best) best = t;
    }
    old3ds_log("clock: loop %.0f us (268 MHz: 7518, 804 MHz: 2487)", (double)best * 1e6 / SYSCLOCK_ARM11);
    memory(s, sizeof s);
    old3ds_log("memory for a program: %ld KB; heap %lu KB, textures and sound %lu KB; %s", (long)(limit >> 10), envGetHeapSize() >> 10, envGetLinearHeapSize() >> 10, s);
}

void old3ds_begin(void) {
    LightLock_Init(&lock);
    begun = svcGetSystemTick();
    active = true;
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/katam", 0777);
    remove(BEFORE);
    rename(LOG, BEFORE);
    old3ds_log("The test on an Old 3DS. Milliseconds since the start; a step that has begun and is not done is where it stopped.");
    say_console();
    aptHook(&cookie, on_apt, NULL);
}

void old3ds_end(const char *how) {
    if (!active) return;
    aptUnhook(&cookie);
    old3ds_log("END: %s", how);
    active = false;
}

void old3ds_plain_page(const char *code, const char *text, const char *file) {
    old3ds_log("PAGE %s: %s", code, text);
    consoleInit(GFX_TOP, NULL);
    printf("\n\n  The test cannot go on.\n\n  Code %s\n\n  %s\n\n  Please send the file from the SD card:\n\n  /3ds/katam/%s\n\n  START: quit\n", code, text, file);
    for (;;) { // no aptMainLoop(): the caller may not be the main thread. Whoever comes here can only quit
        gspWaitForVBlank();
        input_scan();
        if (input_down() & KEY_START) return;
#ifdef AUTOTEST
        autotest_state(SCR_MESSAGE, false, 0, NULL);
        autotest_after_frame();
#endif
    }
}

#ifdef AUTOTEST
bool old3ds_pretend(const char *code) {
    char s[8] = "";
    FILE *f = fopen("sdmc:/3ds/katam/fail.txt", "r");
    if (!f) return false;
    if (fscanf(f, "%7s", s) != 1) s[0] = 0;
    fclose(f);
    return !strcmp(s, code);
}
#endif

// --- SD card ----------------------------------------------------------------------

static void read_in(const char *path, u8 *to, size_t piece) {
    size_t all = 0;
    double worst = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        old3ds_log("SD card: %s cannot be opened", path);
        return;
    }
    u64 start = svcGetSystemTick();
    while (all < 4u << 20 && ms_since(start) < 3000) {
        u64 a = svcGetSystemTick();
        ssize_t n = read(fd, to + all, piece);
        if (n <= 0) break;
        double ms = ms_since(a);
        if (ms > worst) worst = ms;
        all += (size_t)n;
    }
    double ms = ms_since(start);
    close(fd);
    old3ds_log("SD card, pieces of %u KB: %u KB in %.0f ms, %.2f MB a second; slowest piece %.0f ms", (unsigned)(piece >> 10), (unsigned)(all >> 10), ms,
               ms > 0 ? (double)all / 1048.576 / ms : 0, worst);
}

void old3ds_card_speed(const char *path, void *to) {
    read_in(path, to, 64 << 10);
    read_in(path, to, 1 << 20);
}

// --- Play ---------------------------------------------------------------------------

static struct {
    unsigned frames, refreshes, pictures, gaps, had_gaps;
    float cpu, worst_cpu, gpu;
    u64 since;
} play;
static char play_line[240];

static void play_write(void *arg) {
    (void)arg;
    write_line(play_line);
}

void old3ds_play_begin(void) {
    memset(&play, 0, sizeof play);
    play.since = svcGetSystemTick();
}

void old3ds_play(unsigned frames, unsigned refreshes, bool drawn, float cpu_ms, float gpu_ms, unsigned gaps, const char *picture) {
    play.frames += frames, play.refreshes += refreshes, play.pictures += drawn;
    play.cpu += cpu_ms, play.gpu += gpu_ms, play.gaps = gaps;
    if (cpu_ms > play.worst_cpu) play.worst_cpu = cpu_ms;
    double ms = ms_since(play.since);
    if (ms < 10000 || !play.pictures || !writer_idle()) return;
    float n = (float)play.pictures;
    snprintf(play_line, sizeof play_line, "play, %s: %.1f game frames and %.1f pictures a second; processor %.1f ms a picture, worst %.1f; graphics chip %.1f; sound gaps %u",
             picture, play.frames * 1000 / ms, play.pictures * 1000 / ms, play.cpu / n, play.worst_cpu, play.gpu / n, play.gaps - play.had_gaps);
    unsigned had = play.gaps;
    writer_run(play_write, NULL);
    old3ds_play_begin();
    play.had_gaps = had;
}

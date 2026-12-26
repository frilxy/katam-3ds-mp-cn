// The threads that load the ROM (source/console/romload.c), on a console or in the emulator.
// Reads 3ds/katam/katam.gba and 3ds/katam/other.gba, a ROM with a wrong byte in it. Result: 3ds/katam/romload.txt
#include "../source/console/romload.c"
#include "../source/sha1.h"
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DIR "sdmc:/3ds/katam/"
#define GOOD DIR "katam.gba"

static uint8_t *memory;
static bool given, prepare_ok;
uint8_t *gamemem_rom(size_t size) {
    if (given || size > ROM_SIZE_MAX) return NULL;
    return given = true, memory;
}
void gamemem_rom_free(uint8_t *p) { (void)p, given = false; }

static FILE *out;
static unsigned bad;
static void say(bool ok, const char *what) {
    if (!ok) bad++;
    fprintf(out, "%s %s\n", ok ? "ok  " : "FAIL", what);
}

static int prepares;
static bool prepare(void) {
    prepares++;
    svcSleepThread(30000000);
    return prepare_ok;
}

static void turn(void) { svcSleepThread(1000000); }
static bool part_right(int i) {
    const RomPart *p = &rom_plan.part[i];
    Sha1 s;
    uint8_t is[20];
    sha1_init(&s);
    for (int k = 0; k < p->count; k++) sha1_update(&s, romload_data() + p->range[k].at, p->range[k].size);
    sha1_final(&s, is);
    return !memcmp(is, p->sha1, sizeof is);
}

// To the end. The stages come in order, and what they promise is there.
static const RomLoad *to_the_end(bool good) {
    RomStage was = ROM_AT_NOTHING;
    bool ok = true;
    while (romload_busy()) {
        RomStage now = romload_stage();
        ok &= now >= was;
        if (now != was && now != ROM_AT_ALL)
            for (int i = 0; i < (int)now; i++) ok &= part_right(i);
        was = now;
        turn();
    }
    ok &= romload_stage() == ROM_AT_ALL && romload_other() == !good;
    const RomLoad *l = romload_result();
    say(ok && l && !romload_result(), "stages in order, one result");
    return l;
}

static void result(const char *what, const RomLoad *l, RomStatus want) {
    char line[200];
    snprintf(line, sizeof line, "%s: status %d, prepare %lu, open %lu, art %lu, sound %lu, read %lu, checked %lu ms; reading %lu, hashing %lu ms", what,
             l->read.status, l->prepare_ms, l->open_ms, l->art_ms, l->sound_ms, l->all_ms, l->checked_ms, l->read.read_us / 1000, l->read.hash_us / 1000);
    say(l->read.status == want, line);
}

static bool write_file(const char *name, size_t size) { // from what has been loaded
    FILE *f = fopen(name, "wb");
    bool ok = f && fwrite(memory, 1, size, f) == size;
    if (f) ok &= !fclose(f);
    return ok;
}

int main(void) {
    osSetSpeedupEnable(true);
    out = fopen(DIR "romload.txt", "w");
    memory = memalign(0x1000, ROM_SIZE_MAX);
    if (!out || !memory) return 1;
    say(!romload_result() && !romload_busy() && romload_stage() == ROM_AT_NOTHING, "nothing yet");
    romload_cancel();
    prepare_ok = true;
    for (int i = 0; i < 3; i++) {
        memset(memory, 0, ROM_SIZE_MAX);
        u64 t = clock_us();
        romload_start(GOOD, prepare);
        say(ms_since(t) < 20, "the start returns at once");
        const RomLoad *l = to_the_end(true);
        result("good ROM", l, ROM_OK);
        say(l->read.to == memory && l->opened && l->prepared && l->art_ms && l->art_ms < l->sound_ms && l->sound_ms < l->all_ms && l->all_ms <= l->checked_ms, "times in order");
        given = false; // as when the program lets go of it
    }
    // Paused at each stage: nothing goes on, and afterwards all is right.
    for (int s = 0; s < 3; s++) {
        romload_start(GOOD, prepare);
        while ((int)romload_stage() < s) turn();
        romload_pause(true);
        svcSleepThread(400000000);
        size_t front = __atomic_load_n(&load.read.front, __ATOMIC_ACQUIRE);
        svcSleepThread(300000000);
        say(front == __atomic_load_n(&load.read.front, __ATOMIC_ACQUIRE) && romload_busy(), "stands still while paused");
        romload_pause(false);
        result("after a pause", to_the_end(true), ROM_OK);
        given = false;
    }
    // Cancelled at every moment, also while paused, and started again at once.
    u32 worst = 0;
    for (int i = 0; i < 40; i++) {
        romload_start(GOOD, i % 3 ? prepare : NULL);
        svcSleepThread((s64)i * 7000000);
        if (i % 4 == 0) romload_pause(true);
        u64 t = clock_us();
        romload_cancel();
        u32 ms = ms_since(t);
        if (ms > worst) worst = ms;
        if (romload_busy() || romload_result()) say(false, "cancelled");
        given = false;
    }
    fprintf(out, "cancelled 40 times, longest wait %lu ms\n", worst);
    for (int i = 0; i < 4; i++) {
        romload_start(GOOD, NULL);
        romload_start(GOOD, NULL);
        while (romload_stage() < ROM_AT_ART) turn();
        romload_cancel();
        given = false;
    }
    prepare_ok = false, prepares = 0;
    romload_start(GOOD, prepare);
    const RomLoad *l = to_the_end(false);
    say(!l->prepared && !l->opened && l->read.status == ROM_UNREADABLE && prepares == 1 && !given, "prepare() has failed");
    prepare_ok = true;
    romload_start(DIR "none.gba", prepare);
    result("no file", to_the_end(false), ROM_MISSING);
    romload_start(DIR "other.gba", prepare);
    result("one wrong byte in the art", to_the_end(false), ROM_ALTERED);
    say(!given && !load.art_ms && !load.sound_ms, "its memory is given back, no stage reported");
    say(write_file(DIR "short.gba", 5 << 20), "test file written");
    romload_start(DIR "short.gba", prepare);
    result("5 MB of the ROM", to_the_end(false), ROM_WRONG_SIZE);
    remove(DIR "short.gba");
    fprintf(out, bad ? "%u FAILED\nEND\n" : "all passed\nEND\n", bad);
    fclose(out);
    osSetSpeedupEnable(false);
    return 0;
}

#include "romload.h"
#include "gamemem.h"
#include "platform.h"
#include <stdio.h>

static RomLoad load;
static const char *file;
static bool (*first)(void);
static Thread thread;
static s32 prio;
static int core;
static bool done; // atomic
static u64 begun;

static uint64_t clock_us(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000); }
static void nap(unsigned ms) { svcSleepThread((s64)ms * 1000000); }
static uint32_t ms_since(u64 us) { return (uint32_t)((clock_us() - us) / 1000); }

static void hash(void *arg) {
    (void)arg;
    rom_hash(&load.read);
}

static void work(void) {
    RomRead *r = &load.read;
    u64 at = clock_us();
    r->status = ROM_UNREADABLE;
    load.prepared = !first || first();
    load.prepare_ms = ms_since(at);
    if (!load.prepared || __atomic_load_n(&r->cancelled, __ATOMIC_ACQUIRE)) return;
    at = clock_us();
    r->status = rom_open(file, r);
    load.open_ms = ms_since(at);
    if (r->status != ROM_OK) return;
    r->to = gamemem_rom(r->size);
    if (!r->to) {
        rom_close(r);
        r->status = ROM_UNREADABLE;
        return;
    }
    load.opened = true;
    // Reading is mostly waiting, and this fills the time.
    Thread other = threadCreate(hash, NULL, 0x4000, prio + 1, core, false);
    rom_read(r);
    if (!other) rom_hash(r);
    else threadJoin(other, U64_MAX), threadFree(other);
    uint32_t before = (uint32_t)((r->start_us - begun) / 1000);
    load.art_ms = r->part_us[0] ? before + r->part_us[0] / 1000 : 0;
    load.sound_ms = r->part_us[1] ? before + r->part_us[1] / 1000 : 0;
    load.all_ms = r->all_us ? before + r->all_us / 1000 : 0;
    load.checked_ms = r->checked_us ? before + r->checked_us / 1000 : 0;
}

static void run(void *arg) {
    (void)arg;
    work();
    if (load.read.status != ROM_OK) __atomic_store_n(&load.read.other, true, __ATOMIC_RELEASE);
    __atomic_store_n(&done, true, __ATOMIC_RELEASE);
}

void romload_start(const char *path, bool (*prepare)(void)) {
    romload_cancel();
    load = (RomLoad){.read = {.fd = -1, .plan = &rom_plan, .clock_us = clock_us, .nap = nap}};
#ifdef AUTOTEST
    FILE *f = fopen("sdmc:/3ds/katam/slow.txt", "r"); // a slow card: ms per megabyte
    if (f) {
        if (fscanf(f, "%u", &load.read.slow_ms) != 1) load.read.slow_ms = 0;
        fclose(f);
    }
#endif
    file = path, first = prepare;
    begun = clock_us();
    prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    __atomic_store_n(&done, false, __ATOMIC_RELEASE);
    core = 2; // New 3DS extra core, if allowed
    if (platform_is_new3ds()) thread = threadCreate(run, NULL, 0x4000, prio, core, false);
    if (thread) return;
    core = -2, prio++; // else behind the menu
    thread = threadCreate(run, NULL, 0x4000, prio, core, false);
    if (!thread) run(NULL); // not beside the menu then
}

RomStage romload_stage(void) {
    if (__atomic_load_n(&done, __ATOMIC_ACQUIRE)) return ROM_AT_ALL;
    return thread ? __atomic_load_n(&load.read.stage, __ATOMIC_ACQUIRE) : ROM_AT_NOTHING;
}

const uint8_t *romload_data(void) { return load.read.to; }
size_t romload_size(void) { return load.read.size; }
int romload_percent(void) {
    size_t all = thread ? load.read.size : 0;
    return all ? (int)((uint64_t)__atomic_load_n(&load.read.front, __ATOMIC_ACQUIRE) * 100 / all) : 0;
}
bool romload_other(void) { return __atomic_load_n(&load.read.other, __ATOMIC_ACQUIRE); }
bool romload_busy(void) { return thread && !__atomic_load_n(&done, __ATOMIC_ACQUIRE); }
void romload_pause(bool paused) { __atomic_store_n(&load.read.paused, paused, __ATOMIC_RELEASE); }

const RomLoad *romload_result(void) {
    if (!__atomic_load_n(&done, __ATOMIC_ACQUIRE) && !thread) return NULL;
    if (thread) {
        threadJoin(thread, U64_MAX);
        threadFree(thread);
        thread = NULL;
    }
    __atomic_store_n(&done, false, __ATOMIC_RELEASE);
    if (load.read.status != ROM_OK && load.read.to) {
        gamemem_rom_free(load.read.to);
        load.read.to = NULL;
    }
    return &load;
}

void romload_cancel(void) {
    __atomic_store_n(&load.read.cancelled, true, __ATOMIC_RELEASE);
    romload_result();
}

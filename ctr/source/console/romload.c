#include "romload.h"
#include "gamemem.h"
#include <stdio.h>

static RomRead job;
static Thread thread;
static bool done; // atomic

static uint64_t clock_us(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000); }
static void nap(unsigned ms) { svcSleepThread((s64)ms * 1000000); }

static void run(void *arg) {
    (void)arg;
    rom_read(&job);
    __atomic_store_n(&done, true, __ATOMIC_RELEASE);
}

RomStatus romload_start(const char *path) {
    s32 prio = 0x30;
    romload_cancel();
    job = (RomRead){.clock_us = clock_us, .nap = nap};
    RomStatus why = rom_open(path, &job);
    if (why != ROM_OK) return why;
    job.to = gamemem_rom(job.size);
    if (job.to) {
#ifdef AUTOTEST
        FILE *f = fopen("sdmc:/3ds/katam/slow.txt", "r"); // a slow card: ms per megabyte
        if (f) {
            if (fscanf(f, "%u", &job.slow_ms) != 1) job.slow_ms = 0;
            fclose(f);
        }
#endif
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        __atomic_store_n(&done, false, __ATOMIC_RELEASE);
        thread = threadCreate(run, NULL, 0x4000, prio, 2, false); // New 3DS extra core, if allowed
        if (!thread) thread = threadCreate(run, NULL, 0x4000, prio + 1, -2, false); // else behind the menu
    }
    if (thread) return ROM_OK;
    if (job.to) gamemem_rom_free(job.to);
    rom_close(&job);
    return ROM_UNREADABLE;
}

bool romload_busy(void) { return thread && !__atomic_load_n(&done, __ATOMIC_ACQUIRE); }
void romload_pause(bool paused) { __atomic_store_n(&job.paused, paused, __ATOMIC_RELEASE); }

const RomRead *romload_result(void) {
    if (!thread) return NULL;
    threadJoin(thread, U64_MAX);
    threadFree(thread);
    thread = NULL;
    if (job.status != ROM_OK) {
        gamemem_rom_free(job.to);
        job.to = NULL;
    }
    return &job;
}

void romload_cancel(void) {
    __atomic_store_n(&job.cancelled, true, __ATOMIC_RELEASE);
    romload_result();
}

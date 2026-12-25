// Times the renderer on the machine it runs on. Meant to be called once from the 3DS app.
#pragma once
#include "ppu_capture.h"

#ifdef __cplusplus
extern "C" {
#endif

// Scenes made up in ppu_bench.c, roughly from light to heavy. Names, or NULL past the last.
const char *ppu_bench_scene(int i, PpuCapture *c, void *vram);

// real: a captured game frame (PpuPortCapture()), or NULL to time the made-up scenes only.
// ticks: a clock, for example svcGetSystemTick with SYSCLOCK_ARM11 ticks a second.
// say: prints one line, without a newline at the end.
// Needs about 370 KB of heap while it runs. Returns 0, or -1 if there was no memory.
int ppu_bench(const PpuCapture *real, uint64_t (*ticks)(void), double ticks_per_second,
              void (*say)(const char *line));

#ifdef __cplusplus
}
#endif

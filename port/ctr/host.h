// Internal seam of the 3DS host layer: app.c, guard.c, sound.c, host.s.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "global.h"

#define CTR_RATE 32731 // 548 samples in one GBA frame (59.7275 Hz)
#define CTR_BLOCK 548
#define CTR_SRAM_SIZE 0x8000u // the cartridge has 32 KB; the port maps 64

extern bool8 gCtrMix; // make sound in this frame. Not simulation state: set before every frame
// For comparing with the node build, which runs without a sound device. Set before app_init().
extern bool8 gCtrNoSoundDevice;
// For tests: if not 0, the unused stack is filled with this before every frame. The result must not
// depend on it.
extern u32 gCtrStackFill;

void ctr_call_on(void (*fn)(void), u32 *stack_top);
void ctr_copy32(void *dst, const void *src, u32 bytes);
u32 ctr_any_set(u32 address, u32 bytes);
void ctr_clear(u32 address, u32 bytes);

// Undoes writes through NULL. app_run_frame() ends with it, unless the switch is on: then the caller
// must do it. Only for the speed test, which times it on its own; app_init() turns the switch off.
void CtrCleanZeroPage(void);
extern bool8 gCtrZeroPageByHand;

void CtrRenderFrame(void); // app.c: PortRenderFrame() with a timer
u32 CtrTakeSound(const s16 **out); // sound.c
void CtrSoundReset(void);
extern u32 gCtrSoundTurns; // blocks made for the shell's menus since the reset, see menu_sound.c
// app_init() calls it. The call also makes the linker take menu_sound.c out of the library: the shell's
// references to it are weak and do not.
void CtrMenuSoundClose(void);
bool CtrRunning(void); // app.c: a game runs
struct AppPause;
bool CtrPause(struct AppPause *out); // pause.c
bool CtrPlaceRom(const u8 *rom, size_t size);
extern u32 gCtrPsgStart[4]; // sound.c; simulation state of this layer

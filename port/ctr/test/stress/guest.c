// What model.c calls in the console's game library. Stands in for the shell, the memory map and the diagnostics.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app.h"
#include "app_wide.h"
#include "video_conv.h"
#define CALL __attribute__((used, noinline))

bool gbamap_init(int r) { return true; }
const char *gbamap_error(void) { return ""; }
long gbamap_protect_rom(bool on) { return 0; }
bool gbamap_has_zero_page(void) { return false; }
void diag_timer_start(int t) {}
void diag_timer_stop(int t) {}
void diag_count(int c, int32_t v) {}
void diag_event(int e, int32_t a, int32_t b, const char *t) {}
void diag_second_stack(const void *b, uint32_t n) {}
static uint32_t tls[64];
void *__aeabi_read_tp(void) { return tls; }
static char heap[0x200000] __attribute__((aligned(4096)));
static size_t used;
void *_sbrk(ptrdiff_t n) { void *p = heap + used; used += (size_t)n; return p; }

extern uint8_t sub_080551FC(void *, uint16_t, uint8_t, uint8_t); // the game's own warp

CALL int guest_init(int slot, int seed, int mask, const uint32_t *save) {
    static char err[100];
    AppInit in = {0};
    in.rom = (void *)0x08000000, in.rom_size = 0x1000000;
    in.sram = (const uint8_t *)save[0], in.sram_size = save[1];
    in.online = mask != 0, in.player_mask = (uint8_t)mask, in.local_slot = (uint8_t)slot, in.seed = (uint32_t)seed;
    return app_init(&in, err, sizeof err);
}
CALL int guest_warp(int slot, int room, int x, int y) { return sub_080551FC((void *)(uintptr_t)(0x02020EE0 + slot * 0x1A8), (uint16_t)room, (uint8_t)x, (uint8_t)y); }
CALL void guest_frame(const uint16_t *k, int cpu, int flags) { app_run_frame(k, (uint8_t)cpu, (uint32_t)flags); }
// As video_upload_picture() without the graphics chip.
CALL void guest_convert(void) {
    static uint16_t texture[512 * 256] __attribute__((aligned(128)));
    AppPicture p;
    app_picture(&p);
    if (p.colours == APP_RGBX5551) { if (p.width > 240) video_order_wide(p.pixels, p.stride, texture); else video_order(p.pixels, p.stride, texture); }
    else if (p.width > 240) video_tile_wide(p.pixels, p.width, p.height, p.stride, texture);
    else video_tile(p.pixels, texture);
}
CALL void guest_save(void *p) { app_state_save_again(p); }
CALL void guest_load(const void *p) { app_state_load(p); }
uint64_t KatamStateHash(uint32_t *); CALL void guest_hash(uint64_t *to, uint32_t *r) { static uint32_t x[16]; *to = KatamStateHash(r ? r : x); }
CALL void guest_wide(int on) { app_wide_set(on); }
__attribute__((naked, used)) void guest_entry(void) { __asm__("b guest_entry"); }
void *const keep[] __attribute__((used)) = {guest_init, guest_warp, guest_frame, guest_convert, guest_save, guest_load, guest_hash, guest_wide, guest_entry};

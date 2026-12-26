// The seam between the console shell and the game.
//
// The shell owns the screen, sound output, buttons, files and network. The game
// owns everything that is simulated. No 3DS header is needed on either side.
// app_stub.c is a stand-in that implements all of this; the real port replaces
// that one file.
//
// Rules the game must keep, because rollback depends on them:
//  - app_run_frame() depends only on the state and its arguments. No clock,
//    no buttons read directly, no uninitialised memory.
//  - Picture, sound and player positions are outputs. They are never read back
//    by the simulation and are not part of the saved state.
//  - Everything here is called from one thread.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APP_PLAYERS 4
#define APP_FB_W 240
#define APP_FB_H 160
#define APP_KEYS_MASK 0x3FF // GBA KEYINPUT order, 1 = pressed: A B Sel Start R L U D RB LB

enum {
    APP_NO_VIDEO = 1, // skip drawing: replayed or caught-up frame
    APP_NO_AUDIO = 2, // produce no samples: replayed frame
};

typedef struct {
    const uint8_t *rom; // stays valid and unchanged until app_exit(). NULL only for the stub
    size_t rom_size;
    const uint8_t *sram; // copied by app_init(). NULL = no save yet
    size_t sram_size;    // app_sram_size() when sram is set
    uint32_t seed;       // same on every console in one game
    uint8_t player_mask; // bit s = slot s is a person
    uint8_t local_slot;  // whose view to draw
    bool online;
} AppInit;

typedef struct {
    int16_t x, y; // GBA pixels: middle of the head, top of the sprite. May be off the picture
    bool visible; // in the room the local player sees
} AppPlayerPos;

#ifdef REAL_GAME // what only the test pattern needs is then not compiled
#define app_is_stub false
#else
extern const bool app_is_stub; // true: no ROM needed
#endif
extern const char app_name[];

// On failure returns false and puts one readable sentence in err.
bool app_init(const AppInit *init, char *err, size_t err_size);
void app_exit(void);

// Advance one GBA frame. keys: one word per slot. cpu_mask: bit s = CPU controls slot s.
void app_run_frame(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags);

// Outputs of the last app_run_frame().
const uint16_t *app_framebuffer(void); // 240x160 BGR555 (GBA order, red low), 4-byte aligned, no padding
size_t app_audio(const int16_t **stereo); // count of L/R pairs; 0 after APP_NO_AUDIO
bool app_player_pos(int slot, AppPlayerPos *out);

uint32_t app_audio_rate(void); // Hz in GBA time, constant while running

// Cartridge save memory as the game sees it now.
size_t app_sram_size(void); // valid before app_init()
const uint8_t *app_sram(void);
// Differs from the last frame's if the save memory does, also after app_state_load(). Weak: NULL in older game libraries.
uint32_t app_sram_version(void) __attribute__((weak));
// Online: the game has reached its end and only its own menus would follow. Part of the state, so it can be rolled back.
bool app_session_over(void) __attribute__((weak));

// Whole simulation state, for rollback. The size is constant after app_init().
size_t app_state_size(void);
void app_state_save(void *dst);
void app_state_load(const void *src);
uint64_t app_state_hash(void); // leaves out anything that may differ per console (camera, local view)

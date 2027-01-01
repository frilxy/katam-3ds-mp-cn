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
#define APP_OWN_COLOUR 0xFF // of a Kirby: the one that its slot has without a spray paint
#define APP_TREASURES 36    // bytes of what a save has unlocked, as the game keeps it
#define APP_HASH_PARTS 12   // of the state, each with a checksum of its own: KATAM_HASH_REGIONS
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
    bool one_file; // offline: sram holds one game, in its first file. Begins behind the page with the files, and is over
                   // (app_session_over) when the game would go back there or to the title screen
    const uint8_t *colour; // online: of the Kirby in each slot, 0..23 as in port/core/paints.h, or APP_OWN_COLOUR. NULL: their own
    const uint8_t *treasures; // offline: only the collection room, with these APP_TREASURES. It is for local_slot, who has
                              // colour[local_slot], and over (app_session_over) when the player leaves it. See app_room_colour()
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

// On failure returns false and puts one readable sentence in err.
bool app_init(const AppInit *init, char *err, size_t err_size);
void app_exit(void);

// Advance one GBA frame. keys: one word per slot. cpu_mask: bit s = CPU controls slot s.
void app_run_frame(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags);

// Outputs of the last app_run_frame().
const uint16_t *app_framebuffer(void); // 240x160, 4-byte aligned, no padding. Its colours: app_picture()
size_t app_audio(const int16_t **stereo); // count of L/R pairs; 0 after APP_NO_AUDIO
bool app_player_pos(int slot, AppPlayerPos *out);

// Online: a pause screen that somebody else has opened is in the last drawn frame. Read from the state of that frame,
// so it is the same on every console and right again after a rollback. Weak: NULL in older game libraries.
typedef enum { APP_PAUSE_AREA, APP_PAUSE_WORLD, APP_PAUSE_HELP } AppPausePage;
typedef struct AppPause {
    uint8_t who;        // slot that pressed START
    uint8_t page;       // AppPausePage. Not an enum here: see AppPicture
    uint8_t colour;     // of that Kirby, as the game counts them
    uint8_t white;      // 0..31: how far the page has faded to white
    uint16_t ink, edge; // of its letters, in the GBA's order, as they are in this frame
} AppPause;
bool app_pause(AppPause *out) __attribute__((weak)); // false: nothing to say

// Help shows the local player's ability even when somebody else paused.
// Returns its index and the current (faded) GBA palette, or -1 off the card.
int app_help(uint16_t palette[16]) __attribute__((weak));

uint32_t app_audio_rate(void); // Hz in GBA time, constant while running

// Cartridge save memory as the game sees it now.
size_t app_sram_size(void); // valid before app_init()
const uint8_t *app_sram(void);
// Differs from the last frame's if the save memory does, also after app_state_load(). Weak: NULL in older game libraries.
uint32_t app_sram_version(void) __attribute__((weak));
// Online: the game has reached its end and only its own menus would follow. Part of the state, so it can be rolled back.
bool app_session_over(void) __attribute__((weak));
// In the collection room: the colour that was chosen last. Weak: a game library without it has no such room either.
uint8_t app_room_colour(void) __attribute__((weak));

// Whole simulation state, for rollback. The size is constant after app_init().
size_t app_state_size(void);
void app_state_save(void *dst); // whole, whatever dst holds
// Shorter, for a ring: dst is all zero or holds what one of the two wrote there last. Only app_state_load() can read it.
void app_state_save_again(void *dst);
void app_state_load(const void *src);
uint64_t app_state_hash(void); // leaves out anything that may differ per console (camera, local view)

// Music and sounds for the menus, from the ROM. Uses the game's own sound driver and memory: only before
// app_init() and after app_exit(), and never at the same time as another function above. One thread at a time.
typedef enum { MENU_MUSIC, MENU_CURSOR, MENU_OK, MENU_BACK, MENU_ERROR, MENU_JOIN, MENU_START, MENU_SPRAY, MENU_SOUNDS } MenuSound;
bool app_menu_sound_begin(const uint8_t *rom, size_t rom_size) __attribute__((weak)); // false: there is none
void app_menu_sound_play(MenuSound s) __attribute__((weak)); // from its start; what played before is cut off
// The next game frame of it, as app_audio(), at app_audio_rate(). 0: the sound is over. The music never is.
size_t app_menu_sound_block(const int16_t **pcm) __attribute__((weak));
void app_menu_sound_end(void) __attribute__((weak));

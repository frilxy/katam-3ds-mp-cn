// The seam between the console shell and multiplayer. net_fake.c implements it
// offline for tests, net_real.c connects it to ../../net. Nothing here blocks,
// except a second nif_leave(), see there.
#pragma once
#include "app.h"

#define NIF_TAG_MAX 12
#define NIF_ROLLBACK_MAX 12

typedef enum {
    NIF_OFF,        // no session
    NIF_CONNECTING, // waiting for the server to answer
    NIF_LOBBY,
    NIF_STARTING, // save being shared
    NIF_PLAYING,
    NIF_ERROR, // ended; see nif_last_error(). nif_leave() returns to NIF_OFF
} NifState;

typedef struct {
    uint8_t ip[4]; // a.b.c.d in reading order
    uint16_t port;
    char tag[NIF_TAG_MAX + 1];
    uint8_t rom_sha1[20];
    uint8_t build_id[16];
} NifConnect;

typedef struct {
    bool present;
    char tag[NIF_TAG_MAX + 1];
    int ping_ms; // -1 = unknown. Protocol v1 only lets a client measure its own
} NifPlayer;

typedef struct {
    NifPlayer player[APP_PLAYERS];
    int local_slot, leader_slot; // -1 = not known. While playing: whose save it is
    bool can_start; // this console may press Start now
    int start_percent; // NIF_STARTING: save transfer, 0..100
} NifLobby;

typedef struct { // valid once NIF_PLAYING
    uint32_t seed;
    uint8_t player_mask;
    int local_slot;
    const uint8_t *save; // the leader's save, valid until nif_leave()
    size_t save_len;
} NifStart;

typedef struct {
    uint32_t frame;     // frames simulated so far
    uint32_t confirmed; // state after this many frames can no longer change
    int rollback_last, rollback_max; // frames replayed: last time, and most so far
    uint32_t rollbacks, replayed;    // totals
    uint32_t stalls;  // frames spent waiting for a remote input
    uint32_t desyncs;
    int ping_ms;
    int speed_ppm; // speed correction the netcode wants; + = run faster
    bool redrawn; // the last nif_advance() waited, but drew a corrected picture
    uint8_t cpu_mask; // slots nobody plays, or no longer
} NifStats;

// What rollback needs from the game. These are the app_* functions.
typedef struct {
    void (*run)(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags);
    size_t (*state_size)(void);
    void (*state_save)(void *dst);
    void (*state_load)(const void *src);
    uint64_t (*state_hash)(void);
} NifGame;

// The shell brings the console's socket service up before nif_connect() and
// takes it down after nif_leave(), once nif_closing() is false.
const char *nif_missing(void); // NULL, or why this build cannot play online
bool nif_connect(const NifConnect *c, uint64_t now_ms); // false: NIF_ERROR is set
// Safe in any state. The goodbye goes out during nif_poll(), within 40 ms, or 640 ms if
// the server never answered. A second call waits for it.
void nif_leave(void);
bool nif_closing(void); // a goodbye is still on its way: keep polling, and keep the network up
void nif_poll(uint64_t now_ms); // receive and send; every frame, including menus
NifState nif_state(void);
void nif_lobby(NifLobby *out);
bool nif_request_start(const uint8_t *save, size_t len); // copied
bool nif_start_info(NifStart *out);
// Once NIF_PLAYING: the same on every console, different for every session. 0 = not known.
uint32_t nif_game_id(void) __attribute__((weak));
const char *nif_last_error(void); // one readable sentence, never NULL
const char *nif_notice(void); // something the player should know that ends nothing; once, else NULL

// Run one local frame: apply local_keys at once, roll back and replay if needed
// (with APP_NO_VIDEO | APP_NO_AUDIO), then run the new frame with `flags`.
// Returns false without running it if the rollback limit is reached.
bool nif_advance(uint16_t local_keys, uint32_t flags, const NifGame *game);
void nif_stats(NifStats *out);

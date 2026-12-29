// The seam between the console shell and multiplayer. net_fake.c implements it
// offline for tests, net_real.c connects it to ../../net. Nothing here blocks,
// except a second nif_leave(), see there.
#pragma once
#include "app.h"

#define NIF_TAG_MAX 12
#define NIF_ROLLBACK_MAX 12
#define NIF_TREASURES 36    // the game's gTreasures, byte for byte
#define NIF_OWN_COLOUR 0xFF // the slot's own
#define NIF_SAVE_PAINTS 14  // colours 0..13: the game's spray paints, found in the save
#define NIF_PAINTS 24       // all colours; 14..23 are there from the start, for everybody, also without a save

typedef enum {
    NIF_OFF,        // no session
    NIF_CONNECTING, // waiting for the server to answer
    NIF_LOBBY,
    NIF_STARTING, // save being shared
    NIF_PLAYING,
    NIF_ERROR, // ended; see nif_last_error(). nif_leave() returns to NIF_OFF
} NifState;

typedef enum {
    NIF_INTERNET,   // to the server at ip and port
    NIF_LOCAL_HOST, // local wireless: this console opens the game and does the server's part
    NIF_LOCAL_JOIN, // local wireless: into the game near_id
} NifWay;

typedef struct {
    uint8_t ip[4]; // a.b.c.d in reading order. Only for NIF_INTERNET, like the port
    uint16_t port;
    NifWay way;
    uint32_t near_id;     // NIF_LOCAL_JOIN: NifNear.id of the chosen game
    uint8_t max_rollback; // frames this console can go back in time, 1..12; 0 = NIF_ROLLBACK_MAX
    uint8_t told_rollback; // the limit that the others plan with, 0 = max_rollback. Lower: they run ahead as if this console could do no more
    char tag[NIF_TAG_MAX + 1];
    uint8_t rom_sha1[20];
    uint8_t build_id[16];
} NifConnect;

typedef enum { NIF_HERE, NIF_LEFT, NIF_LOST } NifGone;

typedef struct {
    bool present;
    char tag[NIF_TAG_MAX + 1];
    int ping_ms; // round trip between this player and the server or hosting console; -1 = not known yet, or a CPU player
    NifGone gone; // while playing: this player's Kirby is a CPU now (as in NifStats.cpu_mask), and why. LOST: not on purpose
    uint8_t colour;       // 0..NIF_PAINTS - 1 or NIF_OWN_COLOUR. In the lobby what the treasures allow now, while playing the one from NifStart
    uint8_t colour_picks; // goes up by one, round and round, when this player picks another colour. It stays if the treasures change the
                          // colour or somebody joins. Compare with the last value for the same slot, not with 0
} NifPlayer;

typedef struct {
    NifPlayer player[APP_PLAYERS];
    int local_slot, leader_slot; // -1 = not known. While playing: whose save it is
    bool can_start; // this console may press Start now
    int start_percent; // NIF_STARTING: save transfer, 0..100
    bool has_treasures; // false: the host has chosen no save, which is not the same as 36 zeros
    uint8_t treasures[NIF_TREASURES]; // of the host's save
} NifLobby;

typedef struct { // valid once NIF_PLAYING
    uint32_t seed;
    uint8_t player_mask;
    int local_slot;
    const uint8_t *save; // the leader's save, valid until nif_leave()
    size_t save_len;
    uint8_t max_rollback[APP_PLAYERS]; // everybody's limit as told to the others, 0 where nobody plays
    uint8_t colour[APP_PLAYERS]; // 0..NIF_PAINTS - 1 or NIF_OWN_COLOUR, the same on every console. Only these count for the game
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
    int waits_for; // slot whose inputs are the oldest, so whom the game waits for if it stands; -1 = nobody
    int silent_ms; // above about 1000: this console's own connection is dead, in at least one direction. 0 if not playing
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
// What this console chooses in the lobby, from nif_connect() on; without effect in a game. Both may be called every frame:
// only a change is sent, at once, and repeated until it has arrived. nif_connect() forgets them.
void nif_set_treasures(const uint8_t *treasures); // of the save that this console would host with, NULL = none chosen. Counts while it is the host
void nif_set_colour(uint8_t colour); // 0..NIF_PAINTS - 1 or NIF_OWN_COLOUR. Remembered as a wish: shown whenever the host's save has that
                                     // paint, 14 and up always
bool nif_request_start(const uint8_t *save, size_t len); // copied
bool nif_start_info(NifStart *out);
const char *nif_last_error(void); // one readable sentence, never NULL
const char *nif_notice(void); // something the player should know that ends nothing; once, else NULL

// Run one local frame: apply local_keys at once, roll back and replay if needed
// (with APP_NO_VIDEO | APP_NO_AUDIO), then run the new frame with `flags`.
// Returns false without running it if the rollback limit is reached.
bool nif_advance(uint16_t local_keys, uint32_t flags, const NifGame *game);
// Between nif_poll() and nif_advance(): how many frames that nif_advance() will replay before the new one. Exact.
int nif_replay_due(void);
// Between nif_poll() and nif_advance(): nif_advance() would run no frame, because the others' inputs are missing.
// Asking costs nothing and counts nothing, so a caller may poll and ask again within the same refresh.
bool nif_must_wait(void);
void nif_stats(NifStats *out);

// --- Games nearby, over local wireless --------------------------------------
// This takes the wireless hardware: the shell has closed its sockets (session, debug link) before each of these
// and before a local nif_connect(). They may be used again once nif_scan_stop() or nif_leave() was called and
// nif_closing() is false.
#define NIF_NEAR_MAX 5
typedef enum { NIF_NEAR_FITS, NIF_NEAR_ROM, NIF_NEAR_BUILD, NIF_NEAR_FULL, NIF_NEAR_STARTED } NifNearFit;
typedef struct {
    uint32_t id;               // the same for as long as the game is there, never 0
    char tag[NIF_TAG_MAX + 1]; // the host's
    uint8_t players;           // in it now
    NifNearFit fit;            // or why this console cannot join
} NifNear;

const char *nif_local_missing(void); // NULL, or why this build or console cannot play over local wireless
const char *nif_scan_start(const uint8_t rom_sha1[20], const uint8_t build_id[16]); // NULL, or one sentence. Does not wait
void nif_scan_stop(void); // also before nif_connect(NIF_LOCAL_JOIN), which may use what the scan found
int nif_scan_list(NifNear out[NIF_NEAR_MAX]); // the newest list, in a steady order; -1 = the first look around is still running

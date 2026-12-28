// Consoles in one room, for tests on the computer: each process is one console, the air is memory they share.
#pragma once
#include "../source/console/uds_sys.h"

enum { AIR_CONSOLES = 6, AIR_FRAMES = 64, AIR_BUFFER = 0x2E30 };
typedef struct {
    uint32_t len;
    uint16_t from;
    uint64_t due; // us
    uint8_t data[1478];
} AirFrame;
typedef struct {
    int lock; // atomic
    struct {
        bool up, blocked;
        uint8_t kind, max, appdata[USYS_APPDATA_MAX];
        size_t len;
        uint32_t number;
        uint16_t mask;
    } net[AIR_CONSOLES]; // by the console that hosts it
    struct {
        int in;          // the network it is in, -1 none
        uint16_t node;
        int changed;     // atomic
        unsigned w, r, bytes;
        AirFrame q[AIR_FRAMES];
    } con[AIR_CONSOLES];
    uint32_t networks;
    // how the air is
    uint32_t loss_ppm, twice_ppm, damage_ppm, delay_us, jitter_us;
    uint32_t down_ppm;          // lost on the way from the host, besides loss_ppm
    uint32_t late_ppm, late_us; // these frames take so much longer, and those behind them wait
    uint32_t overflowed;
} Air;
extern Air *air;
extern int fake_me; // which console this process is

void fake_air(void);        // before fork()
void fake_like_consoles(void); // the air as it was measured between a New and an Old 3DS side by side
void fake_vanish(int console); // out of reach, without a goodbye. Also when its process was killed

// What goes wrong on this console
extern struct FakeTrouble {
    int32_t init, scan, create, connect, pull, send; // this result instead
    bool prepare, no_thread, no_radio; // the last one: only no memory for the thread that sends and fetches
    uint32_t slow_ms;   // every call that may take long
    int32_t hang_join;  // the thread does not come to an end
} trouble;
// How long the calls take on this console, us. All 0 at first
typedef struct {
    uint32_t send, pull, empty;
    uint32_t rare_ppm, rare; // rare: instead, now and then
    // The same numbers in every run, however busy the computer is: for who reads usys_ticks() right before and right after a call
    // it takes just as long as this says, and of each kind every so many-th one is a rare one, or the worst.
    bool exact;
    uint32_t rare_each, worst_each, worst;
} FakeCost;
extern FakeCost cost;
extern const FakeCost cost_new, cost_old; // measured on a New and on an Old 3DS
// What was called
extern struct FakeCalls { int inits, exits, scans, creates, connects, closes, threads; } calls;
extern int fake_on; // the service is claimed
// Beside the thread of uds_link.c the game itself must not send or fetch: it would wait. True: beside the one of uds_measure.c neither
extern bool fake_beside;

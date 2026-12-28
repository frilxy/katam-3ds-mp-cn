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
    uint32_t overflowed;
} Air;
extern Air *air;
extern int fake_me; // which console this process is

void fake_air(void);        // before fork()
void fake_vanish(int console); // out of reach, without a goodbye. Also when its process was killed

// What goes wrong on this console
extern struct FakeTrouble {
    int32_t init, scan, create, connect, pull, send; // this result instead
    bool prepare, no_thread;
    uint32_t slow_ms;   // every call that may take long
    int32_t hang_join;  // the thread does not come to an end
} trouble;
// What was called
extern struct FakeCalls { int inits, exits, scans, creates, connects, closes, threads; } calls;
extern int fake_on; // the service is claimed

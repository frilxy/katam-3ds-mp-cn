// Speed test: how many frames can be rolled back and replayed within one refresh?
//
// It runs one short piece per call of speedtest_step(), so the screen keeps
// moving, and takes about a minute. The rollbacks repeat the busiest moment of 30
// seconds of scripted play. The game's state is put back afterwards and nothing
// is ever handed to the save writer.
//
// While it runs, nothing else may call app.h.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SPEED_LIMIT_MS 16.74 // one refresh of the 3DS
#define SPEED_SCENES 7

typedef struct {
    uint64_t (*ticks)(void);
    double ticks_per_ms;
    bool emulator;                     // times mean nothing: the results say so
    void (*write)(const char *line);   // one report line, on the card before it returns. May be NULL
    bool (*hardware)(int step);        // one check of the console, reported with speedtest_say(). False: no more. May be NULL
    int scenes;                        // busy places for a game of its own, 0 to SPEED_SCENES
    bool (*scene)(int i);              // takes everybody there. Called before each frame until it returns true
    void (*picture)(const uint16_t *); // hands a drawn frame to the screen; counts as part of the frame. May be NULL
    bool (*renderer)(void);            // times the renderer on the frame drawn last. False: not available. May be NULL
} SpeedHost;

typedef struct {
    const uint8_t *rom; // for a game of its own, if none is running
    size_t rom_size;
    bool game_running;  // app_init() was called: test from here and return here
    uint8_t cpu_mask;   // of the running game
    bool online;        // in a session: refused
} SpeedGame;

// NULL, or a readable reason why it cannot start. *host is copied.
const char *speedtest_start(const SpeedHost *host, const SpeedGame *game);
bool speedtest_step(void); // false once it is over: finished, failed or cancelled
void speedtest_cancel(void); // puts everything back; the results so far stay readable
bool speedtest_running(void);
float speedtest_progress(void); // 0 to 1
const char *speedtest_stage(void); // what it is doing, a few words

// Results for the screen, the verdict first. A tab separates a name from its numbers.
#define SPEED_LINES 15
int speedtest_line_count(void);
const char *speedtest_line(int i);

// For SpeedHost.hardware and .renderer: a report line; `shown` puts it among the results too.
void speedtest_say(bool shown, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

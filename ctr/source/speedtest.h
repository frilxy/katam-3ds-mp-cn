// Speed test: how many frames can be rolled back and replayed within one refresh?
// Rollbacks are done in the order and with the numbers of net/rollback.h.
//
// It runs one short piece per call of speedtest_step(), so the screen keeps
// moving, and takes about a minute, two at most. The rollbacks repeat the
// busiest moment of 30 seconds of scripted play, once for the classic view and once
// for the wide one. Then come the heavy scenes, each with numbers of its own. The game's
// state is put back afterwards and nothing is ever handed to the save writer.
//
// SpeedGame.old: the console was slowed down to an Old 3DS, or is one. Shorter rollbacks too, and each of them also
// without the picture of the new frame, which is how the game works there. Those decide.
//
// While it runs, nothing else may call app.h.
#pragma once
#include "app_wide.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SPEED_LIMIT_MS 16.74 // one refresh of the 3DS
#define SPEED_SCENES 7
#define SPEED_HEAVY 3
#define SPEED_ZERO_US 20 // more than this for one check of address 0 is reported as too slow

typedef struct {
    uint64_t (*ticks)(void);
    double ticks_per_ms;
    bool emulator;                     // times mean nothing: the results say so
    void (*write)(const char *line);   // one report line, on the card before it returns. May be NULL
    bool (*hardware)(int step);        // one check of the console, reported with speedtest_say(). False: no more. May be NULL
    int scenes;                        // busy places for a game of its own, 0 to SPEED_SCENES
    bool (*scene)(int i);              // takes everybody there. Called before each frame until it returns true
    int heavy;                         // how many of heavy_name are there. scene(SPEED_SCENES + i) goes to them
    const char *heavy_name[SPEED_HEAVY]; // up to 10 letters
    void (*picture)(const AppPicture *); // converts a drawn frame for the screen; counts as part of the frame. May be NULL
    void (*settle)(void);              // waits until the graphics chip is done with picture(). Never timed: in play nobody waits. May be NULL
    void (*keep_caches)(bool on);      // picture() then writes back only the picture, not all memory, which empties the caches. May be NULL
    void (*picture_ticks)(uint32_t *convert, uint32_t *flush); // of the last picture(). May be NULL
    void (*wide_set)(bool on);         // app_wide_set() and app_picture(). NULL: a library without the wide view
    void (*get_picture)(AppPicture *);
    void (*glide_set)(bool on);        // PpuGlideSet(). NULL: a library without gliding
    void (*misplace)(void);            // moves the other players a little; the state is thrown away afterwards
    bool (*gliding)(void);             // was somebody drawn away from his place in the frame drawn last?
    // The check of the page at address 0 that follows every simulated frame. NULL: this build has none.
    void (*zero_check)(void);
    void (*zero_by_hand)(bool);        // true: app_run_frame() leaves the check out
    // From share_begin() on each wide picture is drawn twice, by one core and by two. shared(): how long that took for the
    // last one, or false. share_end() is false if one of them did not look the same. NULL: not in this build.
    bool (*share_begin)(void);
    bool (*shared)(uint32_t *alone, uint32_t *both);
    bool (*share_end)(void);
    bool (*renderer)(void);            // times the renderer on the frame drawn last. False: not available. May be NULL
} SpeedHost;

typedef struct {
    const uint8_t *rom; // for a game of its own, if none is running
    size_t rom_size;
    bool game_running;  // app_init() was called: test from here and return here
    uint8_t cpu_mask;   // of the running game
    bool online;        // in a session: refused
    bool wide;          // the setting: app_wide_set() gets this value at the end
    bool old;           // as an Old 3DS. The host does the slowing down
    bool real;          // with old: it is one
} SpeedGame;

// NULL, or a readable reason why it cannot start. *host is copied.
const char *speedtest_start(const SpeedHost *host, const SpeedGame *game);
bool speedtest_step(void); // false once it is over: finished, failed or cancelled
void speedtest_cancel(void); // puts everything back; the results so far stay readable
bool speedtest_running(void);
float speedtest_progress(void); // 0 to 1
const char *speedtest_stage(void); // what it is doing, a few words

// Results for the screen: the verdicts, the table, the rest. A tab separates a name from its numbers.
#define SPEED_LINES 60
int speedtest_line_count(void);
const char *speedtest_line(int i);

// For SpeedHost.hardware, .share_begin and .renderer: a report line; `shown` puts it among the results too.
void speedtest_say(bool shown, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

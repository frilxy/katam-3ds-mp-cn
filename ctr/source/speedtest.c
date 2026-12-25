#include "speedtest.h"
#include "app.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEPTHS 3
static const int depth_of[DEPTHS] = {8, 12, 16};
#define RING 16           // snapshots of the deepest rollback
#define BLOCK (RING + 1)  // its replayed frames and the new one
#define ARRIVE (BLOCK * 5) // the first frames of a scene: loading and fading in
#define SCENE_FRAMES (BLOCK * 15)
#define PLAY_FRAMES (SCENE_FRAMES * SPEED_SCENES) // 30 seconds
#define SAMPLES PLAY_FRAMES // the largest number of samples of one kind
#define PART_ROUNDS 100
#define ROLL_ROUNDS 200
#define SCENE_BUDGET_MS 2500 // a slow machine gets fewer samples, not a longer test
#define PART_BUDGET_MS 4000
#define ROLL_BUDGET_MS 10000 // for each depth
#define SLICE_MS 11       // work per step while playing, so that the screen stays smooth
#define REPLAY (APP_NO_VIDEO | APP_NO_AUDIO)

typedef enum { ST_OFF, ST_HARDWARE, ST_BEGIN, ST_PLAY, ST_PARTS, ST_ROLL, ST_RENDERER, ST_FINISH } Stage;

typedef struct { double avg, p99, worst; int n; } Stats;
typedef struct { uint32_t t[SAMPLES]; int n; } Samples;
enum { S_FRAME, S_REPLAY, S_SAVE, S_LOAD, S_CHECK, S_ROLL, S_KINDS }; // S_ROLL is used by one depth at a time

static struct {
    SpeedHost host;
    SpeedGame game;
    Stage stage;
    int at;            // step or round within the stage
    uint64_t began;    // of the stage
    bool in_game;      // app.h has a game: the running one or our own
    size_t state;      // size of a snapshot, rounded up
    uint8_t *pool, *original, *block, *busiest, *ring[RING];
    uint32_t block_frame, busiest_frame, frame; // frame counts scripted frames
    uint64_t block_ticks, block_longest, busiest_ticks;
    bool have_busiest;
    int busiest_scene;
    int scene, scene_at; // which, and its frame
    bool there;          // the scene was reached
    uint64_t scene_began;
    uint64_t hash[DEPTHS];
    uint64_t original_hash;
    bool same;
    Samples s[S_KINDS];
    Stats roll[DEPTHS];
    char line[SPEED_LINES][64];
    int lines;
} t;

// --- Report -----------------------------------------------------------------

static void report(const char *s) {
    if (t.host.write) t.host.write(s);
}

static void show(const char *s) {
    if (t.lines < SPEED_LINES) snprintf(t.line[t.lines++], sizeof t.line[0], "%.63s", s);
}

void speedtest_say(bool shown, const char *fmt, ...) {
    char s[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    report(s);
    if (shown) show(s);
}

int speedtest_line_count(void) { return t.lines; }
const char *speedtest_line(int i) { return i >= 0 && i < t.lines ? t.line[i] : ""; }

// --- Samples ----------------------------------------------------------------

static double ms(uint64_t ticks) { return (double)ticks / t.host.ticks_per_ms; }

static void add(int kind, uint64_t ticks) {
    Samples *s = &t.s[kind];
    if (s->n < SAMPLES) s->t[s->n++] = ticks > UINT32_MAX ? UINT32_MAX : (uint32_t)ticks;
}

static int ascending(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static Stats stats(int kind) { // sorts the samples
    Samples *s = &t.s[kind];
    Stats r = {.n = s->n};
    double sum = 0;
    if (!s->n) return r;
    qsort(s->t, (size_t)s->n, sizeof s->t[0], ascending);
    for (int i = 0; i < s->n; i++) sum += s->t[i];
    r.avg = sum / s->n / t.host.ticks_per_ms;
    r.p99 = ms(s->t[(s->n * 99 + 99) / 100 - 1]); // 99 of 100 samples are no larger
    r.worst = ms(s->t[s->n - 1]);
    return r;
}

static Stats say_stats(bool shown, const char *what, int kind) {
    Stats r = stats(kind);
    char s[64];
    snprintf(s, sizeof s, "%s\t%.2f / %.2f / %.2f", what, r.avg, r.p99, r.worst);
    if (shown) show(s);
    speedtest_say(false, "%-15s%6.2f / %.2f / %.2f ms, %d samples", what, r.avg, r.p99, r.worst, r.n);
    return r;
}

// --- The game ---------------------------------------------------------------

// Buttons for one slot: walks, jumps, inhales and flies about. Depends only on the
// frame and the slot, so a replay presses the same buttons again.
static uint16_t script(uint32_t frame, int slot) {
    static const uint16_t way[8] = {0x10, 0x10, 0x10, 0x20, 0x20, 0x90, 0x50, 0x10};
    static const uint16_t action[8] = {0, 1, 1, 2, 2, 1, 0, 3};
    uint32_t x = (frame / 24 + 1) * 2654435761u ^ (uint32_t)(slot + 1) * 40503u;
    x ^= x >> 15, x *= 2246822519u, x ^= x >> 13;
    uint16_t k = way[x & 7];
    if (frame % 12 < 7) k |= action[x >> 3 & 7]; // let go now and then, or nothing happens again
    return k;
}

static void run(uint32_t frame, uint32_t flags) {
    uint16_t keys[APP_PLAYERS];
    for (int i = 0; i < APP_PLAYERS; i++) keys[i] = script(frame, i);
    app_run_frame(keys, t.game.game_running ? t.game.cpu_mask : 0, flags);
}

// All a normal frame asks of this core except the shell's own drawing.
static void run_full(uint32_t frame) {
    const int16_t *pcm;
    run(frame, 0);
    app_audio(&pcm);
    if (t.host.picture) t.host.picture(app_framebuffer());
}

static bool begin_game(void) {
    char err[160] = "";
    size_t n = RING + 3;
    if (!t.game.game_running) {
        // Four people from the first frame on: what a rollback has to repeat in
        // a full session. No save is passed in and none is taken out.
        AppInit in = {.rom = t.game.rom, .rom_size = t.game.rom_size, .seed = 1, .player_mask = 15, .online = true};
        if (!app_init(&in, err, sizeof err)) {
            speedtest_say(true, "The game did not start.");
            speedtest_say(false, "Reason: %s", err);
            return false;
        }
    }
    t.in_game = true;
    t.state = (app_state_size() + 31) & ~(size_t)31;
    t.pool = malloc(t.state * n + 31);
    if (!t.pool) {
        speedtest_say(true, "Not enough memory: %u KB needed.", (unsigned)(t.state * n >> 10));
        return false;
    }
    uint8_t *p = (uint8_t *)(((uintptr_t)t.pool + 31) & ~(uintptr_t)31);
    memset(p, 0, t.state * n); // a snapshot may look at what its buffer held before
    t.original = p, t.block = p + t.state, t.busiest = p + t.state * 2;
    for (int i = 0; i < RING; i++) t.ring[i] = p + t.state * (size_t)(i + 3);
    app_state_save(t.original);
    t.original_hash = app_state_hash();
    speedtest_say(false, "Game: %s, snapshot %u KB", t.game.game_running ? "the running one" : "a new one with 4 players",
                  (unsigned)(app_state_size() >> 10));
    return true;
}

static void put_back(void) {
    if (t.in_game && t.original && t.game.game_running) {
        app_state_load(t.original);
        speedtest_say(false, "The game is back where it was: %s", app_state_hash() == t.original_hash ? "yes" : "NO");
    }
    if (t.in_game && !t.game.game_running) app_exit();
    free(t.pool);
    t.pool = t.original = NULL;
    t.in_game = false;
}

// --- Stages -----------------------------------------------------------------

static void enter(Stage s) {
    t.stage = s;
    t.at = 0;
    t.began = t.host.ticks();
}

static double spent(void) { return ms(t.host.ticks() - t.began); }

static void next_scene(int i) {
    t.scene = i;
    t.scene_at = 0;
    t.there = t.game.game_running || i >= t.host.scenes;
    t.scene_began = t.host.ticks();
}

// Normal frames one after the other, in blocks that start with a snapshot. The
// busiest block is what the rollbacks repeat. Its longest frame does not count when
// blocks are compared, or a single frame that loads a room would decide.
static bool step_play(void) {
    uint64_t start = t.host.ticks();
    do {
        if (!t.there && t.host.scene(t.scene)) {
            t.there = true;
            t.scene_at = 0; // its frames count from here, so that blocks are whole
            speedtest_say(false, " scene %d reached at frame %u", t.scene + 1, (unsigned)t.frame);
        }
        bool wanted = t.there && t.scene_at >= ARRIVE;
        if (wanted && t.scene_at % BLOCK == 0) {
            app_state_save(t.block);
            t.block_frame = t.frame;
            t.block_ticks = t.block_longest = 0;
        }
        uint64_t a = t.host.ticks();
        run_full(t.frame++);
        a = t.host.ticks() - a;
        t.scene_at++;
        if (t.there) add(S_FRAME, a);
        t.block_ticks += a;
        if (a > t.block_longest) t.block_longest = a;
        if (t.scene_at % BLOCK) continue;
        if (wanted && (!t.have_busiest || t.block_ticks - t.block_longest > t.busiest_ticks)) {
            uint8_t *swap = t.busiest;
            t.busiest = t.block, t.block = swap;
            t.busiest_ticks = t.block_ticks - t.block_longest;
            t.busiest_frame = t.block_frame;
            t.busiest_scene = t.scene;
            t.have_busiest = true;
        }
        bool late = (wanted || !t.there) && ms(t.host.ticks() - t.scene_began) > SCENE_BUDGET_MS;
        if (t.scene_at < SCENE_FRAMES && !late) continue;
        if (!t.there) speedtest_say(false, " scene %d could not be reached", t.scene + 1);
        if (t.scene + 1 == SPEED_SCENES) return false;
        next_scene(t.scene + 1);
    } while (ms(t.host.ticks() - start) < SLICE_MS);
    return true;
}

// The busiest block once straight through: what a rollback must arrive at.
static void expected(void) {
    app_state_load(t.busiest);
    for (int f = 0, d = 0; f < BLOCK; f++) {
        run_full(t.busiest_frame + (uint32_t)f);
        if (d < DEPTHS && f == depth_of[d]) t.hash[d++] = app_state_hash();
    }
}

static void step_part(void) {
    uint64_t a = t.host.ticks(), b;
    app_state_load(t.busiest);
    b = t.host.ticks();
    add(S_LOAD, b - a);
    for (int i = 0; i < 2; i++) {
        a = t.host.ticks();
        run(t.busiest_frame + (uint32_t)i, REPLAY);
        b = t.host.ticks();
        add(S_REPLAY, b - a);
        app_state_save(t.ring[(t.at * 2 + i) % RING]);
        add(S_SAVE, t.host.ticks() - b);
    }
    a = t.host.ticks();
    uint64_t h = app_state_hash();
    add(S_CHECK, t.host.ticks() - a);
    (void)h;
}

// The most work one refresh can ask for: restore, replay with a snapshot after each
// frame, then the new frame with picture and sound.
static void step_roll(int d) {
    int n = depth_of[d];
    uint64_t a = t.host.ticks();
    app_state_load(t.busiest);
    for (int i = 0; i < n; i++) {
        run(t.busiest_frame + (uint32_t)i, REPLAY);
        app_state_save(t.ring[i]);
    }
    run_full(t.busiest_frame + (uint32_t)n);
    add(S_ROLL, t.host.ticks() - a);
    if (t.at == 0 && app_state_hash() != t.hash[d]) t.same = false;
}

static void finish(void) {
    int best = -1;
    char s[SPEED_LINES][64], v[64];
    for (int d = 0; d < DEPTHS && t.roll[d].n && t.roll[d].p99 <= SPEED_LIMIT_MS; d++) best = d;
    if (t.host.emulator) snprintf(v, sizeof v, "EMULATOR: these times mean nothing.");
    else if (best < 0) snprintf(v, sizeof v, "FAIL: 8 replayed frames do not fit.");
    else if (best == 0) snprintf(v, sizeof v, "PASS: 8 replayed frames fit. Target is 12.");
    else if (best == 1) snprintf(v, sizeof v, "PASS: 12 replayed frames fit, the target.");
    else snprintf(v, sizeof v, "PASS: 16 replayed frames fit, over target.");
    // The verdict goes on top.
    int n = t.lines;
    memcpy(s, t.line, sizeof s);
    t.lines = 0;
    speedtest_say(true, "%s", v);
    if (!t.same) speedtest_say(true, "WRONG: a replay ended in another state.");
    for (int i = 0; i < n; i++) show(s[i]);

    speedtest_say(false, "A depth fits if 99 of 100 rounds stay within %.2f ms.", SPEED_LIMIT_MS);
    for (int d = 0; d < DEPTHS; d++)
        speedtest_say(false, "%2d replayed frames: %s, %+.2f ms left at the 99th percentile%s", depth_of[d],
                      t.host.emulator ? "not judged" : d <= best ? "fits" : "does not fit", SPEED_LIMIT_MS - t.roll[d].p99,
                      d <= best && t.roll[d].worst > SPEED_LIMIT_MS ? ", but the worst round is over the limit" : "");
    speedtest_say(false, "Not included: network, menus, the debug screen and the graphics chip's own work.");
    if (t.host.emulator) speedtest_say(false, "EMULATOR: none of these times say anything about a console.");
}

static void over(const char *last) {
    put_back();
    report(last);
    t.stage = ST_OFF;
}

const char *speedtest_start(const SpeedHost *host, const SpeedGame *game) {
    if (t.stage != ST_OFF) return "The speed test is already running.";
    if (game->online) return "The speed test cannot run during an online game. Leave the game first.";
    if (!game->game_running && !game->rom && !app_is_stub) return "The speed test needs the ROM.";
    memset(&t, 0, sizeof t);
    t.host = *host;
    if (!t.host.scene) t.host.scenes = 0;
    t.game = *game;
    t.same = true;
    report("Speed test, version 1");
    if (host->emulator) report("EMULATOR: the times below mean nothing. Only a console can answer.");
    enter(ST_HARDWARE);
    return NULL;
}

bool speedtest_step(void) {
    char name[20];
    switch (t.stage) {
    case ST_OFF:
        return false;
    case ST_HARDWARE:
        if (!t.host.hardware || !t.host.hardware(t.at++)) enter(ST_BEGIN);
        return true;
    case ST_BEGIN:
        report("Starting the game");
        if (!begin_game()) {
            over("STOPPED");
            return false;
        }
        report("Playing");
        enter(ST_PLAY);
        next_scene(0);
        return true;
    case ST_PLAY:
        if (step_play()) return true;
        if (!t.have_busiest) { // no scene was reached
            speedtest_say(true, "The game could not be played.");
            over("STOPPED");
            return false;
        }
        show("Milliseconds\taverage / 99% / worst");
        report("Times: average / 99th percentile / worst");
        say_stats(true, "Normal frame", S_FRAME);
        speedtest_say(false, "Busiest moment: scene %d, frame %u, %.2f ms a frame", t.busiest_scene + 1, (unsigned)t.busiest_frame,
                      ms(t.busiest_ticks) / (BLOCK - 1));
        expected();
        report("Measuring the parts of a rollback");
        enter(ST_PARTS);
        return true;
    case ST_PARTS:
        step_part();
        if (++t.at < PART_ROUNDS && spent() < PART_BUDGET_MS) return true;
        say_stats(true, "Replayed frame", S_REPLAY);
        say_stats(true, "Snapshot", S_SAVE);
        say_stats(true, "Restore", S_LOAD);
        say_stats(false, "State check", S_CHECK);
        report("Rolling back");
        enter(ST_ROLL);
        return true;
    case ST_ROLL: {
        int d = 0;
        while (t.roll[d].n) d++;
        step_roll(d);
        if (++t.at < ROLL_ROUNDS && spent() < ROLL_BUDGET_MS) return true;
        snprintf(name, sizeof name, "Rollback %d", depth_of[d]);
        t.roll[d] = say_stats(true, name, S_ROLL);
        t.s[S_ROLL].n = 0;
        if (d + 1 == DEPTHS) report("Timing the renderer");
        enter(d + 1 < DEPTHS ? ST_ROLL : ST_RENDERER);
        return true;
    }
    case ST_RENDERER:
        if (!t.host.renderer || !t.host.renderer()) report("The renderer test is not in this build.");
        enter(ST_FINISH);
        return true;
    case ST_FINISH:
        finish();
        over("END");
        return false;
    }
    return false;
}

void speedtest_cancel(void) {
    if (t.stage == ST_OFF) return;
    show("Cancelled.");
    over("CANCELLED");
}

bool speedtest_running(void) { return t.stage != ST_OFF; }

const char *speedtest_stage(void) {
    static const char *const names[] = {"", "Checking the console", "Starting the game", "Playing", "Snapshots", "Rollbacks",
                                        "Renderer", "Finishing"};
    return names[t.stage];
}

float speedtest_progress(void) {
    // Share of the whole at which each stage begins.
    static const float from[] = {0, 0, 0.10f, 0.11f, 0.42f, 0.47f, 0.96f, 1, 1};
    double f = 0;
    int d = 0;
    if (t.stage == ST_OFF) return t.lines ? 1 : 0;
    if (t.stage == ST_HARDWARE) f = t.at / 5.0;
    if (t.stage == ST_PLAY) f = (t.scene + (t.there ? (double)t.scene_at / SCENE_FRAMES : 0)) / SPEED_SCENES;
    if (t.stage == ST_PARTS) f = (double)t.at / PART_ROUNDS;
    if (t.stage == ST_ROLL) {
        while (d < DEPTHS && t.roll[d].n) d++;
        f = (d + (double)t.at / ROLL_ROUNDS) / DEPTHS;
    }
    if (f > 1) f = 1;
    return from[t.stage] + (float)f * (from[t.stage + 1] - from[t.stage]);
}

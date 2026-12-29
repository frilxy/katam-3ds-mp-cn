#include "speedtest.h"
#include "app.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../net/rollback.h"

#define DEPTHS 4 // the most
static const int depths_new[] = {8, KN_RB_DEFAULT_ROLLBACK}, depths_old[DEPTHS] = {2, 4, 8, KN_RB_DEFAULT_ROLLBACK};
#define TARGET 1 // of either list: the one for the heavy scenes
// WITH_PICTURE is how the game works on a New 3DS, NO_PICTURE on an Old one: the frame after a rollback is simulated and
// heard, but not drawn (pacing.h). EACH_SAVED is for comparison: a snapshot after every replayed frame.
enum { WITH_PICTURE, EACH_SAVED, NO_PICTURE, WAYS };
static const int save_every[WAYS] = {KN_RB_DEFAULT_INTERVAL, 1, KN_RB_DEFAULT_INTERVAL};
static const int ways_new[] = {WITH_PICTURE, EACH_SAVED}, ways_old[] = {WITH_PICTURE, NO_PICTURE}; // what is measured
#define WAYS_MEASURED 2
#define RING (KN_RB_DEFAULT_ROLLBACK + KN_RB_DEFAULT_INTERVAL - 1) // kn_rb_slots_needed()
#define BLOCK (RING + 1)  // the replayed frames of the deepest rollback, and the new one
#define ARRIVE (BLOCK * 6) // the first frames of a scene: loading and fading in
#define SCENE_FRAMES (BLOCK * 18)
#define PLAY_FRAMES (SCENE_FRAMES * SPEED_SCENES) // 30 seconds
#define SAMPLES PLAY_FRAMES // the largest number of samples of one kind
#define PART_ROUNDS 100
#define SIZE_ROUNDS 60
#define ZERO_ROUNDS 30
#define SHARE_ROUNDS 60
#define SHARE_BUDGET_MS 1300
#define ZERO_CHAIN 12
#define HEAVY_ROUNDS 40
#define ROLL_ROUNDS 150 // a third for the way that is only for comparison
#define SCENE_BUDGET_MS 2500 // a slow machine gets fewer samples, not a longer test
#define PART_BUDGET_MS 4000
#define SIZE_BUDGET_MS 1500 // for each picture size
#define ZERO_BUDGET_MS 2000
#define ROLL_BUDGET_MS 5200 // for each depth and view, a third for the comparison. A round takes two refreshes
#define HEAVY_BUDGET_MS 1400 // for each view of a heavy scene
#define OLD_SCENE_BUDGET_MS 4500 // as an Old 3DS
#define OLD_ROLL_BUDGET_MS 1800
#define SLICE_MS 11       // work per step while playing, so that the screen stays smooth
#define REPLAY (APP_NO_VIDEO | APP_NO_AUDIO)

typedef enum { ST_OFF, ST_HARDWARE, ST_BEGIN, ST_PLAY, ST_PARTS, ST_SIZES, ST_ZERO, ST_ROLL, ST_SHARE, ST_RENDERER, ST_HEAVY, ST_HEAVY_ROLL, ST_FINISH } Stage;

typedef struct { double avg, p99, worst; int n; } Stats;
typedef struct { uint32_t t[SAMPLES]; int n; } Samples;
// S_ROLL is used by one kind of rollback at a time, the last five by one picture size.
enum { S_FRAME, S_FRAME_LAST = S_FRAME + 2, S_REPLAY, S_SAVE, S_LOAD, S_SAVE_LEAN, S_LOAD_LEAN, S_CHECK, S_ZERO, S_ROLL,
       S_GAME, S_DRAW, S_CONVERT, S_FLUSH, S_SOUND, S_EMPTIED, S_KEPT, S_ALONE, S_BOTH, S_KINDS };
// The picture sizes. The wide view draws the middle one in rooms too small for the large one.
enum { CLASSIC, MIDDLE, LARGE, SIZES };
static const char *const size_name[SIZES] = {"classic", "268x160", "400x240"};
enum { WIDE = 1, VIEWS };
static const char *const view_name[VIEWS] = {"classic", "wide"};

// The most expensive moment of play for one picture size. Every frame of it was drawn in that size.
typedef struct {
    bool found;
    uint8_t *state;
    uint32_t frame;
    uint64_t ticks;
    int scene;
    uint64_t hash[WAYS][DEPTHS];
} Busiest;

#define LINE 72
static struct {
    SpeedHost host;
    SpeedGame game;
    const int *depth_of;
    int depths;        // how many of them are measured
    const int *way_of;
    Stage stage;
    int at;            // step or round within the stage
    uint64_t began;    // of the stage
    bool by_chip;      // the graphics chip makes the texture of the last picture
    bool in_game;      // app.h has a game: the running one or our own
    size_t state;      // size of a snapshot, rounded up
    uint8_t *pool, *original, *block, *ring[RING];
    uint32_t block_frame, frame; // frame counts scripted frames
    uint64_t block_ticks, block_longest;
    int block_of[SIZES];         // how many of its frames had which size
    Busiest busiest[SIZES];
    int of_view[VIEWS];          // the size whose busiest moment stands for the view
    int scene, scene_at; // which, and its frame
    bool there;          // the scene was reached
    uint64_t scene_began;
    uint64_t original_hash;
    bool judged[VIEWS];
    bool wrong[VIEWS], wrong_heavy;
    bool sharing, wrong_shared;  // the wide pictures are drawn twice; two of them differed
    int view, nth_way, depth, slot; // of the rollbacks
    int size;                    // whose parts are timed
    int glided[VIEWS][DEPTHS]; // of the rollbacks; those that ended with somebody gliding, as the game does them
    int rounds_of[VIEWS][DEPTHS];
    int played, played_in[SIZES], rounds_wide, rolled_wide;
    Samples s[S_KINDS];
    Stats roll[VIEWS][WAYS][DEPTHS];
    int heavy;                   // which heavy scene
    bool heavy_begun;
    int heavy_mixed;             // rollbacks whose picture had another size
    Stats heavy_roll[SPEED_HEAVY][VIEWS][WAYS];
    char line[SPEED_LINES][LINE];
    int lines;
} t;

// --- Report -----------------------------------------------------------------

static void report(const char *s) {
    if (t.host.write) t.host.write(s);
}

static void show(const char *s) {
    if (t.lines < SPEED_LINES) snprintf(t.line[t.lines++], sizeof t.line[0], "%.*s", LINE - 1, s);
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

static const char *list(char *s, size_t size, const int *v, int n) { // 2, 4 and 8
    size_t at = 0;
    s[0] = 0;
    for (int i = 0; i < n && at < size; i++) at += (size_t)snprintf(s + at, size - at, "%s%d", !i ? "" : i == n - 1 ? " and " : ", ", v[i]);
    return s;
}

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
    char s[LINE];
    if (!r.n) return r;
    snprintf(s, sizeof s, "%s\t%.2f / %.2f / %.2f", what, r.avg, r.p99, r.worst);
    if (shown) show(s);
    speedtest_say(false, "%-21s%6.2f / %.2f / %.2f ms, %d samples", what, r.avg, r.p99, r.worst, r.n);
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

static int size_of(const AppPicture *p) { return p->width == APP_WIDE_W ? LARGE : p->width > APP_FB_W ? MIDDLE : CLASSIC; }

static void show_picture(AppPicture *p) {
    *p = (AppPicture){.width = APP_FB_W, .height = APP_FB_H, .stride = APP_FB_W, .reason = APP_WIDE_OFF};
    if (t.host.get_picture) t.host.get_picture(p);
    else p->pixels = app_framebuffer();
    t.by_chip = p->for_chip;
    if (t.host.picture) t.host.picture(p);
}

// All a normal frame asks of this core except the shell's own drawing. Returns the size of the picture.
static int run_full(uint32_t frame) {
    const int16_t *pcm;
    AppPicture p;
    run(frame, 0);
    app_audio(&pcm);
    show_picture(&p);
    return size_of(&p);
}

static void settle(void) {
    if (t.host.settle) t.host.settle();
}

static void run_heard(uint32_t frame) { // the same without a picture
    const int16_t *pcm;
    run(frame, APP_NO_VIDEO);
    app_audio(&pcm);
}

// Off first: a view that was given up for a small room stays classic until the next door
// or until it is switched on again.
static void set_view(int view) {
    if (!t.host.wide_set) return;
    t.host.wide_set(false);
    if (view == WIDE) t.host.wide_set(true);
}

static bool begin_game(void) {
    char err[160] = "";
    size_t n = RING + 2 + SIZES;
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
    if (t.host.glide_set) t.host.glide_set(true);
    t.state = (app_state_size() + 31) & ~(size_t)31;
    t.pool = malloc(t.state * n + 31);
    if (!t.pool) {
        speedtest_say(true, "Not enough memory: %u KB needed.", (unsigned)(t.state * n >> 10));
        return false;
    }
    uint8_t *p = (uint8_t *)(((uintptr_t)t.pool + 31) & ~(uintptr_t)31);
    memset(p, 0, t.state * n); // a snapshot may look at what its buffer held before
    t.original = p, t.block = p + t.state;
    for (int i = 0; i < SIZES; i++) t.busiest[i].state = p + t.state * (size_t)(i + 2);
    for (int i = 0; i < RING; i++) t.ring[i] = p + t.state * (size_t)(i + 2 + SIZES);
    app_state_save(t.original);
    t.original_hash = app_state_hash();
    speedtest_say(false, "Game: %s, snapshot %u KB", t.game.game_running ? "the running one" : "a new one with 4 players",
                  (unsigned)(app_state_size() >> 10));
    return true;
}

static void share_end(void) {
    if (t.sharing) t.wrong_shared |= !t.host.share_end();
    t.sharing = false;
}

static void put_back(void) {
    share_end();
    if (t.in_game && t.host.wide_set) t.host.wide_set(t.game.wide);
    if (t.in_game && t.host.glide_set) t.host.glide_set(false); // on in online sessions only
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
    t.there = i < SPEED_SCENES && (t.game.game_running || i >= t.host.scenes);
    t.scene_began = t.host.ticks();
}

// Normal frames one after the other, in blocks that start with a snapshot. Every
// second block asks for the wide view. The busiest block of a view is what the
// rollbacks repeat. The longest frame does not count when blocks are compared, or a
// single frame that loads a room would decide.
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
            app_state_save_again(t.block);
            t.block_frame = t.frame;
            t.block_ticks = t.block_longest = 0;
            memset(t.block_of, 0, sizeof t.block_of);
            set_view(t.scene_at / BLOCK % 2 ? CLASSIC : WIDE); // the last one is classic, as the arrival in the next scene should be
        }
        uint64_t a = t.host.ticks();
        int size = run_full(t.frame++);
        a = t.host.ticks() - a;
        settle();
        t.scene_at++;
        t.block_of[size]++;
        if (t.there) add(S_FRAME + size, a);
        if (t.there && t.scene < SPEED_SCENES) t.played++, t.played_in[size]++;
        t.block_ticks += a;
        if (a > t.block_longest) t.block_longest = a;
        if (t.scene_at % BLOCK) continue;
        // The size of its frames decides, whatever was asked for. A mixed block is none.
        Busiest *b = t.block_of[size] == BLOCK ? &t.busiest[size] : NULL;
        if (wanted && b && (!b->found || t.block_ticks - t.block_longest > b->ticks)) {
            uint8_t *swap = b->state;
            b->state = t.block, t.block = swap;
            b->ticks = t.block_ticks - t.block_longest;
            b->frame = t.block_frame;
            b->scene = t.scene;
            b->found = true;
        }
        bool both = !t.host.wide_set || (t.scene_at - ARRIVE) / BLOCK % 2 == 0; // as many blocks of each view
        bool late = ((wanted && both) || !t.there) && ms(t.host.ticks() - t.scene_began) > (t.game.old ? OLD_SCENE_BUDGET_MS : SCENE_BUDGET_MS);
        if (t.scene_at < SCENE_FRAMES && !late) continue;
        if (!t.there) speedtest_say(false, " scene %d could not be reached", t.scene + 1);
        if (t.scene + 1 >= SPEED_SCENES) return false; // a heavy one stands alone
        next_scene(t.scene + 1);
    } while (ms(t.host.ticks() - start) < SLICE_MS);
    return true;
}

static int way(void) { return t.way_of[t.nth_way]; }
// The one that the verdict is about.
static int real_way(void) { return t.game.old ? NO_PICTURE : WITH_PICTURE; }
static int rounds_of(int way) { return way == EACH_SAVED ? ROLL_ROUNDS / 3 : ROLL_ROUNDS; }
static int replays(int way, int depth) { return t.depth_of[depth] + save_every[way] - 1; }

static int cleanups(uint32_t from, int n) { return (int)((from + (uint32_t)n) / 8 - (from + 7) / 8) + 1; } // frames from to from + n

// A block once straight through in the classic view: what a rollback in either view
// must arrive at.
static void expected(Busiest *b) {
    set_view(CLASSIC);
    app_state_load(b->state);
    for (int f = 0; f < BLOCK; f++) {
        run_full(b->frame + (uint32_t)f);
        for (int w = 0; w < WAYS; w++)
            for (int d = 0; d < t.depths; d++)
                if (f == replays(w, d)) b->hash[w][d] = app_state_hash();
    }
}

// First with whole copies, as versions 8 to 10 measured it, then with the lean ones that rollbacks use now.
static void part(bool lean) {
    uint64_t a = t.host.ticks(), b;
    app_state_load(lean ? t.busiest[CLASSIC].state : t.block);
    b = t.host.ticks();
    add(lean ? S_LOAD_LEAN : S_LOAD, b - a);
    for (int i = 0; i < 2; i++) {
        a = t.host.ticks();
        run(t.busiest[CLASSIC].frame + (uint32_t)i, REPLAY);
        b = t.host.ticks();
        if (!lean) add(S_REPLAY, b - a);
        (lean ? app_state_save_again : app_state_save)(t.ring[(t.at * 2 + i) % RING]);
        add(lean ? S_SAVE_LEAN : S_SAVE, t.host.ticks() - b);
    }
    if (lean) return;
    a = t.host.ticks();
    uint64_t h = app_state_hash();
    add(S_CHECK, t.host.ticks() - a);
    (void)h;
}

static void step_part(void) {
    set_view(CLASSIC);
    if (t.at == 0) { // the block is free by now
        app_state_load(t.busiest[CLASSIC].state);
        app_state_save(t.block);
    }
    part(false);
    part(true);
}

// The parts of a normal frame. The same frame three times: alone, with sound, with a picture.
// What it costs more is the sound or the drawing.
static void step_size(void) {
    const Busiest *b = &t.busiest[t.size];
    static const uint32_t with[3] = {REPLAY, APP_NO_VIDEO, APP_NO_AUDIO};
    uint64_t took[3];
    const int16_t *pcm;
    AppPicture p;
    settle();
    set_view(t.size != CLASSIC);
    for (int i = 0; i < 3; i++) {
        app_state_load(b->state);
        uint64_t a = t.host.ticks();
        run(b->frame, with[i]);
        if (i == 1) app_audio(&pcm);
        took[i] = t.host.ticks() - a;
    }
    add(S_GAME, took[0]);
    add(S_SOUND, took[1] > took[0] ? took[1] - took[0] : 0);
    add(S_DRAW, took[2] > took[0] ? took[2] - took[0] : 0);
    show_picture(&p);
    uint32_t convert, flush;
    if (!t.host.picture || !t.host.picture_ticks) return;
    t.host.picture_ticks(&convert, &flush);
    add(S_CONVERT, convert);
    add(S_FLUSH, flush);
    if (!t.host.keep_caches || t.game.old) return; // without an L2 cache there is next to nothing to lose
    for (int kept = 0; kept < 2; kept++) { // the same frame after one whose picture emptied the caches, and after one that did not
        app_state_load(b->state);
        t.host.keep_caches(kept);
        run_full(b->frame);
        settle();
        t.host.keep_caches(false);
        uint64_t a = t.host.ticks();
        run_full(b->frame + 1);
        add(S_EMPTIED + kept, t.host.ticks() - a);
        settle();
    }
}

static void say_size(void) {
    const char *const what[] = {"game", "drawing", t.by_chip ? "to the chip" : "conversion", "cache flush", "sound", "frame, caches emptied", "frame, caches kept"};
    char s[48];
    for (int i = 0; i < 7; i++) {
        if (!t.s[S_GAME + i].n) continue;
        snprintf(s, sizeof s, "%s, %s", size_name[t.size], what[i]);
        say_stats(false, s, S_GAME + i);
        t.s[S_GAME + i].n = 0;
    }
}

// Within replays and snapshots, because these decide what is left in the caches.
static void step_zero(void) {
    const Busiest *b = &t.busiest[CLASSIC];
    set_view(CLASSIC);
    t.host.zero_by_hand(true);
    app_state_load(b->state);
    for (int i = 0; i < ZERO_CHAIN; i++) {
        run(b->frame + (uint32_t)i, REPLAY);
        uint64_t a = t.host.ticks();
        t.host.zero_check();
        add(S_ZERO, t.host.ticks() - a);
        app_state_save(t.ring[i]); // whole, as in versions 8 to 10
    }
    t.host.zero_by_hand(false);
}

static void say_zero(void) {
    Stats r = stats(S_ZERO);
    double us = r.avg * 1000;
    bool above = us > SPEED_ZERO_US;
    char s[64];
    snprintf(s, sizeof s, "Check of address 0\t%.1f us%s", us, t.host.emulator ? "" : above ? ", ABOVE 20" : ", good");
    show(s);
    speedtest_say(false, "Check of the page at address 0, in chains of %d replays: %.1f us on average, 99%% %.1f, worst %.1f, %d samples",
                  ZERO_CHAIN, us, r.p99 * 1000, r.worst * 1000, r.n);
    if (!t.host.emulator)
        speedtest_say(false, " %s %d microseconds. %d replays spend %.2f ms on it.", above ? "ABOVE" : "Not above", SPEED_ZERO_US,
                      ZERO_CHAIN, r.avg * ZERO_CHAIN);
}

// The most work one refresh can ask for, in the order of the calls described in net/rollback.h:
// restore, replays with a snapshot before every K-th frame, then the new frame with picture and
// sound. A state check comes with one snapshot in one refresh of 60.
//
// Before that, not timed, the last of the replayed frames is drawn with the other players in a wrong
// place, as after a wrong guess. So the new frame finds them elsewhere, and draws them gliding there.
static void step_roll(void) {
    const Busiest *b = &t.busiest[t.of_view[t.view]];
    const int w = way(), n = replays(w, t.depth), k = save_every[w];
    void (*const save)(void *) = w == EACH_SAVED ? app_state_save : app_state_save_again; // the old way with whole copies
    set_view(t.view);
    if (t.at == 0) {
        app_state_load(b->state);
        save(b->state); // the same moment, for the restore of this way
        for (int i = 0; i < n - 1; i++) run(b->frame + (uint32_t)i, REPLAY);
        if (t.host.misplace) t.host.misplace();
        app_state_save(t.block);
    }
    app_state_load(t.block);
    run_full(b->frame + (uint32_t)n - 1);
    settle();
    uint64_t a = t.host.ticks();
    app_state_load(b->state);
    for (int i = 0; i < n; i++) {
        run(b->frame + (uint32_t)i, REPLAY);
        if ((i + 1) % k) continue;
        t.slot = (t.slot + k) % RING;
        save(t.ring[t.slot]);
        if (i + 1 == k && t.at % 60 == 29) app_state_hash();
    }
    int size = t.of_view[t.view];
    if (w == NO_PICTURE) run_heard(b->frame + (uint32_t)n);
    else size = run_full(b->frame + (uint32_t)n);
    add(S_ROLL, t.host.ticks() - a);
    bool wrong = t.at == 0 && app_state_hash() != b->hash[w][t.depth];
    if (t.stage == ST_HEAVY_ROLL) {
        t.heavy_mixed += size != t.of_view[t.view];
        t.wrong_heavy |= wrong;
        return;
    }
    if (wrong) t.wrong[t.view] = true;
    if (w == NO_PICTURE) return;
    if (w == WITH_PICTURE) t.rounds_of[t.view][t.depth]++, t.glided[t.view][t.depth] += t.host.gliding && t.host.gliding();
    if (t.view == WIDE) t.rounds_wide++, t.rolled_wide += size == t.of_view[WIDE];
}

// The busiest wide frame, for its picture alone: what a second core that draws a part of the lines would save.
static bool step_share(void) {
    const Busiest *b = &t.busiest[t.of_view[WIDE]];
    if (!t.at) {
        if (!b->found || !t.host.share_begin || !(t.sharing = t.host.share_begin())) {
            report("A wide picture by two cores: not tested");
            return false;
        }
        set_view(WIDE);
    }
    settle();
    app_state_load(b->state);
    run(b->frame, APP_NO_AUDIO);
    uint32_t alone, both;
    if (t.host.shared(&alone, &both)) add(S_ALONE, alone), add(S_BOTH, both);
    if (++t.at < SHARE_ROUNDS && spent() < SHARE_BUDGET_MS) return true;
    share_end();
    say_stats(true, "Drawing by 1 core", S_ALONE);
    say_stats(true, "Drawing by 2 cores", S_BOTH);
    return false;
}

static void choose_wide(void) { // the busier of its two sizes
    t.of_view[WIDE] = t.busiest[MIDDLE].found && (!t.busiest[LARGE].found || t.busiest[MIDDLE].ticks > t.busiest[LARGE].ticks) ? MIDDLE : LARGE;
}

// Both begin one: false if there is none left, or if the view was never active.
static bool next_heavy(void) {
    if (t.game.game_running || t.heavy >= t.host.heavy) return false;
    for (int i = 0; i < SIZES; i++) t.busiest[i].found = false, t.s[S_FRAME + i].n = 0;
    set_view(CLASSIC);
    next_scene(SPEED_SCENES + t.heavy);
    return true;
}

static bool next_heavy_view(void) {
    while (t.view < VIEWS && !t.busiest[t.of_view[t.view]].found) t.view++;
    return t.view < VIEWS;
}

static void say_heavy_frames(void) {
    char s[48];
    for (int v = 0; v < SIZES; v++) {
        snprintf(s, sizeof s, "%s: frame, %s", t.host.heavy_name[t.heavy], size_name[v]);
        say_stats(false, s, S_FRAME + v);
        if (t.busiest[v].found) expected(&t.busiest[v]);
    }
}

// The deepest rollback that fits, as an index into depth_of, or -1.
static int deepest(int view, int way) {
    int best = -1;
    for (int d = 0; d < t.depths && t.roll[view][way][d].n && t.roll[view][way][d].p99 <= SPEED_LIMIT_MS; d++) best = d;
    return best;
}

static void say_verdict(int view) {
    static const char *const text[] = {"FAIL, 8 frames do not fit", "PASS, 8 frames (target 12)", "PASS, 12 frames"}; // one line on the page
    const char *name = view == WIDE ? "Wide view" : "Classic view";
    if (view == WIDE && !t.host.wide_set) speedtest_say(true, "Wide view not included");
    else if (!t.judged[view]) speedtest_say(true, "%s: never active, not judged", name);
    else if (view == WIDE && t.rolled_wide < t.rounds_wide) speedtest_say(true, "%s: not judged, some frames had another size", name);
    else if (t.host.emulator) speedtest_say(true, "%s: not judged", name);
    else if (!t.game.old) speedtest_say(true, "%s: %s", name, text[deepest(view, 0) + 1]);
    else if (deepest(view, NO_PICTURE) < 0) speedtest_say(true, "%s: not even %d frames back fit", name, t.depth_of[0]);
    else speedtest_say(true, "%s: up to %d frames back fit", name, t.depth_of[deepest(view, NO_PICTURE)]);
}

static void say_heavy_verdict(void) { // one line of the window on the page, so not longer
    char s[64];
    int n = snprintf(s, sizeof s, "Heavy rooms, %d:", t.depth_of[TARGET]);
    for (int v = 0; v < VIEWS; v++) {
        int seen = 0, fit = 0;
        for (int h = 0; h < t.host.heavy; h++) {
            const Stats *x = &t.heavy_roll[h][v][real_way()];
            seen += x->n > 0, fit += x->n && x->p99 <= SPEED_LIMIT_MS;
        }
        if (seen) n += snprintf(s + n, sizeof s - (size_t)n, "%s %s %d/%d", s[n - 1] != ':' ? "," : "", view_name[v], fit, seen);
    }
    if (s[n - 1] == ':') return;
    if (t.host.emulator) speedtest_say(true, "Heavy rooms: not judged");
    else speedtest_say(true, "%s", s);
}

static const char no_picture[] = ", no picture";
static const char *other_way(int way) { // than the one the verdict is about
    return way == real_way() ? "" : way == EACH_SAVED ? "For comparison, a snapshot after every frame: " : "For comparison, with a picture: ";
}

static void finish(void) {
    char s[SPEED_LINES][LINE];
    int n = t.lines;
    memcpy(s, t.line, sizeof s);
    t.lines = 0;
    if (t.host.emulator) speedtest_say(true, "EMULATOR: these times mean nothing.");
    for (int v = 0; v < VIEWS; v++) say_verdict(v);
    if (t.wrong[CLASSIC]) speedtest_say(true, "WRONG: a replay ended in another state.");
    if (t.wrong[WIDE]) speedtest_say(true, "WRONG: a replay in the wide view ended in another state.");
    if (t.wrong_heavy) speedtest_say(true, "WRONG: a replay in a heavy room ended in another state.");
    if (t.wrong_shared) speedtest_say(true, "WRONG: a picture drawn by two cores is not the same.");
    say_heavy_verdict();
    for (int table = 1; table >= 0; table--)
        for (int i = 0; i < n; i++)
            if ((strchr(s[i], '\t') != NULL) == table) show(s[i]);
    if (t.game.old && !t.game.real) speedtest_say(false, "A real Old 3DS can only be slower: there the system's own work runs at the low speed too.");
    if (t.game.old) speedtest_say(true, t.game.real ? "On an Old 3DS" : t.host.emulator ? "As an Old 3DS, but nothing slows down an emulator" : "As an Old 3DS: 268 MHz, no L2 cache");
    if (t.host.wide_set) {
        speedtest_say(true, "Wide frames: %d of %d in the rollbacks", t.rolled_wide, t.rounds_wide);
        speedtest_say(false, " and %d of %d while playing, %d of them 268x160; every second block asked for them", t.played_in[MIDDLE] + t.played_in[LARGE],
                      t.played, t.played_in[MIDDLE]);
    }

    for (int v = 0; v < VIEWS && t.host.glide_set; v++) {
        char glided[120];
        int at = 0;
        for (int d = 0; d < t.depths; d++)
            at += snprintf(glided + at, sizeof glided - (size_t)at, "%s%d of %d with %d%s", d ? ", " : "", t.glided[v][d], t.rounds_of[v][d], t.depth_of[d], d ? "" : " frames");
        speedtest_say(false, "Gliding was on. Rollbacks after which somebody glided, %s: %s", view_name[v], glided);
    }
    if (!t.host.glide_set) speedtest_say(false, "Gliding: not in this build");
    if (t.game.old) speedtest_say(false, "An Old 3DS does not draw the frame after a rollback, so the lines with \"no picture\" decide.");
    speedtest_say(false, "A depth fits if 99 of 100 rounds stay within %.2f ms.", SPEED_LIMIT_MS);
    for (int v = 0; v < VIEWS; v++)
        for (int w = 0; w < WAYS; w++)
            for (int d = 0; d < t.depths && t.roll[v][w][d].n; d++) {
                const Stats *x = &t.roll[v][w][d];
                bool fits = d <= deepest(v, w);
                speedtest_say(false, "%s%2d frames back, %s%s: %s, %+.2f ms left at the 99th percentile%s", other_way(w),
                              t.depth_of[d], view_name[v], w == NO_PICTURE ? no_picture : "", t.host.emulator ? "not judged" : fits ? "fits" : "does not fit", SPEED_LIMIT_MS - x->p99,
                              fits && x->worst > SPEED_LIMIT_MS ? ", but the worst round is over the limit" : "");
            }
    for (int h = 0; h < t.host.heavy; h++)
        for (int v = 0; v < VIEWS; v++)
            for (int w = 0; w < WAYS; w++) {
                const Stats *x = &t.heavy_roll[h][v][w];
                if (!x->n) continue;
                speedtest_say(false, "%s%2d frames back, %s, %s%s: %s, %+.2f ms left at the 99th percentile", other_way(w), t.depth_of[TARGET], t.host.heavy_name[h],
                              view_name[v], w == NO_PICTURE ? no_picture : "", t.host.emulator ? "not judged" : x->p99 <= SPEED_LIMIT_MS ? "fits" : "does not fit",
                              SPEED_LIMIT_MS - x->p99);
            }
    if (t.host.heavy && !t.game.game_running && !t.host.emulator)
        speedtest_say(false, "Heavy rooms, %d: in how many of them that many frames back fit.", t.depth_of[TARGET]);
    if (t.heavy_mixed) speedtest_say(false, "In the heavy rooms %d rollbacks had another picture size than the view they stand for.", t.heavy_mixed);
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
    if (game->online) return "Leave the online game first.";
    if (!game->game_running && !game->rom && !app_is_stub) return "The speed test needs the ROM.";
    memset(&t, 0, sizeof t);
    t.host = *host;
    if (!t.host.scene) t.host.scenes = 0;
    if (!t.host.wide_set || !t.host.get_picture) t.host.wide_set = NULL, t.host.get_picture = NULL;
    if (!t.host.gliding) t.host.glide_set = NULL;
    if (!t.host.zero_by_hand) t.host.zero_check = NULL;
    t.game = *game;
    if (t.host.heavy > SPEED_HEAVY || !t.host.scene) t.host.heavy = 0;
    t.depth_of = game->old ? depths_old : depths_new;
    t.depths = game->old ? DEPTHS : (int)(sizeof depths_new / sizeof depths_new[0]);
    t.way_of = game->old ? ways_old : ways_new;
    char s[40];
    report("Speed test, version 8");
    if (game->old)
        report(game->real ? "ON AN OLD 3DS." : "AS AN OLD 3DS: this console, slowed down to 268 MHz without L2 cache. Memory and system are still those of a New 3DS.");
    speedtest_say(false, "Covers: rollbacks of %s frames as net/rollback.h does them, a snapshot every %d frames, %d slots;", list(s, sizeof s, t.depth_of, t.depths),
                  save_every[0], RING);
    if (game->old) speedtest_say(false, " %d scenes of %d frames, or what 5 seconds allow;", SPEED_SCENES, SCENE_FRAMES);
    else speedtest_say(false, " the same with a snapshot after every frame, as builds up to version 5 did it; %d scenes of %d frames;", SPEED_SCENES, SCENE_FRAMES);
    speedtest_say(false, " snapshots are lean in the rollbacks and, as in versions 8 to 10 of the app, whole in the old way and in the lines Snapshot and Restore;");
    speedtest_say(false, " pictures of 240x160, 268x160 and 400x240, each timed in its own busiest moment.");
    if (t.host.heavy && !game->game_running)
        speedtest_say(false, " Then %d heavy scenes, apart from all of that: a rollback of %d frames in the busiest moment of each.", t.host.heavy, t.depth_of[TARGET]);
    if (host->emulator) report("EMULATOR: the times below mean nothing. Only a console can answer.");
    enter(ST_HARDWARE);
    return NULL;
}

bool speedtest_step(void) {
    char name[48];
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
        set_view(CLASSIC);
        enter(ST_PLAY);
        next_scene(0);
        return true;
    case ST_PLAY:
        if (step_play()) return true;
        if (!t.busiest[CLASSIC].found) { // no scene was reached
            speedtest_say(true, "The game could not be played.");
            over("STOPPED");
            return false;
        }
        show("Milliseconds\taverage / 99% / worst");
        report("Times: average / 99th percentile / worst");
        choose_wide();
        for (int v = 0; v < VIEWS; v++) t.judged[v] = t.busiest[t.of_view[v]].found;
        for (int v = 0; v < SIZES; v++) {
            snprintf(name, sizeof name, "Frame, %s", size_name[v]);
            say_stats(true, name, S_FRAME + v);
        }
        for (int v = 0; v < SIZES; v++) {
            Busiest *b = &t.busiest[v];
            if (!b->found) continue;
            speedtest_say(false, "Busiest moment, %s: scene %d, frame %u, %.2f ms a frame", size_name[v], b->scene + 1, (unsigned)b->frame,
                          ms(b->ticks) / (BLOCK - 1));
            expected(b);
            // The game cleans up its memory in every 8th frame of a session, which a new game counts from 0.
            if (t.game.game_running) continue;
            int n[DEPTHS];
            char of[40], are[40];
            for (int d = 0; d < t.depths; d++) n[d] = cleanups(b->frame, replays(0, d));
            speedtest_say(false, " clean-ups in its rollbacks of %s frames: %s", list(of, sizeof of, t.depth_of, t.depths), list(are, sizeof are, n, t.depths));
        }
        report("Measuring the parts of a rollback");
        enter(ST_PARTS);
        return true;
    case ST_PARTS:
        step_part();
        if (++t.at < PART_ROUNDS && spent() < PART_BUDGET_MS) return true;
        say_stats(true, "Replayed frame", S_REPLAY);
        say_stats(true, "Snapshot", S_SAVE);
        say_stats(true, "Restore", S_LOAD);
        say_stats(true, "Lean snapshot", S_SAVE_LEAN);
        say_stats(true, "Lean restore", S_LOAD_LEAN);
        say_stats(false, "State check", S_CHECK);
        report("Measuring the parts of a frame for each picture size");
        enter(ST_SIZES);
        return true;
    case ST_SIZES:
        if (t.busiest[t.size].found) {
            step_size();
            if (++t.at < SIZE_ROUNDS && spent() < SIZE_BUDGET_MS) return true;
            say_size();
        }
        enter(++t.size < SIZES ? ST_SIZES : ST_ZERO);
        return true;
    case ST_ZERO:
        if (t.host.zero_check) {
            step_zero();
            if (++t.at < ZERO_ROUNDS && spent() < ZERO_BUDGET_MS) return true;
            say_zero();
        } else {
            report("Check of the page at address 0: not in this build, or no such page");
        }
        report("Rolling back");
        enter(ST_ROLL);
        return true;
    case ST_ROLL:
        step_roll();
        if (++t.at < rounds_of(way()) && spent() < (t.game.old ? OLD_ROLL_BUDGET_MS : way() == EACH_SAVED ? ROLL_BUDGET_MS / 3 : ROLL_BUDGET_MS)) return true;
        snprintf(name, sizeof name, "%s %d, %s%s", way() == EACH_SAVED ? "Old way" : "Rollback", t.depth_of[t.depth], view_name[t.view], way() == NO_PICTURE ? no_picture : "");
        t.roll[t.view][way()][t.depth] = say_stats(true, name, S_ROLL);
        t.s[S_ROLL].n = 0;
        enter(ST_ROLL);
        if (++t.depth < t.depths) return true;
        t.depth = 0;
        if (++t.nth_way < WAYS_MEASURED) return true;
        t.nth_way = 0;
        if (++t.view < VIEWS && t.busiest[t.of_view[WIDE]].found) return true;
        report("Drawing a wide picture with a second core");
        enter(ST_SHARE);
        return true;
    case ST_SHARE:
        if (step_share()) return true;
        if (t.game.old) {
            enter(ST_HEAVY);
            return true;
        }
        report("Timing the renderer");
        enter(ST_RENDERER);
        return true;
    case ST_RENDERER:
        set_view(CLASSIC); // the renderer test takes the frame drawn last
        app_state_load(t.busiest[CLASSIC].state);
        run_full(t.busiest[CLASSIC].frame);
        if (!t.host.renderer || !t.host.renderer()) report("The renderer test is not in this build.");
        enter(ST_HEAVY);
        return true;
    case ST_HEAVY: // one scene
        if (!t.heavy_begun && !next_heavy()) {
            enter(ST_FINISH);
            return true;
        }
        t.heavy_begun = true;
        if (step_play()) return true;
        t.heavy_begun = false;
        choose_wide();
        say_heavy_frames();
        t.view = 0, t.nth_way = 0, t.depth = TARGET;
        t.s[S_ROLL].n = 0;
        if (next_heavy_view()) enter(ST_HEAVY_ROLL);
        else t.heavy++; // not reached
        return true;
    case ST_HEAVY_ROLL: // both views of it
        step_roll();
        if (++t.at < HEAVY_ROUNDS && spent() < (t.game.old ? OLD_ROLL_BUDGET_MS : HEAVY_BUDGET_MS)) return true;
        snprintf(name, sizeof name, "Rollback %d, %s, %s%s", t.depth_of[TARGET], t.host.heavy_name[t.heavy], view_name[t.view], way() == NO_PICTURE ? no_picture : "");
        t.heavy_roll[t.heavy][t.view][way()] = say_stats(true, name, S_ROLL);
        t.s[S_ROLL].n = 0;
        if (t.game.old && !t.nth_way++) {
            enter(ST_HEAVY_ROLL);
            return true;
        }
        t.nth_way = 0;
        t.view++;
        if (next_heavy_view()) {
            enter(ST_HEAVY_ROLL);
        } else {
            t.heavy++;
            enter(ST_HEAVY);
        }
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
    static const char *const names[] = {"", "Checking the console", "Starting the game", "Playing", "Snapshots", "Picture sizes", "Address 0",
                                        "Rollbacks", "Second core", "Renderer", "Heavy rooms", "Heavy rooms", "Finishing"};
    return names[t.stage];
}

float speedtest_progress(void) {
    // Share of the whole at which each stage begins.
    static const float from[] = {0, 0, 0.05f, 0.06f, 0.28f, 0.33f, 0.38f, 0.39f, 0.75f, 0.77f, 0.8f, 0.8f, 1, 1};
    double f = 0;
    if (t.stage == ST_OFF) return t.lines ? 1 : 0;
    if (t.stage == ST_HARDWARE) f = t.at / 5.0;
    if (t.stage == ST_PLAY) f = (t.scene + (t.there ? (double)t.scene_at / SCENE_FRAMES : 0)) / SPEED_SCENES;
    if (t.stage == ST_PARTS) f = (double)t.at / PART_ROUNDS;
    if (t.stage == ST_SIZES) f = (t.size + (double)t.at / SIZE_ROUNDS) / SIZES;
    if (t.stage == ST_ZERO) f = (double)t.at / ZERO_ROUNDS;
    if (t.stage == ST_SHARE) f = (double)t.at / SHARE_ROUNDS;
    if (t.stage == ST_ROLL)
        f = ((t.view * WAYS_MEASURED + t.nth_way) * t.depths + t.depth + (double)t.at / rounds_of(way())) / (t.depths * WAYS_MEASURED) /
            (t.busiest[t.of_view[WIDE]].found ? VIEWS : 1);
    if (t.stage == ST_HEAVY || t.stage == ST_HEAVY_ROLL) {
        f = t.stage == ST_HEAVY ? (t.heavy_begun && t.there ? 0.5 * t.scene_at / SCENE_FRAMES : 0) : 0.5 + (t.view + (t.nth_way + (double)t.at / HEAVY_ROUNDS) / (t.game.old ? WAYS_MEASURED : 1)) / (2 * VIEWS);
        return 0.8f + 0.2f * (float)((t.heavy + (f > 1 ? 1 : f)) / (t.host.heavy ? t.host.heavy : 1));
    }
    if (f > 1) f = 1;
    return from[t.stage] + (float)f * (from[t.stage + 1] - from[t.stage]);
}

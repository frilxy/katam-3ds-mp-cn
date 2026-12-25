// Tests speedtest.c with a made-up clock and a made-up game.
#include "../source/app.h"
#include "../source/speedtest.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *__asan_default_options(void) { return "allocator_may_return_null=1"; } // one test asks for too much

static unsigned long checks;
#define CHECK(c)                                                       \
    do {                                                               \
        checks++;                                                      \
        if (!(c)) printf("FAILED line %d: %s\n", __LINE__, #c), exit(1); \
    } while (0)

// --- The game: its state is one number, its costs are set by the test ------------

static struct {
    uint64_t now;            // microseconds
    double frame, replay, save, load; // milliseconds
    uint64_t state, sram_reads;
    bool running, started, refuse, leaky; // leaky: something outside the snapshot matters
    uint64_t outside;
    size_t size;
    int inits, exits, loads, slow_every, frames;
    int busy_scene, scene, scene_calls;
    // The wide view: asked for, given up until it is asked for again, the size drawn last.
    bool wide, given_up, was_wide, wide_leaks;
    int wide_scenes, flicker; // a bit for each scene large enough; every n-th wide frame is classic
    double wide_extra, note; // note: what a replay costs more while it is on
    int wide_frames;
    // The check of address 0: its cost in microseconds, and whether app_run_frame() leaves it out.
    double zero;
    bool by_hand;
    int zero_checks;
} f;

const bool app_is_stub = false;
const char app_name[] = "fake";
static void spend(double ms) { f.now += (uint64_t)(ms * 1000 + 0.5); }

bool app_init(const AppInit *in, char *err, size_t n) {
    CHECK(!f.running && in->rom && !in->sram);
    if (f.refuse) return snprintf(err, n, "No."), false;
    f.running = true, f.state = 77, f.inits++;
    return true;
}
void app_exit(void) { CHECK(f.running); f.running = false, f.exits++; }
void app_run_frame(const uint16_t keys[APP_PLAYERS], uint8_t cpu, uint32_t flags) {
    CHECK(f.running);
    bool full = !(flags & APP_NO_VIDEO);
    CHECK(full == !(flags & APP_NO_AUDIO));
    f.state = (f.state ^ keys[0] ^ (uint64_t)keys[3] << 20 ^ cpu) * 1099511628211u + 1;
    if (f.leaky) f.state += ++f.outside;
    f.frames++;
    double k = f.scene == f.busy_scene ? 2 : 1;
    if (f.slow_every && f.frames % f.slow_every == 0) k *= 5;
    spend((full ? f.frame : f.replay) * k + (f.wide ? f.note : 0));
    if (!full) return;
    if (!(f.wide_scenes >> f.scene & 1)) f.given_up = true;
    f.was_wide = f.wide && !f.given_up && !(f.flicker && ++f.wide_frames % f.flicker == 0);
    if (f.was_wide) spend(f.wide_extra);
    if (f.was_wide && f.wide_leaks) f.state++;
}
static uint16_t picture[APP_FB_W * APP_FB_H], wide_picture[APP_WIDE_W * APP_WIDE_H];
static void wide_set(bool on) { f.given_up = f.given_up && on && f.wide, f.wide = on; }
static void get_picture(AppPicture *p) {
    *p = f.was_wide ? (AppPicture){wide_picture, APP_WIDE_W, APP_WIDE_H, APP_WIDE_W, 80, 40, APP_WIDE_OK}
                    : (AppPicture){picture, APP_FB_W, APP_FB_H, APP_FB_W, 0, 0, f.wide ? APP_WIDE_ROOM : APP_WIDE_OFF};
}
static void zero_check(void) { CHECK(f.running && f.by_hand); f.zero_checks++, f.now += (uint64_t)f.zero; }
static void zero_by_hand(bool on) { f.by_hand = on; }
const uint16_t *app_framebuffer(void) { return picture; }
size_t app_audio(const int16_t **pcm) { *pcm = NULL; return 0; }
size_t app_sram_size(void) { return 0x10000; }
const uint8_t *app_sram(void) { f.sram_reads++; return NULL; }
size_t app_state_size(void) { return f.size; }
void app_state_save(void *p) { memcpy(p, &f.state, 8); memcpy((uint8_t *)p + 8, &f.scene, 4); ((uint8_t *)p)[f.size - 1] = 1; spend(f.save); }
void app_state_load(const void *p) { memcpy(&f.state, p, 8); memcpy(&f.scene, (const uint8_t *)p + 8, 4); f.loads++; spend(f.load); }
uint64_t app_state_hash(void) { return f.state; }

// --- The host ----------------------------------------------------------------------

static char log_text[40000];
static int hardware_steps, pictures, wide_pictures, renders;
static uint64_t ticks(void) { return f.now; }
static void write_log(const char *s) {
    CHECK(strlen(log_text) + strlen(s) + 2 < sizeof log_text);
    strcat(strcat(log_text, s), "\n");
}
static bool hardware(int step) {
    if (step == 3) return false;
    CHECK(step == hardware_steps++);
    speedtest_say(true, "Part %d: good", step);
    return true;
}
static void show_picture(const AppPicture *p) {
    bool wide = p->width == APP_WIDE_W;
    CHECK(p->pixels == (wide ? wide_picture : picture) && p->stride == p->width && p->height == (wide ? APP_WIDE_H : APP_FB_H));
    pictures++, wide_pictures += wide;
}
static bool renderer(void) { CHECK(!f.was_wide && !f.by_hand); renders++; return true; }
static int attempts = 4; // before a scene is reached
static bool scene(int i) {
    CHECK(i >= 0 && i < SPEED_SCENES);
    f.scene = i;
    return ++f.scene_calls % attempts == 0;
}

static uint8_t rom[4];
static SpeedHost host;
static SpeedGame game;

static void reset(void) {
    memset(&f, 0, sizeof f);
    f.frame = 3, f.replay = 0.5, f.save = 0.4, f.load = 0.4, f.size = 1003, f.busy_scene = -1;
    f.wide_scenes = 0x5C, f.wide_extra = 1, f.zero = 7;
    host = (SpeedHost){.ticks = ticks, .ticks_per_ms = 1000, .write = write_log, .hardware = hardware, .scenes = SPEED_SCENES,
                       .scene = scene, .picture = show_picture, .renderer = renderer, .wide_set = wide_set,
                       .get_picture = get_picture, .zero_check = zero_check, .zero_by_hand = zero_by_hand};
    game = (SpeedGame){.rom = rom, .rom_size = sizeof rom};
    log_text[0] = 0;
    hardware_steps = pictures = wide_pictures = renders = 0;
}

static bool logged(const char *s) { return strstr(log_text, s) != NULL; }
static bool starts(int line, const char *s) { return !strncmp(speedtest_line(line), s, strlen(s)); }
static bool shown(const char *s) {
    for (int i = 0; i < speedtest_line_count(); i++)
        if (!strcmp(speedtest_line(i), s)) return true;
    return false;
}

static double run_all(void) {
    uint64_t from = f.now;
    float last = 0;
    CHECK(speedtest_start(&host, &game) == NULL && speedtest_running());
    CHECK(speedtest_start(&host, &game) != NULL); // once at a time
    while (speedtest_step()) {
        CHECK(speedtest_progress() >= last && speedtest_progress() <= 1 && *speedtest_stage());
        last = speedtest_progress();
        f.now = (f.now / 16740 + 1) * 16740; // the next refresh
    }
    CHECK(!speedtest_running() && !speedtest_step() && speedtest_progress() == 1);
    CHECK(speedtest_line_count() <= SPEED_LINES);
    return (double)(f.now - from) / 1e6;
}

static void test_verdicts(void) {
    // A round is load + n * (replay + save) + frame = 0.4 + n * (replay + 0.4) + 3 ms, and 1 ms more if wide.
    static const struct { double replay; const char *classic, *wide; } cases[] = {
        {0.37, "PASS, 16", "PASS, 16"}, {0.38, "PASS, 16", "PASS, 12"}, {0.43, "PASS, 16", "PASS, 12"},
        {0.44, "PASS, 12", "PASS, 12"}, {0.62, "PASS, 12", "PASS, 12"}, {0.63, "PASS, 12", "PASS, 8"}, {0.71, "PASS, 12", "PASS, 8"}, {0.72, "PASS, 8", "PASS, 8"},
        {1.142, "PASS, 8", "PASS, 8"}, {1.143, "PASS, 8", "FAIL"}, {1.267, "PASS, 8", "FAIL"}, {1.268, "FAIL", "FAIL"}, {9, "FAIL", "FAIL"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char classic[40], wide[40];
        reset();
        f.replay = cases[i].replay;
        double secs = run_all();
        snprintf(classic, sizeof classic, "Classic view: %s", cases[i].classic);
        snprintf(wide, sizeof wide, "Wide view: %s", cases[i].wide);
        CHECK(starts(0, classic) && starts(1, wide));
        CHECK(secs > 15 && secs < 80);
        CHECK(hardware_steps == 3 && renders == 1 && pictures > 1000 && wide_pictures > 500);
        CHECK(f.inits == 1 && f.exits == 1 && !f.running && !f.sram_reads && !f.by_hand && !f.wide);
        CHECK(logged("END\n") && !logged("WRONG") && !logged("EMULATOR"));
        CHECK(shown("Wide frames: 450 of 450 in the rollbacks") || cases[i].replay > 2);
    }
    // Everything slow at once.
    reset();
    f.frame = 40, f.replay = 30, f.save = f.load = 5, f.wide_extra = 20, f.zero = 900;
    CHECK(run_all() < 85);
    CHECK(starts(0, "Classic view: FAIL") && starts(1, "Wide view: FAIL"));
    reset();
    f.frame = 7, f.replay = 1.5, f.wide_extra = 3;
    CHECK(run_all() < 70);
    // So slow that a scene is over after its first blocks: still one of each view.
    reset();
    f.frame = 160, f.wide_scenes = 0x7F;
    run_all();
    CHECK(starts(0, "Classic view: FAIL") && starts(1, "Wide view: FAIL"));
    // One slow replay in about 12 rounds: the average would still fit.
    reset();
    f.replay = 0.41, f.slow_every = 200;
    run_all();
    CHECK(starts(0, "Classic view: PASS, 12") && logged("Rollback 16, classic  16."));
}

static void test_numbers(void) {
    reset();
    run_all();
    // Four scenes with five wide blocks each: 340 frames.
    CHECK(logged("Frame, classic view    3.00 / 3.00 / 3.00 ms, 1445 samples"));
    CHECK(logged("Frame, wide view       4.00 / 4.00 / 4.00 ms, 340 samples") && logged(" and 340 of 1785 while playing"));
    CHECK(logged("Same frame, classic    3.00 / 3.00") && logged("Same frame, wide       4.00 / 4.00"));
    CHECK(logged("Restore                0.40 / 0.40 / 0.40 ms, 100 samples"));
    CHECK(logged("Rollback 12, classic  14.20 / 14.20 / 14.20 ms, 150 samples"));
    CHECK(logged("Rollback 12, wide     15.20 / 15.20 / 15.20 ms, 150 samples"));
    CHECK(!strcmp(speedtest_line(2), "Milliseconds\taverage / 99% / worst"));
    CHECK(!strcmp(speedtest_line(99), "") && !strcmp(speedtest_line(-1), ""));
    // One frame in 50 is slow: seen at the 99th percentile. One in 200: only as the worst.
    reset();
    host.wide_set = NULL;
    f.slow_every = 50;
    run_all();
    CHECK(logged("Frame, classic view    3.24 / 15.00 / 15.00") || logged("Frame, classic view    3.23 / 15.00 / 15.00"));
    reset();
    host.wide_set = NULL;
    f.slow_every = 200;
    run_all();
    CHECK(logged(" / 3.00 / 15.00 ms, 1785 samples"));
    // The rollbacks of each view use its busiest scene.
    reset();
    f.busy_scene = 4;
    run_all();
    CHECK(logged("Busiest moment, classic: scene 5,") && logged("Busiest moment, wide: scene 5,") && logged("6.00 ms a frame"));
    CHECK(logged("7.00 ms a frame"));
    reset();
    f.busy_scene = 1; // too small for the wide view
    run_all();
    CHECK(logged("Busiest moment, classic: scene 2,") && logged("Busiest moment, wide: scene 3,"));
}

static void test_wide(void) {
    // A library without it.
    for (int half = 0; half < 2; half++) {
        reset();
        if (half) host.get_picture = NULL;
        else host.wide_set = NULL;
        run_all();
        CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view not included") && !wide_pictures);
        CHECK(logged("Rollback 16, classic") && !logged("Rollback 16, wide") && !logged("Frame, wide view") && !logged("Wide frames"));
    }
    // No room is large enough.
    reset();
    f.wide_scenes = 0;
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: never active, not judged") && !wide_pictures);
    CHECK(shown("Wide frames: 0 of 0 in the rollbacks"));
    // All are.
    reset();
    f.wide_scenes = 0x7F;
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: PASS") && logged("wide view       4.00 / 4.00 / 4.00 ms, 595 samples"));
    // The view falls back now and then: no verdict from a mixture.
    reset();
    f.flicker = 20;
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: not judged") && !logged("WRONG"));
    reset();
    f.flicker = 10; // in every block
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: never active, not judged"));
    // Each view repeats its own moment.
    reset();
    f.busy_scene = 1;
    run_all();
    CHECK(logged("Rollback 8, classic   17.60 /") && logged("Rollback 8, wide      11.60 /"));
    // The parts of a rollback are timed in the classic view.
    reset();
    f.note = 0.1;
    run_all();
    CHECK(logged("Replayed frame         0.50 / 0.50 / 0.50") && logged("Rollback 8, wide      12.50 /"));
    // It must not change the game.
    reset();
    f.wide_leaks = true;
    run_all();
    CHECK(starts(2, "WRONG: a replay in the wide view") && !logged("WRONG: a replay ended"));
    // The setting is kept.
    for (int on = 0; on < 2; on++) {
        reset();
        game.wide = on, f.wide = !on;
        run_all();
        CHECK(f.wide == on);
    }
}

static void test_zero(void) {
    reset();
    run_all();
    CHECK(f.zero_checks == 360 && shown("Check of address 0\t7.0 us, good") && logged(" Not above 20 microseconds. 12 replays spend 0.08 ms"));
    reset();
    f.zero = 20;
    run_all();
    CHECK(shown("Check of address 0\t20.0 us, good"));
    reset();
    f.zero = 21;
    run_all();
    CHECK(shown("Check of address 0\t21.0 us, ABOVE 20") && logged(" ABOVE 20 microseconds. 12 replays spend 0.25 ms"));
    CHECK(logged("Rollback 12, classic  14.20")); // timed apart from the rollbacks
    reset();
    f.zero = 50, host.emulator = true;
    run_all();
    CHECK(shown("Check of address 0\t50.0 us") && !logged("ABOVE") && !logged("Not above"));
    for (int half = 0; half < 2; half++) {
        reset();
        if (half) host.zero_by_hand = NULL;
        else host.zero_check = NULL;
        run_all();
        CHECK(!f.zero_checks && logged("Check of the page at address 0: not in this build") && starts(0, "Classic view: PASS"));
    }
}

static void test_running_game(void) {
    reset();
    f.running = true, f.state = 123456;
    game = (SpeedGame){.game_running = true, .cpu_mask = 14};
    run_all();
    CHECK(f.running && f.state == 123456 && !f.inits && !f.exits && !f.scene_calls && !f.sram_reads);
    CHECK(logged("back where it was: yes"));
}

static void test_refusals(void) {
    reset();
    game.online = true;
    CHECK(strstr(speedtest_start(&host, &game), "online") && !speedtest_running() && !log_text[0] && !speedtest_step());
    reset();
    game.rom = NULL;
    CHECK(speedtest_start(&host, &game) && !speedtest_running());
    reset();
    f.refuse = true;
    run_all();
    CHECK(logged("Reason: No.") && logged("STOPPED") && !f.exits);
    reset();
    f.size = SIZE_MAX / 64;
    run_all();
    CHECK(logged("Not enough memory") && f.exits == 1);
    reset();
    f.leaky = true;
    run_all();
    CHECK(starts(2, "WRONG: a replay ended"));
    reset();
    host.emulator = true;
    run_all();
    CHECK(starts(0, "EMULATOR") && starts(1, "Classic view: not judged") && starts(2, "Wide view: not judged") && !logged("PASS") && !logged("FAIL") && logged("not judged"));
    // Nothing optional at all.
    reset();
    host = (SpeedHost){.ticks = ticks, .ticks_per_ms = 1000};
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view not included") && !log_text[0]);
}

// Scenes reached late, at any point of a block: every block is still whole.
static void test_late_scenes(void) {
    for (attempts = 1; attempts <= 250; attempts += 3) {
        reset();
        host.wide_set = NULL;
        run_all();
        CHECK(logged("Frame, classic view    3.00 / 3.00 / 3.00 ms, 1785 samples"));
        CHECK(logged(", 3.00 ms a frame") && logged("PASS"));
    }
    attempts = 4;
}

static bool never(int i) { (void)i; return false; }

static void test_stuck_scene(void) {
    reset();
    host.scene = never;
    host.scenes = 1; // the other scenes are where the players are
    run_all();
    CHECK(logged("scene 1 could not be reached") && logged("PASS"));
    reset();
    host.scene = never;
    run_all();
    CHECK(logged("The game could not be played.") && logged("STOPPED") && f.exits == 1);
}

static void test_cancel(void) {
    for (int own = 0; own < 2; own++)
        for (int at = 0, over = 0; !over; at += at < 40 ? 1 : 37) {
            reset();
            if (!own) f.running = true, f.state = 99, game = (SpeedGame){.game_running = true, .wide = true};
            CHECK(!speedtest_start(&host, &game));
            for (int i = 0; i < at && !over; i++) over = !speedtest_step();
            speedtest_cancel();
            speedtest_cancel();
            CHECK(!speedtest_running() && !speedtest_step() && speedtest_line_count() <= SPEED_LINES);
            CHECK(f.running == !own && f.inits == f.exits && (own || f.state == 99));
            CHECK(!f.by_hand && (own || !at || f.wide == (f.loads > 0)));
            CHECK(over || logged("CANCELLED"));
        }
}

int main(void) {
    test_verdicts();
    test_numbers();
    test_wide();
    test_zero();
    test_running_game();
    test_refusals();
    test_late_scenes();
    test_stuck_scene();
    test_cancel();
    printf("speed test: all passed, %lu checks\n", checks);
    return 0;
}

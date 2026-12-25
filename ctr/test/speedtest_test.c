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
    spend((full ? f.frame : f.replay) * k);
}
static uint16_t picture[APP_FB_W * APP_FB_H];
const uint16_t *app_framebuffer(void) { return picture; }
size_t app_audio(const int16_t **pcm) { *pcm = NULL; return 0; }
size_t app_sram_size(void) { return 0x10000; }
const uint8_t *app_sram(void) { f.sram_reads++; return NULL; }
size_t app_state_size(void) { return f.size; }
void app_state_save(void *p) { memcpy(p, &f.state, 8); ((uint8_t *)p)[f.size - 1] = 1; spend(f.save); }
void app_state_load(const void *p) { memcpy(&f.state, p, 8); f.loads++; spend(f.load); }
uint64_t app_state_hash(void) { return f.state; }

// --- The host ----------------------------------------------------------------------

static char log_text[40000];
static int hardware_steps, pictures, renders;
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
static void show_picture(const uint16_t *p) { CHECK(p == picture); pictures++; }
static bool renderer(void) { renders++; return true; }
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
    host = (SpeedHost){ticks, 1000, false, write_log, hardware, SPEED_SCENES, scene, show_picture, renderer};
    game = (SpeedGame){.rom = rom, .rom_size = sizeof rom};
    log_text[0] = 0;
    hardware_steps = pictures = renders = 0;
}

static bool logged(const char *s) { return strstr(log_text, s) != NULL; }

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
    // A round is load + n * (replay + save) + frame = 0.4 + n * (replay + 0.4) + 3 ms.
    static const struct { double replay; const char *verdict; } cases[] = {
        {0.43, "PASS: 16"}, {0.44, "PASS: 12"}, {0.71, "PASS: 12"}, {0.72, "PASS: 8"}, {1.267, "PASS: 8"}, {1.268, "FAIL"}, {9, "FAIL"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        reset();
        f.replay = cases[i].replay;
        double secs = run_all();
        CHECK(!strncmp(speedtest_line(0), cases[i].verdict, strlen(cases[i].verdict)));
        CHECK(secs > 15 && secs < 75);
        CHECK(hardware_steps == 3 && renders == 1 && pictures > 1000);
        CHECK(f.inits == 1 && f.exits == 1 && !f.running && !f.sram_reads);
        CHECK(logged("END\n") && !logged("WRONG") && !logged("EMULATOR"));
    }
}

static void test_numbers(void) {
    reset();
    run_all();
    CHECK(logged("Normal frame     3.00 / 3.00 / 3.00 ms, 1785 samples"));
    CHECK(logged("Restore          0.40 / 0.40 / 0.40 ms, 100 samples"));
    CHECK(logged("Rollback 12     14.20 / 14.20 / 14.20 ms, 200 samples"));
    CHECK(!strcmp(speedtest_line(4), "Milliseconds\taverage / 99% / worst"));
    CHECK(!strcmp(speedtest_line(99), "") && !strcmp(speedtest_line(-1), ""));
    // One frame in 50 is slow: seen at the 99th percentile. One in 200: only as the worst.
    reset();
    f.slow_every = 50;
    run_all();
    CHECK(logged("Normal frame     3.24 / 15.00 / 15.00") || logged("Normal frame     3.23 / 15.00 / 15.00"));
    reset();
    f.slow_every = 200;
    run_all();
    CHECK(logged(" / 3.00 / 15.00 ms, 1785 samples"));
    // The rollbacks use the busiest scene.
    reset();
    f.busy_scene = 4;
    run_all();
    CHECK(logged("Busiest moment: scene 5,") && logged("6.00 ms a frame"));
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
    CHECK(!strncmp(speedtest_line(1), "WRONG", 5));
    reset();
    host.emulator = true;
    run_all();
    CHECK(!strncmp(speedtest_line(0), "EMULATOR", 8) && !logged("PASS") && !logged("FAIL") && logged("not judged"));
    // Nothing optional at all.
    reset();
    host = (SpeedHost){.ticks = ticks, .ticks_per_ms = 1000};
    run_all();
    CHECK(!strncmp(speedtest_line(0), "PASS", 4) && !log_text[0]);
}

// Scenes reached late, at any point of a block: every block is still whole.
static void test_late_scenes(void) {
    for (attempts = 1; attempts <= 250; attempts += 3) {
        reset();
        run_all();
        CHECK(logged("Normal frame     3.00 / 3.00 / 3.00 ms, 1785 samples"));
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
            if (!own) f.running = true, f.state = 99, game = (SpeedGame){.game_running = true};
            CHECK(!speedtest_start(&host, &game));
            for (int i = 0; i < at && !over; i++) over = !speedtest_step();
            speedtest_cancel();
            speedtest_cancel();
            CHECK(!speedtest_running() && !speedtest_step() && speedtest_line_count() <= SPEED_LINES);
            CHECK(f.running == !own && f.inits == f.exits && (own || f.state == 99));
            CHECK(over || logged("CANCELLED"));
        }
}

int main(void) {
    test_verdicts();
    test_numbers();
    test_running_game();
    test_refusals();
    test_late_scenes();
    test_stuck_scene();
    test_cancel();
    printf("speed test: all passed, %lu checks\n", checks);
    return 0;
}

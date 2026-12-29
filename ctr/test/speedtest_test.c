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
    double save_lean, load_lean;
    uint64_t state, sram_reads;
    bool running, started, refuse, leaky; // leaky: something outside the snapshot matters
    uint64_t outside;
    size_t size;
    int inits, exits, loads, slow_every, frames;
    int busy_scene, scene, scene_calls;
    // The wide view: asked for, given up until it is asked for again, the size drawn last.
    bool wide, given_up, was_wide, wide_leaks;
    int wide_scenes, middle_scenes, flicker; // a bit for each scene large enough, and for 268x160; every n-th wide frame is classic
    double wide_extra, note; // note: what a replay costs more while it is on
    int wide_frames;
    // The check of address 0: its cost in microseconds, and whether app_run_frame() leaves it out.
    double zero;
    bool by_hand;
    int zero_checks;
    bool glide;
    int glides;
    // The graphics chip: how long it works on a picture, and until when.
    double chip;
    uint64_t chip_done;
} f;

const bool app_is_stub = false;
#define SOUND 0.1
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
    bool sound = !(flags & APP_NO_AUDIO);
    f.state = (f.state ^ keys[0] ^ (uint64_t)keys[3] << 20 ^ cpu) * 1099511628211u + 1;
    if (f.leaky) f.state += ++f.outside;
    f.frames++;
    if (full && f.now < f.chip_done) f.now = f.chip_done; // draws where the graphics chip still reads
    double k = f.scene == f.busy_scene ? 2 : 1;
    if (f.slow_every && f.frames % f.slow_every == 0) k *= 5;
    // A picture costs what a full frame costs more than a replay and its sound.
    spend((f.replay + (full ? f.frame - f.replay - SOUND : 0) + (sound ? SOUND : 0)) * k + (f.wide ? f.note : 0));
    if (!full) return;
    if (!(f.wide_scenes >> f.scene & 1)) f.given_up = true;
    f.was_wide = f.wide && !f.given_up && !(f.flicker && ++f.wide_frames % f.flicker == 0);
    if (f.was_wide) spend(f.wide_extra * (f.middle_scenes >> f.scene & 1 ? 0.5 : 1));
    if (f.was_wide && f.wide_leaks) f.state++;
}
#define MIDDLE_W 268
static uint16_t picture[APP_FB_W * APP_FB_H], wide_picture[APP_WIDE_W * APP_WIDE_H];
static void wide_set(bool on) { f.given_up = f.given_up && on && f.wide, f.wide = on; }
static void get_picture_plain(AppPicture *p);
static void get_picture(AppPicture *p) { get_picture_plain(p), p->for_chip = f.chip > 0; }
static void get_picture_plain(AppPicture *p) {
    if (f.was_wide && f.middle_scenes >> f.scene & 1) *p = (AppPicture){wide_picture, MIDDLE_W, APP_FB_H, MIDDLE_W, 14, 0, APP_WIDE_OK, APP_BGR555, false};
    else *p = f.was_wide ? (AppPicture){wide_picture, APP_WIDE_W, APP_WIDE_H, APP_WIDE_W, 80, 40, APP_WIDE_OK, APP_BGR555, false}
                    : (AppPicture){picture, APP_FB_W, APP_FB_H, APP_FB_W, 0, 0, f.wide ? APP_WIDE_ROOM : APP_WIDE_OFF, APP_BGR555, false};
}
static void glide_set(bool on) { f.glide = on; }
static void misplace(void) { CHECK(f.running); f.state ^= 0x5555; }
static bool gliding(void) { CHECK(f.running && f.glide); f.glides++; return true; }
static void zero_check(void) { CHECK(f.running && f.by_hand); f.zero_checks++, f.now += (uint64_t)f.zero; }
static void zero_by_hand(bool on) { f.by_hand = on; }
const uint16_t *app_framebuffer(void) { return picture; }
size_t app_audio(const int16_t **pcm) { *pcm = NULL; return 0; }
size_t app_sram_size(void) { return 0x10000; }
const uint8_t *app_sram(void) { f.sram_reads++; return NULL; }
size_t app_state_size(void) { return f.size; }
// The last byte says how an image was made: 1 whole, 2 lean. The time to load it depends on that.
static void save(uint8_t *p, uint8_t kind, double ms) { memcpy(p, &f.state, 8); memcpy(p + 8, &f.scene, 4); p[f.size - 1] = kind; spend(ms); }
void app_state_save(void *p) { save(p, 1, f.save); }
void app_state_save_again(void *p) { CHECK(((uint8_t *)p)[f.size - 1] <= 2); save(p, 2, f.save_lean); } // cleared or written before
void app_state_load(const void *p) {
    uint8_t kind = ((const uint8_t *)p)[f.size - 1];
    CHECK(kind == 1 || kind == 2);
    memcpy(&f.state, p, 8); memcpy(&f.scene, (const uint8_t *)p + 8, 4); f.loads++; spend(kind == 1 ? f.load : f.load_lean);
}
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
    bool wide = p->width > APP_FB_W;
    int h = p->width == APP_WIDE_W ? APP_WIDE_H : APP_FB_H;
    CHECK(p->pixels == (wide ? wide_picture : picture) && p->stride == p->width && p->height == h);
    f.now += 40;
    f.chip_done = f.now + (uint64_t)(f.chip * 1000);
    pictures++, wide_pictures += wide;
}
static void picture_ticks(uint32_t *convert, uint32_t *flush) { *convert = 30, *flush = 10; }
static void settle(void) { if (f.now < f.chip_done) f.now = f.chip_done; }
static int kept; static bool keeps;
static void keep_caches(bool on) { keeps = on, kept += on; }
static bool renderer(void) { CHECK(!f.was_wide && !f.by_hand); renders++; return true; }
static bool sharing, spoiled; static int shares;
static bool share_begin(void) { CHECK(!sharing); return sharing = true; }
static bool shared(uint32_t *alone, uint32_t *both) { CHECK(sharing); *alone = 5000, *both = 4000; return ++shares % 3; }
static bool share_end(void) { CHECK(sharing); sharing = false; return !spoiled; }
static SpeedHost host;
static int attempts = 4; // before a scene is reached
static bool scene(int i) {
    CHECK(i >= 0 && i < SPEED_SCENES + host.heavy);
    f.scene = i;
    return ++f.scene_calls % attempts == 0;
}

static uint8_t rom[4];
static SpeedGame game;

static void reset(void) {
    memset(&f, 0, sizeof f);
    f.frame = 3, f.replay = 0.5, f.save = 0.4, f.load = 0.4, f.save_lean = 0.4, f.load_lean = 0.4, f.size = 1003, f.busy_scene = -1;
    f.wide_scenes = 0x5C, f.wide_extra = 1, f.zero = 7;
    host = (SpeedHost){.ticks = ticks, .ticks_per_ms = 1000, .write = write_log, .hardware = hardware, .scenes = SPEED_SCENES,
                       .scene = scene, .picture = show_picture, .settle = settle, .keep_caches = keep_caches, .picture_ticks = picture_ticks, .renderer = renderer, .share_begin = share_begin, .shared = shared, .share_end = share_end, .wide_set = wide_set,
                       .get_picture = get_picture, .glide_set = glide_set, .misplace = misplace, .gliding = gliding, .zero_check = zero_check, .zero_by_hand = zero_by_hand};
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

// A rollback of 12 is load + 14 replays + 4 saves + the new frame = 2 + 14 * replay + 3.04 ms and 1 ms more
// if wide; of 8 it is load + 10 replays + 3 saves. The old way: load + n * (replay + save) + frame.
static void test_verdicts(void) {
    static const struct { double replay; const char *classic, *wide; } cases[] = {
        {0.5, "PASS, 12", "PASS, 12"}, {0.764, "PASS, 12", "PASS, 12"}, {0.765, "PASS, 12", "PASS, 8"}, {0.835, "PASS, 12", "PASS, 8"},
        {0.836, "PASS, 8", "PASS, 8"}, {1.11, "PASS, 8", "PASS, 8"}, {1.12, "PASS, 8", "FAIL"}, {1.21, "PASS, 8", "FAIL"},
        {1.22, "FAIL", "FAIL"}, {2.5, "FAIL", "FAIL"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char classic[40], wide[40];
        reset();
        f.replay = cases[i].replay;
        double secs = run_all();
        snprintf(classic, sizeof classic, "Classic view: %s", cases[i].classic);
        snprintf(wide, sizeof wide, "Wide view: %s", cases[i].wide);
        if (!starts(0, classic) || !starts(1, wide)) printf("%g: %s, %s\n", f.replay, speedtest_line(0), speedtest_line(1));
        CHECK(starts(0, classic) && starts(1, wide));
        CHECK(secs > 15 && secs < 85);
        CHECK(hardware_steps == 3 && renders == 1 && pictures > 1000 && wide_pictures > 500);
        CHECK(f.inits == 1 && f.exits == 1 && !f.running && !f.sram_reads && !f.by_hand && !f.wide && !f.glide && f.glides > 200);
        CHECK(logged("END\n") && !logged("WRONG") && !logged("EMULATOR"));
        CHECK(shown("Wide frames: 400 of 400 in the rollbacks") || cases[i].replay > 0.7);
    }
    // Everything slow at once.
    reset();
    f.frame = 40, f.replay = 30, f.save = f.load = f.save_lean = f.load_lean = 5, f.wide_extra = 20, f.zero = 900, f.middle_scenes = 4;
    double slowest = run_all();
    if (slowest >= 90) printf("%.1f s\n", slowest);
    CHECK(slowest < 90);
    CHECK(starts(0, "Classic view: FAIL") && starts(1, "Wide view: FAIL"));
    // So slow that a scene is over after its first blocks: still one of each view.
    reset();
    f.frame = 160, f.wide_scenes = 0x7F;
    run_all();
    CHECK(starts(0, "Classic view: FAIL") && starts(1, "Wide view: FAIL"));
}

static void test_numbers(void) {
    reset();
    f.middle_scenes = 4; // scene 3
    run_all();
    // Four scenes with six wide blocks each, one of them in the middle size.
    if (getenv("SHOW")) puts(log_text);
    CHECK(logged("Frame, classic         3.04 / 3.04 / 3.04 ms, 1530 samples"));
    CHECK(logged("Frame, 268x160         3.54 / 3.54 / 3.54 ms, 90 samples") && logged("Frame, 400x240         4.04 / 4.04 / 4.04 ms, 270 samples"));
    CHECK(logged(" and 360 of 1890 while playing, 90 of them 268x160"));
    CHECK(logged("classic, game          0.50 / 0.50") && logged("classic, drawing       2.40 / 2.40") && logged("classic, sound         0.10 / 0.10"));
    CHECK(logged("268x160, drawing       2.90 / 2.90") && logged("400x240, drawing       3.40 / 3.40"));
    CHECK(logged("400x240, conversion    0.03 / 0.03") && logged("268x160, cache flush   0.01 / 0.01"));
    CHECK(logged("Busiest moment, 268x160: scene 3,"));
    CHECK(logged("Drawing by 1 core      5.00 / 5.00 / 5.00 ms, 40 samples") && logged("Drawing by 2 cores     4.00 / 4.00 / 4.00 ms, 40 samples") && !sharing);
    CHECK(logged("400x240, frame, caches emptied") && logged("400x240, frame, caches kept") && kept > 0 && !keeps);
    CHECK(logged("Restore                0.40 / 0.40 / 0.40 ms, 100 samples"));
    CHECK(logged("Lean snapshot          0.40 / 0.40 / 0.40 ms, 200 samples") && logged("Lean restore           0.40 / 0.40 / 0.40 ms, 100 samples"));
    CHECK(logged("Rollback 12, classic  12.04 / 12.04 / 12.04 ms, 150 samples") && logged("Rollback 8, classic    9.64 /"));
    CHECK(logged("Rollback 12, wide     13.04 / 13.04 / 13.04 ms, 150 samples"));
    CHECK(logged("Old way 12, classic   14.24 / 14.24 / 14.24 ms, 50 samples") && logged("Old way 8, wide       11.64 /"));
    CHECK(logged("Covers: rollbacks of 8 and 12 frames as net/rollback.h does them, a snapshot every 3 frames, 14 slots;"));
    CHECK(logged("Rollbacks after which somebody glided, wide: 150 of 150 with 8 frames, 150 of 150 with 12") && logged(" clean-ups in its rollbacks of 8 and 12 frames: "));
    CHECK(!strcmp(speedtest_line(2), "Milliseconds\taverage / 99% / worst"));
    spoiled = true;
    char good[sizeof log_text];
    strcpy(good, log_text);
    reset(), run_all();
    CHECK(logged("WRONG: a picture drawn by two cores is not the same.") && !sharing);
    spoiled = false;
    reset(), host.share_begin = NULL, run_all();
    CHECK(logged("by two cores: not tested") && !logged("Drawing by 1") && !logged("WRONG"));
    shares = 0;
    reset(), f.middle_scenes = 4, run_all();
    CHECK(!strcmp(good, log_text));
    CHECK(!strcmp(speedtest_line(99), "") && !strcmp(speedtest_line(-1), ""));
    // With the graphics chip at work after each picture: not one time is different.
    static char before[sizeof log_text];
    strcpy(before, log_text);
    for (char *at; (at = strstr(before, "conversion ")) != NULL;) memcpy(at, "to the chip", 11);
    for (int waits = 1; waits >= 0; waits--) {
        reset();
        f.middle_scenes = 4, f.chip = 1;
        if (!waits) host.settle = NULL;
        run_all();
        CHECK((strcmp(log_text, before) == 0) == waits); // without the wait the test has to notice
    }
    // One frame in 50 is slow: seen at the 99th percentile. One in 200: only as the worst.
    reset();
    host.wide_set = NULL;
    f.slow_every = 50;
    run_all();
    CHECK(logged(" / 15.04 / 15.04 ms, 1890 samples"));
    reset();
    host.wide_set = NULL;
    f.slow_every = 200;
    run_all();
    CHECK(logged(" / 3.04 / 15.04 ms, 1890 samples"));
    // The rollbacks of each view use its busiest scene.
    reset();
    f.busy_scene = 4;
    run_all();
    CHECK(logged("Busiest moment, classic: scene 5,") && logged("Busiest moment, 400x240: scene 5,") && logged("6.04 ms a frame"));
    CHECK(logged("7.04 ms a frame"));
    reset();
    f.busy_scene = 1; // too small for the wide view
    run_all();
    CHECK(logged("Busiest moment, classic: scene 2,") && logged("Busiest moment, 400x240: scene 3,"));
}

// The heavy scenes come last and have numbers of their own: all the others stay the same.
static void with_heavy(void) {
    host.heavy = 3, host.heavy_name[0] = "Room 918", host.heavy_name[1] = "Rooms A", host.heavy_name[2] = "Rooms B";
    f.wide_scenes |= 7 << SPEED_SCENES;
}

// Lean and whole copies: which line shows which. The whole ones are 2 and 3 ms slower here.
static void test_lean(void) {
    reset();
    with_heavy();
    f.save = 2.4, f.load = 3.4;
    run_all();
    CHECK(logged("Snapshot               2.40 / 2.40 / 2.40 ms, 200 samples") && logged("Restore                3.40 / 3.40 / 3.40 ms, 100 samples"));
    CHECK(logged("Lean snapshot          0.40 / 0.40 / 0.40 ms, 200 samples") && logged("Lean restore           0.40 / 0.40 / 0.40 ms, 100 samples"));
    CHECK(logged("Replayed frame         0.50 / 0.50 / 0.50 ms, 200 samples"));
    CHECK(shown("Lean snapshot\t0.40 / 0.40 / 0.40") && shown("Lean restore\t0.40 / 0.40 / 0.40"));
    CHECK(logged("Rollback 12, classic  12.04 / 12.04 / 12.04 ms, 150 samples") && logged("Rollback 12, wide     13.04 / 13.04 / 13.04 ms, 150 samples"));
    CHECK(logged("Rollback 12, Room 918, classic 12.04 /"));
    CHECK(logged("Old way 12, classic   41.24 / 41.24 / 41.24 ms,") && logged("Old way 8, wide       30.64 /"));
    CHECK(speedtest_line_count() < SPEED_LINES); // none is lost
}

static void test_wide(void) {
    // A library without it.
    for (int half = 0; half < 2; half++) {
        reset();
        if (half) host.get_picture = NULL;
        else host.wide_set = NULL;
        run_all();
        CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view not included") && !wide_pictures);
        CHECK(logged("Rollback 12, classic") && !logged("Rollback 12, wide") && !logged("Frame, 400x240") && !logged("Wide frames"));
    }
    // No room is large enough.
    reset();
    f.wide_scenes = 0;
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: never active, not judged") && !wide_pictures);
    CHECK(shown("Wide frames: 0 of 0 in the rollbacks"));
    // Only for the middle size: that is a wide view too.
    reset();
    f.middle_scenes = 0x7F;
    run_all();
    CHECK(starts(1, "Wide view: PASS, 12") && shown("Wide frames: 400 of 400 in the rollbacks") && !logged("Frame, 400x240"));
    CHECK(logged("Rollback 12, wide     12.54 /"));
    // All are.
    reset();
    f.wide_scenes = 0x7F;
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: PASS") && logged("Frame, 400x240         4.04 / 4.04 / 4.04 ms, 630 samples"));
    // The busier of the two wide sizes is judged.
    reset();
    f.middle_scenes = 0x10, f.busy_scene = 4;
    run_all();
    CHECK(logged("Rollback 12, wide     22.08 /") || logged("Rollback 12, wide     22.5"));
    // The view falls back now and then: no verdict from a mixture.
    reset();
    f.flicker = 20;
    host.keep_caches = NULL; // so that some of the rollbacks meet a small one
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: not judged") && !logged("WRONG"));
    reset();
    f.flicker = 10; // in every block
    run_all();
    CHECK(starts(0, "Classic view: PASS") && starts(1, "Wide view: never active, not judged"));
    // The parts of a rollback are timed in the classic view.
    reset();
    f.note = 0.1;
    run_all();
    CHECK(logged("Replayed frame         0.50 / 0.50 / 0.50") && logged("Rollback 8, wide      11.74 /"));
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
    f.zero = 21;
    run_all();
    CHECK(shown("Check of address 0\t21.0 us, ABOVE 20") && logged(" ABOVE 20 microseconds. 12 replays spend 0.25 ms"));
    CHECK(logged("Rollback 12, classic  12.04")); // timed apart from the rollbacks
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

static bool never_heavy(int i) { return i < SPEED_SCENES && scene(i); }

// Scenes reached late, at any point of a block: every block is still whole.
static void test_late_scenes(void) {
    for (attempts = 1; attempts <= 250; attempts += 3) {
        reset();
        host.wide_set = NULL;
        run_all();
        CHECK(logged("Frame, classic         3.04 / 3.04 / 3.04 ms, 1890 samples"));
        CHECK(logged(", 3.04 ms a frame") && logged("PASS"));
    }
    attempts = 4;
}

static void test_heavy(void) {
    static char without[sizeof log_text];
    reset();
    f.busy_scene = 8; // one of them, twice as slow
    double before = run_all();
    strcpy(without, log_text);
    reset();
    f.busy_scene = 8;
    with_heavy();
    double after = run_all();
    CHECK(after > before + 5 && after < before + 25);
    // Every line of the test without them is there, in the same order, but for the time spent and the memory.
    char *at = log_text;
    for (char *line = strtok(without, "\n"); line; line = strtok(NULL, "\n")) {
        char *found = strstr(at, line);
        if (!found) printf("missing: %s\n", line);
        CHECK(found && found >= at);
        at = found + strlen(line);
    }
    CHECK(logged("Then 3 heavy scenes") && logged("Room 918: frame, 400x240") && logged("Room 918: frame, classic"));
    CHECK(logged("Rollback 12, Room 918, classic 12.04 / 12.04 / 12.04 ms, 40 samples") && logged("Rollback 12, Room 918, wide 13.04 /"));
    CHECK(logged("Rollback 12, Rooms A, wide 2") && logged("12 frames back, Rooms A, wide: does not fit, -") && logged("12 frames back, Rooms B, wide: fits, +"));
    CHECK(starts(0, "Classic view: PASS, 12") && starts(1, "Wide view: PASS, 12"));
    CHECK(shown("Heavy rooms, 12: classic 2/3, wide 2/3") && f.exits == 1 && !logged("WRONG") && !logged("another picture"));
    // Not reached, in a running game, without the wide view, in a leaky one.
    reset();
    with_heavy();
    host.scene = never_heavy;
    run_all();
    CHECK(logged(" scene 8 could not be reached") && logged(" scene 10 could not be reached") && logged("END") && !logged("Heavy rooms, 12: classic"));
    reset();
    with_heavy();
    f.running = true;
    game = (SpeedGame){.game_running = true};
    run_all();
    CHECK(!f.scene_calls && !logged("eavy"));
    reset();
    with_heavy();
    host.wide_set = NULL;
    run_all();
    CHECK(shown("Heavy rooms, 12: classic 3/3") && !logged("Rollback 12, Rooms A, wide"));
    reset();
    with_heavy();
    f.leaky = true;
    run_all();
    CHECK(logged("WRONG: a replay in a heavy room"));
    reset();
    with_heavy();
    host.emulator = true;
    run_all();
    CHECK(logged("Heavy rooms: not judged") && !logged("fits,"));
    // Everything slow at once: below two minutes.
    reset();
    with_heavy();
    f.frame = 40, f.replay = 30, f.save = f.load = f.save_lean = f.load_lean = 5, f.wide_extra = 20, f.zero = 900, f.middle_scenes = 4;
    double slowest = run_all();
    if (slowest >= 120) printf("%.1f s\n", slowest);
    CHECK(slowest < 120);
}

// As an Old 3DS, with the times expected there.
static void test_old(void) {
    reset();
    with_heavy();
    game.old = true;
    f.frame = 10, f.replay = 1.5, f.save = 4.6, f.load = 6.5, f.save_lean = 2.3, f.load_lean = 3.2, f.wide_extra = 4;
    double secs = run_all();
    if (getenv("SHOW")) printf("%s%.0f s\n", log_text, secs);
    CHECK(secs > 40 && secs < 130 && !renders && speedtest_line_count() < SPEED_LINES);
    CHECK(shown("As an Old 3DS: 268 MHz, no L2 cache") && starts(0, "Classic view: up to 2 frames back fit") && starts(1, "Wide view: up to 2 "));
    CHECK(logged("AS AN OLD 3DS") && logged("rollbacks of 2, 4, 8 and 12 frames") && !logged("Old way") && !logged("a snapshot after every frame") && !logged("PASS") && !logged("FAIL"));
    CHECK(logged("Rollback 2, classic") && logged("Rollback 4, wide") && logged("Rollback 8, classic") && logged("Rollback 12, wide"));
    CHECK(logged("Rollback 4, Rooms B, classic") && logged("Rollback 4, Rooms B, wide") && shown("Heavy rooms, 4: classic 0/3, wide 0/3"));
    // Without a picture the new frame costs a replay and its sound: 3.2 + 4 * 1.5 + 2.3 + 1.6, and 3.2 + 6 * 1.5 + 2 * 2.3 + 1.6.
    CHECK(logged("Rollback 2, classic, no picture 13.10 / 13.10 / 13.10 ms") && logged("Rollback 4, wide, no picture 18.40 /") && logged("Rollback 12, wide, no picture 35.00 /"));
    CHECK(shown("Rollback 4, Rooms B, classic, no picture\t18.40 / 18.40 / 18.40") && logged("Rollback 4, Rooms B, wide, no picture 18.40 /"));
    CHECK(logged(" with 2 frames, ") && logged(" with 12\n") && logged(" clean-ups in its rollbacks of 2, 4, 8 and 12 frames: "));
    CHECK(logged("A real Old 3DS can only be slower"));
    reset();
    game.old = game.real = true;
    run_all();
    CHECK(logged("ON AN OLD 3DS.") && shown("On an Old 3DS") && !logged("slowed down") && !logged("can only be slower") && !renders);
    // With cheaper parts some depths fit: 2 is load + 4 replays + 1 save + the frame, 4 is 6 replays + 2 saves.
    reset();
    with_heavy();
    game.old = true;
    f.frame = 5, f.replay = 1, f.save = 9, f.load = 9, f.save_lean = 1, f.load_lean = 1.5, f.wide_extra = 3;
    run_all();
    // The pictures do not count: 8 is 1.5 + 10 + 3 + 1.1. With one, 4 would fit in the classic view and 2 in the wide one.
    CHECK(starts(0, "Classic view: up to 8 frames back fit") && starts(1, "Wide view: up to 8 frames back fit"));
    CHECK(shown("Heavy rooms, 4: classic 3/3, wide 3/3") && logged("\nFor comparison, with a picture:  4 frames back, wide: does not fit") && logged("\n 8 frames back, wide, no picture: fits, +"));
    CHECK(logged("\n 4 frames back, Rooms B, wide, no picture: fits") && logged("\nFor comparison, with a picture:  4 frames back, Rooms B, wide: does not fit"));
    // A New 3DS always draws.
    reset();
    run_all();
    CHECK(!logged("no picture"));
    // The state after a frame without a picture is compared too.
    reset();
    game.old = true, f.leaky = true;
    run_all();
    CHECK(starts(2, "WRONG: a replay ended"));
    reset();
    game.old = host.emulator = true;
    run_all();
    CHECK(starts(0, "EMULATOR") && starts(1, "Classic view: not judged") && logged("As an Old 3DS, but nothing") && !logged(" fit\n"));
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
    for (int own = 0; own < 3; own++)
        for (int at = 0, over = 0; !over; at += at < 40 ? 1 : 37) {
            reset();
            if (own) with_heavy();
            game.old = own == 2;
            if (!own) f.running = true, f.state = 99, game = (SpeedGame){.game_running = true, .wide = true};
            CHECK(!speedtest_start(&host, &game));
            for (int i = 0; i < at && !over; i++) over = !speedtest_step();
            speedtest_cancel();
            speedtest_cancel();
            CHECK(!speedtest_running() && !speedtest_step() && speedtest_line_count() <= SPEED_LINES);
            CHECK(f.running == !own && f.inits == f.exits && (own || f.state == 99));
            CHECK(!f.by_hand && !f.glide && (own || !at || f.wide == (f.loads > 0)));
            CHECK(over || logged("CANCELLED"));
        }
}

int main(void) {
    test_verdicts();
    test_numbers();
    test_lean();
    test_wide();
    test_zero();
    test_running_game();
    test_refusals();
    test_late_scenes();
    test_stuck_scene();
    test_heavy();
    test_old();
    test_cancel();
    printf("speed test: all passed, %lu checks\n", checks);
    return 0;
}

// One player without a screen: net_real.c and the stand-in game, paced like the
// console. Prints what happened, one fact per line, for net_test.py. At the end
// it plays the confirmed inputs again from the start without any rollback and
// compares every hash.
//   net_peer PORT TAG [--players N] [--frames N] [--leave-at F] [--vanish-at F]
//            [--corrupt-at F] [--quit-start 1] [--rom N] [--build N] [--save N]
//            [--games N]     play N games, joining again after each, also after an error
//            [--joins N]     first join and leave N times, at any moment
//            [--leave-step N] leave that much later in each further game
//            [--spoil N]     damage this byte of the save it would send
//            [--print-save 1] only write the save it would send to stdout
//            [--hitch-at F]  stand still for 100 ms once
//            [--speed-from F] report the speed correction in the second after F, and 8 s later
//            [--no-memory 1] the snapshots do not fit
//            [--part N]      the hash part that --corrupt-at damages, 1 to 11
//            [--log DIR]     with REAL_DIAG: write the console's log files there
// The save memory goes to a made-up card in the way of console/main.c. In the end the card must hold what the
// memory was after the last confirmed frame, also when the player leaves right after a save.
#include "../../port/diag/diag.h"
#include "dropped.h"
#include "app.h"
#include "net_if.h"
#include "pacing.h"
#include "savelist.h"
#include "savetrack.h"
#include <fcntl.h>
#include <sanitizer/allocator_interface.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FRAMES_MAX 20000
#define SETTLE 180 // keep playing this long after the last compared frame

static uint16_t truth[FRAMES_MAX][APP_PLAYERS];
static uint32_t cpu_from[APP_PLAYERS], known[APP_PLAYERS], packets[DIAG_C_COUNT];
static struct { uint32_t frame; uint64_t hash; } hashes[FRAMES_MAX / 60 + 1];
static int hash_count, me = -1, failed;

// --- Diagnostics, recorded for the checks ---
#ifndef REAL_DIAG

void diag_frame_begin(uint32_t f) { (void)f; }
void diag_frame_end(void) {}
void diag_timer_start(enum diag_timer t) { (void)t; }
void diag_timer_stop(enum diag_timer t) { (void)t; }
void diag_count(enum diag_counter c, int32_t v) {
    bool unknown = v == -1 && (c == DIAG_C_WAITS_FOR || c == DIAG_C_DELAY_MS); // nobody, not measured
    if (v < 0 && c != DIAG_C_PACING_US && !unknown) failed = printf("BAD negative count %d\n", c);
    packets[c] += (uint32_t)v;
}
void diag_input(uint32_t f, const uint16_t keys[4], uint8_t mask) {
    (void)mask;
    if (f < FRAMES_MAX && me >= 0) truth[f][me] = keys[me];
}
void diag_remote_input(uint32_t local, uint8_t slot, uint32_t f, uint16_t keys) {
    (void)local;
    if (me < 0) failed = printf("BAD logged before the game began\n");
    if (f != known[slot]++) failed = printf("BAD remote input out of order\n");
    if (f < FRAMES_MAX) truth[f][slot] = keys;
}
void diag_hash(uint32_t f, uint64_t total, const uint32_t *r, int n) {
    if (n != 12 || !r) failed = printf("BAD hash without its parts\n");
    if (hash_count >= FRAMES_MAX / 60) return;
    hashes[hash_count].frame = f;
    hashes[hash_count++].hash = total;
    printf("HASH %u %016llx\n", f, (unsigned long long)total);
}
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) {
    printf("EVENT %d %d %d %s\n", e, a, b, text ? text : "");
}
void diag_step(enum diag_step kind, uint32_t local, uint32_t f, int32_t value) {
    (void)local;
    if (me < 0) failed = printf("BAD logged before the game began\n");
    if (kind == DIAG_S_CPU) {
        cpu_from[value] = f;
        printf("CPU %d %u\n", value, f);
    }
}
void diag_report(const char *reason) { (void)reason; }
#endif

// --- Play ---

// The name at each Kirby on the picture of frame f: "CPU" from the frame that all consoles got from the server, and never again a name.
static void names_shown(uint32_t f, uint8_t cpu_mask) {
    static bool cpu[APP_PLAYERS];
    NifLobby l;
    nif_lobby(&l);
    for (int i = 0; i < APP_PLAYERS; i++) {
        const bool now = !strcmp(name_here(&l, cpu_mask, i), "CPU");
        if (now != (f >= cpu_from[i])) failed = printf("BAD name: slot %d is %s in frame %u, the CPU plays from %u\n", i, name_here(&l, cpu_mask, i), f, cpu_from[i]);
        if (now && (!cpu[i] || !f)) printf("NAMED %d CPU in frame %u\n", i, f);
        cpu[i] = now;
    }
}

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

#define PARTS 12

// Stands in for the game's: equal pieces of the state. All but the first are save memory.
const char *const gKatamHashRegionNames[PARTS] = {"piece0", "piece1", "piece2", "piece3", "piece4", "piece5",
                                                  "piece6", "piece7", "piece8", "piece9", "piece10", "piece11"};
uint64_t KatamStateHash(uint32_t *regions);
uint64_t KatamStateHash(uint32_t *regions) {
    size_t size = app_state_size();
    uint8_t *copy = malloc(size);
    app_state_save(copy);
    for (size_t p = 0; p < PARTS; p++) {
        uint32_t h = 2166136261u;
        for (size_t i = p * size / PARTS; i < (p + 1) * size / PARTS; i++) h = (h ^ copy[i]) * 16777619u;
        if (regions) regions[p] = h;
    }
    free(copy);
    return app_state_hash();
}

static void damage(uint32_t part) {
    size_t size = app_state_size();
    uint8_t *copy = malloc(size);
    app_state_save(copy);
    copy[(2 * part + 1) * size / (2 * PARTS)] = 0xEE;
    app_state_load(copy);
    free(copy);
}

// --- The console's own log, for tools/diag.py ---

static bool logging;
#ifdef REAL_DIAG
static void log_open(const char *dir, const uint8_t *build) {
    const struct diag_config c = {.dir = dir, .build_hash = build};
    logging = diag_init(&c) == 0;
    if (!logging) failed = printf("BAD no log\n");
    diag_pause(1);
}
static void log_start(const AppInit *in, const uint8_t *rom) {
    const struct diag_session s = {.rom_sha1 = rom, .save = in->sram, .save_size = (uint32_t)in->sram_size, .seed = in->seed,
                                   .player_mask = in->player_mask, .local_slot = in->local_slot, .online = 1,
                                   .regions = gKatamHashRegionNames, .region_count = PARTS};
    diag_session_start(&s);
    diag_pause(0);
}
static void log_close(void) {
    diag_session_end("done");
    diag_shutdown();
}
#else
static void log_open(const char *dir, const uint8_t *build) { (void)dir, (void)build; }
static void log_start(const AppInit *in, const uint8_t *rom) { (void)in, (void)rom; }
static void log_close(void) {}
#endif

// --- The card ---

static SaveTrack track;
static uint8_t *card;
static struct { uint32_t frame; uint8_t number; } written[FRAMES_MAX / SAVETRACK_SETTLE + 2];
static int writes;

static void write_card(void) {
    memcpy(card, track.copy, track.size);
    written[writes].frame = track.copy_frame, written[writes++].number = card[0];
}

// --- The game as the netcode sees it: also checks which frames are drawn ---

static uint32_t drawn, runs, redrawn;
static bool last_drawn, last_silent, no_memory;

static void run(const uint16_t keys[APP_PLAYERS], uint8_t cpu, uint32_t flags) {
    runs++;
    last_drawn = !(flags & APP_NO_VIDEO);
    last_silent = flags & APP_NO_AUDIO;
    drawn += last_drawn;
    app_run_frame(keys, cpu, flags | APP_NO_VIDEO);
    savetrack_ran(&track, app_sram_version(), app_sram());
}

static void load(const void *src) {
    app_state_load(src);
    savetrack_loaded(&track, app_sram_version());
}

static size_t state_size(void) { return no_memory ? (size_t)1 << 44 : app_state_size(); }

// One picture per call at most: of the new frame, or while waiting, of the last corrected one.
static bool advance(uint16_t keys) {
    static const NifGame game = {run, state_size, app_state_save, load, app_state_hash};
    NifStats st;
    drawn = runs = 0;
    bool ran = nif_advance(keys, 0, &game);
    nif_stats(&st);
    if (ran ? drawn != 1 || !last_drawn || last_silent || st.redrawn : drawn != (runs > 0) || st.redrawn != (runs > 0))
        failed = printf("BAD drawing: ran %d, %u runs, %u drawn, redrawn %d\n", ran, runs, drawn, st.redrawn);
    if (runs && !last_drawn) failed = printf("BAD the last frame was not drawn\n");
    redrawn += st.redrawn;
    return ran;
}

static int open_files(void) {
    int count = 0;
    for (int fd = 0; fd < 256; fd++) count += fcntl(fd, F_GETFD) != -1;
    return count;
}

static void leave(void) {
    uint64_t t = now_us();
    nif_leave();
    t = now_us() - t;
    if (t > 10000) failed = printf("BAD leaving took %u us\n", (unsigned)t);
    if (nif_state() != NIF_OFF) failed = printf("BAD state after leaving\n");
}

static void idle(uint32_t ms) {
    for (uint64_t end = now_us() + ms * 1000ull; now_us() < end;) {
        nif_poll(now_us() / 1000);
        nanosleep(&(struct timespec){0, 10000000}, NULL);
    }
}

// Nothing may be left behind by a session, however it ended.
static void check_leftovers(int files, size_t bytes, const char *after) {
    nif_leave(); // the second one waits for the goodbye
    if (nif_closing()) failed = printf("BAD still closing\n");
    if (logging) return; // the log has files and memory of its own
    if (open_files() != files || __sanitizer_get_current_allocated_bytes() != bytes)
        failed = printf("BAD left behind after %s: %d files, %d bytes\n", after, open_files() - files,
                        (int)(__sanitizer_get_current_allocated_bytes() - bytes));
}

static void join_often(const NifConnect *c, uint32_t times) {
    uint32_t seen[NIF_ERROR + 1] = {0};
    int files = open_files();
    size_t bytes = __sanitizer_get_current_allocated_bytes();
    for (uint32_t i = 0; i < times; i++) {
        if (!nif_connect(c, now_us() / 1000)) failed = printf("BAD connect: %s\n", nif_last_error());
        idle(i * 7919 % 450);
        seen[nif_state()]++;
        leave();
        if (i % 3 == 0) check_leftovers(files, bytes, "joining");
    }
    check_leftovers(files, bytes, "joining often");
    printf("JOINS %u left while connecting %u in the lobby %u while starting %u after an error %u\n", times, seen[NIF_CONNECTING],
           seen[NIF_LOBBY], seen[NIF_STARTING], seen[NIF_ERROR]);
}

static void again(const AppInit *in, uint32_t confirmed) {
    char err[100];
    int w = 0, untrue = 0;
    app_exit();
    if (!app_init(in, err, sizeof err)) failed = printf("BAD %s\n", err);
    int h = 0, bad = 0;
    for (uint32_t f = 0; h < hash_count || f <= confirmed; f++) {
        uint8_t cpu = 0;
        uint16_t keys[APP_PLAYERS] = {0};
        for (; w < writes && written[w].frame == f; w++) untrue += app_sram()[0] != written[w].number;
        if (f == confirmed)
            printf("CARD %d writes, %d never true, %s\n", writes, untrue + (w < writes), memcmp(card, app_sram(), app_sram_size()) ? "SAVE LOST" : "whole");
        if (h < hash_count && f == hashes[h].frame && app_state_hash() != hashes[h++].hash) bad++;
        for (int i = 0; i < APP_PLAYERS; i++) {
            if (f >= cpu_from[i]) cpu |= (uint8_t)(1 << i);
            else keys[i] = truth[f][i];
        }
        app_run_frame(keys, cpu, APP_NO_VIDEO | APP_NO_AUDIO);
    }
    printf("REPLAY %d hashes, %d wrong\n", h, bad);
}

static struct {
    uint32_t players, frames, leave_at, vanish_at, corrupt_at, quit_start, rom, build, save, games, joins, hitch_at, speed_from, no_memory, part, leave_step, print_save, spoil, colour, paints, rollback, told;
} o = {.part = 11, .players = 2, .frames = 600, .rom = 1, .build = 1, .save = 7, .games = 1};

#define MARK 0x7000 // nothing of the game lies there

static void make_save(uint8_t *save, size_t size) { // as save_for_session() does
    memset(save, 0xFF, size);
    if (!katam_save_finish_tutorial(save)) failed = printf("BAD no save\n");
    save[MARK] = (uint8_t)o.save;
    if (o.spoil) save[o.spoil] ^= 0x55;
}

static void play(const NifConnect *c) {
    size_t size = app_sram_size();
    uint8_t *save = malloc(size), *start_save = malloc(size), *saved = malloc(size), *copy = malloc(size), *past = malloc(SAVEPAST_COUNT * size);
    make_save(save, size);
    AppInit in = {0};
    Pacer pacer;
    NifStats st = {0};
    NifState was = NIF_OFF;
    uint32_t seed = c->tag[strlen(c->tag) - 1] * 2654435761u, held = 0, waits = 0, twice = 0;
    int64_t speed[2] = {0};
    uint64_t next = now_us(), began = 0;
    hash_count = 0;
    me = -1;
    redrawn = 0;
    memset(known, 0, sizeof known);
    memset(cpu_from, 0xFF, sizeof cpu_from);
    memset(packets, 0, sizeof packets);
    if (!nif_connect(c, next / 1000)) printf("ERROR %s\n", nif_last_error());
    if (o.colour) nif_set_colour((uint8_t)o.colour);
    if (o.paints) {
        const uint8_t t[NIF_TREASURES] = {[20] = (uint8_t)o.paints, [21] = (uint8_t)(o.paints >> 8)};
        nif_set_treasures(t);
    }

    for (;;) {
        uint64_t t = now_us();
        if (t < next) {
            nanosleep(&(struct timespec){0, (long)(next - t) * 1000}, NULL);
            continue;
        }
        next += PACE_VBLANK_US;
        if (t > next + 250000) next = t; // the computer was busy or this process was stopped
        nif_poll(t / 1000);
        NifState s = nif_state();
        NifLobby l;
        nif_lobby(&l);
        const char *news = nif_notice();
        if (news) printf("NOTICE %s\n", news);
        if (s != was) {
            printf("STATE %d slot %d leader %d players", s, l.local_slot, l.leader_slot);
            for (int i = 0; i < APP_PLAYERS; i++)
                if (l.player[i].present) printf(" %d=%s", i, l.player[i].tag);
            printf("\n");
        }
        if (s == NIF_ERROR) {
            printf("ERROR %s\n", nif_last_error());
            break;
        }
        if (s == NIF_STARTING && o.quit_start) _exit(0);
        uint32_t present = 0;
        for (int i = 0; i < APP_PLAYERS; i++) present += l.player[i].present;
        if (l.can_start && present >= o.players && !news && !nif_request_start(save, size)) {
            printf("NOT SENT, state %d\n", nif_state());
            break;
        }
        if (s == NIF_PLAYING && was != NIF_PLAYING) {
            NifStart start;
            char err[100];
            if (!nif_start_info(&start) || start.save_len != size) {
                failed = printf("BAD start\n");
                break;
            }
            memcpy(start_save, start.save, size);
            in = (AppInit){.sram = start_save, .sram_size = size, .seed = start.seed, .player_mask = start.player_mask,
                           .local_slot = (uint8_t)start.local_slot, .online = true};
            me = start.local_slot;
            for (int i = 0; i < APP_PLAYERS; i++)
                if (!(start.player_mask >> i & 1)) cpu_from[i] = 0; // others may have left already
            printf("START mask %d save %d\n", start.player_mask, start.save[MARK]);
            printf("COLOURS %d %d %d %d limits %d %d %d %d\n", start.colour[0], start.colour[1], start.colour[2], start.colour[3], start.max_rollback[0],
                   start.max_rollback[1], start.max_rollback[2], start.max_rollback[3]);
            if (!app_init(&in, err, sizeof err)) {
                failed = printf("BAD %s\n", err);
                break;
            }
            card = malloc(size), writes = 0;
            memcpy(card, app_sram(), size);
            savetrack_init(&track, saved, copy, size, app_sram());
            savetrack_online(&track, past, app_sram_version(), app_sram());
            log_start(&in, c->rom_sha1);
            pacer_reset(&pacer);
            began = t;
        }
        was = s;
        if (s != NIF_PLAYING) continue;
        int n = pacer_step(&pacer, 1);
        twice += n > 1;
        while (n--) {
            seed = seed * 1664525 + 1013904223;
            if (seed >> 28 == 0) held = seed >> 12 & APP_KEYS_MASK;
            diag_frame_begin(st.frame);
            bool ran = advance((uint16_t)held);
            diag_frame_end();
            waits += !ran;
            nif_stats(&st);
            if (ran && !logging) names_shown(st.frame - 1, st.cpu_mask);
            savetrack_look(&track, st.frame, st.confirmed);
            pacer_set_speed(&pacer, st.speed_ppm);
            for (uint32_t w = 0; w < 2; w++)
                if (ran && o.speed_from && st.frame - (o.speed_from + w * 480) < 60) speed[w] += st.speed_ppm;
            if (ran && o.hitch_at && st.frame == o.hitch_at) {
                nanosleep(&(struct timespec){0, 100000000}, NULL);
                next = now_us();
            }
            if (o.corrupt_at && st.frame >= o.corrupt_at && st.frame < o.corrupt_at + 30) damage(o.part);
        }
        if (savetrack_poll(&track, st.frame, st.confirmed, app_sram_version(), app_sram())) write_card(), savetrack_written(&track);
        if (o.vanish_at && st.frame >= o.vanish_at) _exit(0);
        if ((o.leave_at && st.frame >= o.leave_at) || st.frame >= o.frames + SETTLE) break;
    }
    if (st.frame)
        printf("STATS frame %u confirmed %u rollbacks %u replayed %u max %d stalls %u waits %u ping %d fps %.2f desyncs %u\n", st.frame, st.confirmed,
               st.rollbacks, st.replayed, st.rollback_max, st.stalls, waits, st.ping_ms, st.frame * 1e6 / (double)(now_us() - began), st.desyncs);
    printf("REDRAWN %u\n", redrawn);
    if (o.speed_from) printf("SPEED %d %d\n", (int)(speed[0] / 60), (int)(speed[1] / 60));
    if (twice) failed = printf("BAD two frames in one refresh, %u times\n", twice);
    printf("PACKETS in %u out %u late %u lost %u\n", packets[DIAG_C_PKT_IN], packets[DIAG_C_PKT_OUT], packets[DIAG_C_PKT_LATE],
           packets[DIAG_C_PKT_LOST]);
    if (!logging && (packets[DIAG_C_REPLAYED] != st.replayed || packets[DIAG_C_STALL] != st.stalls)) failed = printf("BAD counts\n");
    leave();
    if (card && savetrack_finish(&track, st.frame, st.confirmed, app_sram())) write_card();
    if (hash_count && !o.corrupt_at) again(&in, st.confirmed);
    free(card), card = NULL;
    free(saved);
    free(copy);
    free(past);
    free(save);
    free(start_save);
}

int main(int argc, char **argv) {
    const struct { const char *name; uint32_t *v; } options[] = {
        {"--players", &o.players}, {"--frames", &o.frames}, {"--leave-at", &o.leave_at}, {"--vanish-at", &o.vanish_at},
        {"--corrupt-at", &o.corrupt_at}, {"--quit-start", &o.quit_start}, {"--rom", &o.rom}, {"--build", &o.build}, {"--save", &o.save},
        {"--games", &o.games}, {"--joins", &o.joins}, {"--hitch-at", &o.hitch_at}, {"--speed-from", &o.speed_from},
        {"--no-memory", &o.no_memory}, {"--part", &o.part}, {"--leave-step", &o.leave_step}, {"--print-save", &o.print_save}, {"--spoil", &o.spoil},
        {"--colour", &o.colour}, {"--paints", &o.paints}, {"--rollback", &o.rollback}, {"--told", &o.told}};
    const char *log = NULL;
    NifConnect c = {.ip = {127, 0, 0, 1}};
    if (argc < 3) return 2;
    for (int i = 3; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--log")) log = argv[i + 1];
        for (size_t k = 0; k < sizeof options / sizeof *options; k++)
            if (!strcmp(argv[i], options[k].name)) *options[k].v = (uint32_t)strtoul(argv[i + 1], NULL, 10);
    }
    if (o.print_save) {
        static uint8_t save[KATAM_SAVE_SIZE];
        make_save(save, sizeof save);
        return fwrite(save, sizeof save, 1, stdout) != 1;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    c.port = (uint16_t)strtoul(argv[1], NULL, 10);
    snprintf(c.tag, sizeof c.tag, "%s", argv[2]);
    memset(c.rom_sha1, (int)o.rom, sizeof c.rom_sha1);
    memset(c.build_id, (int)o.build, sizeof c.build_id);
    no_memory = o.no_memory;
    c.max_rollback = (uint8_t)o.rollback;
    c.told_rollback = (uint8_t)o.told;
    printf("PEER %.2f\n", 1.5); // what printf allocates once, it allocates here

    if (log) log_open(log, c.build_id);
    int files = open_files();
    size_t bytes = __sanitizer_get_current_allocated_bytes();
    if (o.joins) join_often(&c, o.joins);
    for (uint32_t i = 0; i < o.games; i++) {
        if (i) idle(1500);
        printf("GAME %u\n", i + 1);
        play(&c);
        o.leave_at += o.leave_step;
        app_exit();
        if (i % 2 == 0) check_leftovers(files, bytes, "a game");
    }
    check_leftovers(files, bytes, "the last game");
    log_close();
    printf("DONE\n");
    return failed != 0;
}

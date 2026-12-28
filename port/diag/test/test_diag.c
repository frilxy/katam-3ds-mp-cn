/* Tests of the library, and a stand-in console for tools/tests. See `make -C port/diag test`.
 *
 *   test_diag unit DIR                    checks that need no reader
 *   test_diag session DIR FRAMES [BREAK]  a 2-player toy game through net/rollback.c; the state is
 *                                         disturbed once at frame BREAK
 *   test_diag startup DIR [play|crash] [FRAMES]     with DIAG_TEST_DISK_MS for a slow card
 *   test_diag overflow|threads|crash|hang|hangcrash|stopping|boundary|torn|rotate|long|flood|slow DIR
 *   test_diag link DIR SECONDS yes|no|silent [no-report|online|online-quiet|online-too|forget]     DIAG_TEST_PORTS: the computers
 *   test_diag x25519 -         lines of "secret point" on stdin
 *   test_diag bench DIR
 */
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "../diag_int.h"
#include "../diag_net_trace.h"
#include "toy.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static const char *dir;
static struct toy game, snaps[32];
static uint8_t save[300];
static uint32_t break_at = 0xFFFFFFFF, state_calls, screen_calls;
static const uint8_t build_hash[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

static uint32_t give_state(void *u, void *dst, uint32_t cap, uint32_t *frame)
{
    (void)u;
    CHECK(cap >= sizeof game);
    memcpy(dst, &game, sizeof game);
    *frame = game.frame;
    AADD(&state_calls, 1);
    return sizeof game;
}
static int give_screen(void *u, int which, uint16_t *dst)
{
    (void)u;
    int w = which ? 320 : 400;
    for (int i = 0; i < w * 240; i++) dst[i] = (uint16_t)(i % w < w / 2 ? 0xF800 : i * 7);
    AADD(&screen_calls, 1);
    return 1;
}
static const struct diag_supplier supplier = { 0, 4096, give_state, give_screen };

static void start(uint32_t limit, uint32_t link)
{
    struct diag_config c = { .dir = dir, .build_hash = build_hash, .git_commit = "test", .settings = "late_input=1",
        .supplier = &supplier, .total_limit = limit, .dev_link = link,
        .slow_frame_us = limit ? 1000000000 : 0 };  /* the limit tests run in bursts */
    CHECK(diag_init(&c) == 0);
}

static struct diag_session toy_session(uint32_t online)
{
    static const uint8_t rom[20] = { 0xAA, 0xBB };
    for (unsigned i = 0; i < sizeof save; i++) save[i] = (uint8_t)(i * 7);
    struct diag_session s = { .rom_sha1 = rom, .save = save, .save_size = sizeof save, .seed = 42, .game_id = 77,
        .player_mask = 3, .local_slot = 0, .online = online, .regions = toy_regions, .region_count = TOY_REGIONS };
    toy_init(&game, s.seed, save, sizeof save);
    return s;
}

/* ---- the toy game behind the real rollback session */

static void cb_save(void *u, int slot) { (void)u; snaps[slot] = game; }
static void cb_load(void *u, int slot) { (void)u; game = snaps[slot]; }
static void cb_run(void *u, const uint16_t in[4], uint8_t cpu, int replayed)
{
    (void)u; (void)replayed;
    if (game.frame == break_at) game.ex[2]++;       /* as uninitialised memory would */
    toy_run(&game, in, cpu);
}
static uint64_t cb_sum(void *u, int slot)
{
    uint32_t r[TOY_REGIONS];
    const struct toy *t = slot < 0 ? &game : &snaps[slot];
    (void)u;
    uint64_t h = toy_hash(t, r);
    diag_hash(t->frame, h, r, TOY_REGIONS);
    return h;
}

static uint16_t pad(uint32_t frame, uint32_t salt)
{
    uint32_t x = (frame / (7 + salt)) * 2654435761u + salt * 977;
    return (uint16_t)((x >> 13) & 0x3FF);
}

static void pace(uint32_t f) { if (f % 512 == 511) port_sleep_ms(30); }     /* let the writer keep up */

static void play(uint32_t frames, uint32_t report_at)
{
    static kn_rollback rb;
    static kn_input_msg in[1024];
    kn_rb_config c = { .local_slot = 0, .player_mask = 3, .pace = KN_PACE_OFF, .trace = diag_net_trace,
        .cb = { cb_save, cb_load, cb_run, cb_sum, 0 } };
    uint32_t tick = 0, sent = 0, held = 0;
    CHECK(kn_rb_init(&rb, &c) == 0);
    cb_sum(0, -1);      /* frame 0: proves that a replay starts from the same state */
    memset(in, 0, sizeof in);
    while (kn_rb_frame(&rb) < frames) {
        uint32_t f = kn_rb_frame(&rb), late = 3 + (tick / 50 % 5) * 3;     /* 3 to 15 ticks: some stall */
        uint32_t peer = tick - held;        /* the other side holds as often, a little later */
        diag_frame_begin(f);
        if (peer >= late && sent < frames && sent <= peer - late) {
            kn_input_msg m = { .first_frame = sent > 8 ? sent - 8 : 0 };
            uint32_t end = peer - late + 1 < frames ? peer - late + 1 : frames;
            for (uint32_t k = m.first_frame; k < end && m.count < 64; k++) m.keys[m.count++] = pad(k, 3);
            m.ack[0] = f;
            CHECK(kn_rb_remote_input(&rb, 1, &m) == 0);
            sent = m.first_frame + m.count;
            diag_count(DIAG_C_PKT_IN, 1);
        }
        uint16_t keys = pad(f, 1);
        diag_timer_start(DIAG_T_SIM);
        int hold = tick % 200 > 182;        /* as pacing does */
        if (tick % 200 >= 4 && tick % 200 < 21 && tick > 200) held++;
        kn_rb_begin(&rb, hold ? 0 : &keys);
        kn_rb_run(&rb);
        diag_timer_stop(DIAG_T_SIM);
        diag_count(DIAG_C_RTT_MS, (int32_t)late * 33);
        if (f % 300 == 10) diag_event(DIAG_E_ROOM, 0, (int32_t)f / 300 + 1, 0);
        if (f == report_at) diag_report("test report");
        diag_frame_end();
        pace(tick++);
    }
}

/* ---- checks */

static int count_files(const char *ext, uint64_t *bytes)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    int n = 0;
    CHECK(d);
    while ((de = readdir(d))) {
        size_t l = strlen(de->d_name), e = strlen(ext);
        if (l < e || strcmp(de->d_name + l - e, ext)) continue;
        char p[512];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        if (bytes && !stat(p, &st)) *bytes += (uint64_t)st.st_size;
        n++;
    }
    closedir(d);
    return n;
}

static void hexed(const char *want, const uint8_t *p, int n)
{
    char t[65];
    for (int i = 0; i < n; i++) snprintf(t + 2 * i, 3, "%02x", p[i]);
    CHECK(!strcmp(t, want));
}

static void unhex(uint8_t o[32], const char *hex)
{
    for (int i = 0; i < 32; i++) { unsigned v = 0; sscanf(hex + 2 * i, "%2x", &v); o[i] = (uint8_t)v; }
}

static void key_exchange(void)          /* RFC 7748, 5.2 and 6.1 */
{
    static const uint8_t nine[32] = { 9 };
    uint8_t k[32], u[32], o[32];
    unhex(k, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
    unhex(u, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
    CHECK(!x25519(o, k, u));
    hexed("c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", o, 32);
    unhex(k, "4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d");
    unhex(u, "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493");
    CHECK(!x25519(o, k, u));
    hexed("95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957", o, 32);
    memcpy(k, nine, 32);
    memcpy(u, nine, 32);
    for (int i = 0; i < 1000; i++) {
        x25519(o, k, u);
        memcpy(u, k, 32);
        memcpy(k, o, 32);
        if (!i) hexed("422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079", o, 32);
    }
    hexed("684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51", o, 32);
    unhex(k, "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    x25519(o, k, nine);
    hexed("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", o, 32);
    unhex(k, "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    CHECK(!x25519(u, k, o));
    hexed("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", u, 32);
    x25519(o, k, nine);
    hexed("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", o, 32);
    memset(u, 0, 32);
    CHECK(x25519(o, k, u) == -1);
    u[0] = 1;
    CHECK(x25519(o, k, u) == -1);
}

static void unit(void)
{
    uint8_t d[32], big[200];
    struct sha256 s;
    struct hmac h;
    /* published vectors: FIPS 180-4, RFC 4231 case 2 and 6 */
    sha256_init(&s); sha256_add(&s, "abc", 3); sha256_end(&s, d);
    hexed("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", d, 32);
    sha256_init(&s); sha256_end(&s, d);
    hexed("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", d, 32);
    hmac_init(&h, "Jefe", 4); hmac_add(&h, "what do ya want for nothing?", 28); hmac_end(&h, d);
    hexed("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", d, 32);
    memset(big, 0xaa, 131);
    hmac_init(&h, big, 131); hmac_add(&h, "Test Using Larger Than Block-Size Key - Hash Key First", 54); hmac_end(&h, d);
    hexed("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", d, 32);
    key_exchange();
    CHECK(diag_crc32(0, "123456789", 9) == 0xCBF43926);
    CHECK(diag_crc32(diag_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926);

    /* every call is harmless before init */
    uint16_t k[4] = { 0 };
    diag_frame_begin(1); diag_timer_start(DIAG_T_SIM); diag_timer_stop(DIAG_T_SIM); diag_frame_end();
    diag_count(DIAG_C_STALL, 1); diag_input(0, k, 0); diag_remote_input(0, 1, 0, 0); diag_hash(0, 0, 0, 0);
    diag_event(DIAG_E_NOTE, 0, 0, "x"); diag_report("x"); diag_shutdown(); diag_session_end("x");
    diag_link_start(); diag_link_answer(1, 1); diag_link_forget(); diag_link_online(1); diag_link_online(0); diag_link_stop();
    CHECK(diag_link_status() == DIAG_LINK_OFF && diag_link_number() == -1 && diag_link_text()[0]);
    CHECK(diag_report_status() == DIAG_REPORT_NONE);

    /* a report reaches SAVED, and the files are where they should be */
    start(0, 0);
    while (!diag_ready()) port_sleep_ms(1);
    CHECK(!diag_last_run_failed());
    struct diag_session ses = toy_session(0);
    diag_session_start(&ses);
    for (uint32_t f = 0; f < 200; f++) {
        diag_frame_begin(f);
        if (f == 5) diag_report("look here");
        diag_frame_end();
        port_sleep_ms(2);
        if (f > 5 && diag_report_status() == DIAG_REPORT_SAVED) break;
    }
    CHECK(diag_report_status() == DIAG_REPORT_SAVED);
    CHECK(state_calls == 1 && screen_calls == 2);
    CHECK(count_files(".run", 0) == 1 && count_files(".rep", 0) == 1);
    diag_session_end("over");
    diag_shutdown();
    CHECK(count_files(".run", 0) == 0 && count_files(".rep", 0) == 1 && count_files(".kdg", 0) >= 1);

    /* a file left open means that the last run died */
    char p[512];
    snprintf(p, sizeof p, "%s/00001-game-00000000.kdg", dir);
    fclose(fopen(p, "w"));
    snprintf(p, sizeof p, "%s/00001-game-00000000.run", dir);
    fclose(fopen(p, "w"));
    start(0, 0);
    while (!diag_ready()) port_sleep_ms(1);
    CHECK(diag_ready() == 1 && diag_last_run_failed());
    diag_shutdown();
    CHECK(count_files(".rep", 0) == 2);

    /* off to on again keeps working, also from a thread that already had a slot */
    start(0, 0);
    diag_event(DIAG_E_NOTE, 1, 2, "again");
    diag_shutdown();
}

static void *noisy(void *arg)
{
    int id = (int)(intptr_t)arg;
    for (int i = 0; i < 4000; i++) {
        diag_event(DIAG_E_CPU_SWITCH, id, i, id & 1 ? "odd" : "even");
        diag_timer_start(DIAG_T_MIX);
        diag_count(DIAG_C_AUDIO_FILL, 100 + i);
        diag_count(DIAG_C_PKT_IN, 1);
        diag_timer_stop(DIAG_T_MIX);
        if (i % 10 == 0) port_sleep_ms(1);
    }
    diag_thread_done();
    return 0;
}

static void threads(void)
{
    pthread_t t[6];
    start(0, 0);
    struct diag_session ses = toy_session(0);
    diag_session_start(&ses);
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < 6; i++) CHECK(!pthread_create(&t[i], 0, noisy, (void *)(intptr_t)(round * 6 + i)));
        for (uint32_t f = 0; f < 600; f++) {
            uint16_t k[4] = { (uint16_t)f, 0, 0, 0 };
            diag_frame_begin(round * 600 + f);
            diag_input(round * 600 + f, k, 0);
            if (f == 100) diag_report("busy");
            diag_frame_end();
            if (f % 10 == 0) port_sleep_ms(1);
        }
        for (int i = 0; i < 6; i++) pthread_join(t[i], 0);
    }
    diag_shutdown();
    CHECK(G.misuse == 0);
}

static void overflow(void)
{
    start(0, 0);
    struct diag_session ses = toy_session(0);
    diag_session_start(&ses);
    port_sleep_ms(200);
    uint64_t t0 = port_time();
    for (uint32_t f = 0; f < 60000; f++) {      /* far more than the ring holds, much faster than the writer */
        uint16_t k[4] = { (uint16_t)(f & 1), 0, 0, 0 };
        diag_event(DIAG_E_CPU_SWITCH, 0, (int32_t)f, 0);
        diag_input(f, k, 0);
    }
    CHECK(port_time() - t0 < (uint64_t)port_tick_hz * 5);       /* never waited */
    port_sleep_ms(200);
    diag_event(DIAG_E_ROOM, 0, 99, "after");
    diag_shutdown();
}

static uint32_t clock_frames(uint32_t f, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, f++) {
        uint16_t k[4] = { 0 };
        diag_frame_begin(f);
        diag_input(f, k, 0);
        diag_frame_end();
        port_sleep_ms(5);
    }
    return f;
}

__attribute__((noinline)) static void fault(volatile int *p) { *p = 1; }

static uint32_t current, enough;
static void *chatty(void *arg)
{
    (void)arg;
    while (!ALOAD(&enough)) { diag_event(DIAG_E_CPU_SWITCH, (int32_t)ALOAD(&current), 0, 0); port_sleep_ms(1); }
    return 0;
}

/* What another thread records after a session began belongs in that session's file. */
static void boundary(void)
{
    pthread_t t;
    start(0, 0);
    CHECK(!pthread_create(&t, 0, chatty, 0));
    for (uint32_t i = 1; i <= 40; i++) {
        struct diag_session ses = toy_session(0);
        ses.seed = i;
        diag_session_start(&ses);
        ASTORE(&current, i);
        port_sleep_ms(20 + i % 7);
    }
    ASTORE(&enough, 1);
    pthread_join(t, 0);
    diag_shutdown();
}

static uint32_t saving;
static uint32_t slow_state(void *user, void *dst, uint32_t cap, uint32_t *frame)
{
    (void)user; (void)dst; (void)cap; (void)frame;
    ASTORE(&saving, 1);
    port_sleep_ms(300);
    return 0;
}

extern uint32_t port_disk_calls_elsewhere;
static uint64_t longest;
#define TIMED(call) do { uint64_t t_ = port_time(); call; t_ = port_time() - t_; if (t_ > longest) longest = t_; } while (0)

/* Start and play while the folder is still being read. Prints what the game thread had to wait. */
static void startup(const char *how, uint32_t frames)
{
    uint64_t t = port_time();
    if (!strcmp(how, "crash")) setenv("DIAG_TEST_CRASH", "1", 1);
    start(0, 0);
    printf("init_us %llu\n", (unsigned long long)(port_time() - t) / 10);
    int slow = getenv("DIAG_TEST_DISK_MS") && atoi(getenv("DIAG_TEST_DISK_MS")) > 0;
    CHECK(!slow || !diag_ready());
    TIMED(diag_event(DIAG_E_NOTE, 1, 0, "before any session"));
    if (!strcmp(how, "crash")) { fflush(stdout); fault((volatile int *)0x10); }
    struct diag_session a = toy_session(0), b = toy_session(0);
    a.seed = 101;
    b.seed = 102;
    TIMED(diag_session_start(&a));
    TIMED(diag_event(DIAG_E_NOTE, 101, 0, "first"));
    TIMED(diag_session_end("quickly left"));
    TIMED(diag_session_start(&b));
    TIMED(diag_report("very early"));
    CHECK(!slow || !diag_ready());
    uint32_t f = 0;
    for (; f < frames; f++) {
        uint16_t k[4] = { pad(f, 1), 0, 0, 0 };
        TIMED(diag_frame_begin(f); diag_input(f, k, 0));
        if (f % 50 == 0) TIMED(diag_event(DIAG_E_NOTE, 102, (int32_t)f, "second"));
        diag_frame_end();       /* copies the state and screens for the report */
        port_sleep_ms(4);
    }
    TIMED(diag_session_end("done"));
    CHECK(port_disk_calls_elsewhere == 0);
    printf("longest_us %llu\n", (unsigned long long)longest / 10);
    printf("ready %d failed %d\n", diag_ready(), diag_last_run_failed());
    diag_shutdown();
}

/* The game crashes while the hang before it is still being saved. */
static void hang_crash(void)
{
    struct diag_supplier sup = { .state_capacity = 1000, .state = slow_state };
    struct diag_config c = { .dir = dir, .supplier = &sup, .slow_frame_us = 1000000000 };
    setenv("DIAG_TEST_CRASH", "1", 1);
    CHECK(diag_init(&c) == 0);
    diag_frame_begin(5);
    while (!ALOAD(&saving)) port_sleep_ms(1);
    fault((volatile int *)0x10);
}

static void rotate(void)
{
    for (int run = 0; run < 8; run++) {
        start(2 << 20, 0);
        struct diag_session ses = toy_session(0);
        diag_session_start(&ses);
        for (uint32_t f = 0; f < 30000; f++) {
            uint32_t r[32];
            uint16_t k[4] = { (uint16_t)(f * 7919 & 0x3FF), (uint16_t)(f * 104729 & 0x3FF), 0, 0 };
            for (int i = 0; i < 32; i++) r[i] = f * 2654435761u + (uint32_t)i;
            diag_frame_begin(f);
            diag_input(f, k, 0);
            if (f % 8 == 0) diag_hash(f, f, r, 32);
            diag_frame_end();
            if (f % 256 == 0) port_sleep_ms(26);
        }
        diag_shutdown();
        uint64_t bytes = 0;
        count_files(".kdg", &bytes);
        CHECK(bytes <= 2 << 20);
    }
    CHECK(count_files(".kdg", 0) >= 2);
}

static void bench(void)
{
    enum { N = 30000, ROLL = 12 };
    uint64_t t = 0, clock = 0;
    uint32_t regions[16] = { 0 };
    start(0, 0);
    struct diag_session ses = toy_session(1);
    diag_session_start(&ses);
    for (uint32_t f = 0; f < N; f++) {
        uint16_t k[4] = { (uint16_t)f, 1, 2, 3 };
        uint64_t a = port_time();
        /* a heavy online frame: 3 peers, a 12-frame rollback with snapshots, 16 regions once a second */
        diag_frame_begin(f);
        for (uint8_t s = 1; s < 4; s++) diag_remote_input(f, s, f, (uint16_t)f);
        diag_step(DIAG_S_ROLLBACK, f, f - ROLL, ROLL);
        diag_timer_start(DIAG_T_RESTORE); diag_timer_stop(DIAG_T_RESTORE);
        diag_timer_start(DIAG_T_REPLAY);
        for (int i = 0; i < ROLL; i++) {
            diag_timer_start(DIAG_T_SNAPSHOT); diag_timer_stop(DIAG_T_SNAPSHOT);
        }
        diag_timer_stop(DIAG_T_REPLAY);
        diag_input(f, k, 0);
        diag_timer_start(DIAG_T_SIM); diag_timer_stop(DIAG_T_SIM);
        diag_timer_start(DIAG_T_DRAW); diag_timer_stop(DIAG_T_DRAW);
        diag_timer_start(DIAG_T_MIX); diag_timer_stop(DIAG_T_MIX);
        diag_timer_start(DIAG_T_NET); diag_timer_stop(DIAG_T_NET);
        diag_timer_start(DIAG_T_PRESENT); diag_timer_stop(DIAG_T_PRESENT);
        diag_timer_start(DIAG_T_IDLE); diag_timer_stop(DIAG_T_IDLE);
        for (int c = 0; c < DIAG_C_COUNT; c++) diag_count((enum diag_counter)c, c + 1);
        if (f % 60 == 0) diag_hash(f, f, regions, 16);
        if (f % 30 == 0) diag_event(DIAG_E_ROOM, 0, 1, 0);
        diag_frame_end();
        t += port_time() - a;
        if (f % 256 == 0) port_sleep_ms(26);
    }
    diag_shutdown();
    uint64_t a = port_time();
    for (int i = 0; i < 1000000; i++) clock += port_time();
    a = port_time() - a;
    CHECK(clock);
    printf("%.0f ns per frame, of which about %.0f ns are the 40 clock reads (Mac)\n",
        (double)t * 1e9 / port_tick_hz / N, (double)a * 1e9 / port_tick_hz / 1e6 * 40);
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 2 ? argv[1] : "";
    struct diag_session ses;
    dir = argc > 2 ? argv[2] : "";
    #define IS(x) (!strcmp(cmd, x))
    if (IS("unit")) unit();
    else if (IS("threads")) threads();
    else if (IS("overflow")) overflow();
    else if (IS("hangcrash")) hang_crash();
    else if (IS("startup")) startup(argc > 3 ? argv[3] : "", argc > 4 ? (uint32_t)atoi(argv[4]) : 1000);
    else if (IS("menu")) {          /* MS [online]: nothing happens for a while */
        start(0, 0);
        diag_event(DIAG_E_NOTE, 0, 0, "menu");
        ses = toy_session(1);
        if (argc > 4) { diag_session_start(&ses); }
        port_sleep_ms((uint32_t)atoi(argv[3]));
        CHECK(port_disk_calls_elsewhere == 0);
        diag_shutdown();
    }
    else if (IS("boundary")) boundary();
    else if (IS("rotate")) rotate();
    else if (IS("bench")) bench();
    else if (IS("session")) {
        uint32_t n = argc > 3 ? (uint32_t)atoi(argv[3]) : 1000;
        if (argc > 4) break_at = (uint32_t)atoi(argv[4]);
        start(0, 0);
        diag_event(DIAG_E_APP_STATE, 1, 0, "menu");
        ses = toy_session(1);
        diag_session_start(&ses);
        play(n, n * 9 / 10);
        for (int i = 0; i < 300 && diag_report_status() != DIAG_REPORT_SAVED; i++) {
            diag_frame_begin(n); diag_frame_end(); port_sleep_ms(10);
        }
        diag_session_end("left the game");
        diag_shutdown();
    } else if (IS("crash") || IS("hang") || IS("torn")) {
        if (IS("crash")) setenv("DIAG_TEST_CRASH", "1", 1);
        start(0, 0);
        ses = toy_session(0);
        diag_session_start(&ses);
        static uint8_t second[20000];
        memset(second, 0x77, sizeof second);
        if (IS("hang")) diag_second_stack(second, sizeof second);
        uint32_t f = clock_frames(0, 60);
        diag_frame_begin(f);
        diag_timer_start(DIAG_T_DRAW);
        diag_event(DIAG_E_NOTE, 1, 2, "just before");
        if (IS("crash")) fault((volatile int *)0x10);
        if (IS("torn")) { port_sleep_ms(1200); _exit(0); }
        port_sleep_ms(3800);
        diag_timer_stop(DIAG_T_DRAW);
        diag_frame_end();
        clock_frames(f + 1, 60);
        diag_shutdown();
    } else if (IS("long")) {        /* over the detail limit, then a report: the last minute comes from memory */
        start(1 << 20, 0);
        ses = toy_session(0);
        diag_session_start(&ses);
        uint32_t f = 0;
        for (; f < 60000; f++) {
            diag_frame_begin(f); diag_count(DIAG_C_OBJECTS, (int32_t)f); diag_frame_end();
            if (f % 256 == 0) port_sleep_ms(26);
        }
        diag_report("late");
        clock_frames(f, 60);
        diag_shutdown();
    } else if (IS("flood")) {
        start(0, 0);
        ses = toy_session(0);
        diag_session_start(&ses);
        for (uint32_t f = 0; f < 200; f++) {
            uint16_t k[4] = { (uint16_t)f, 0, 0, 0 };
            diag_frame_begin(f);
            for (int i = 0; i < 100; i++) diag_event(DIAG_E_STUB, i, 0, "PlaySoundEffect");
            diag_input(f, k, 0);
            diag_frame_end();
            port_sleep_ms(4);
        }
        diag_shutdown();
    } else if (IS("slow")) {        /* 30 frames of 20 ms in which drawing takes 18 */
        start(0, 0);
        ses = toy_session(0);
        diag_timer_start(DIAG_T_DRAW); port_sleep_ms(100); diag_timer_stop(DIAG_T_DRAW);    /* the menu */
        diag_session_start(&ses);
        diag_timer_start(DIAG_T_NET); port_sleep_ms(100); diag_timer_stop(DIAG_T_NET);      /* and loading: not in a frame */
        uint32_t f = clock_frames(0, 420);
        for (int i = 0; i < 30; i++, f++) {
            diag_frame_begin(f);
            diag_timer_start(DIAG_T_DRAW); port_sleep_ms(18); diag_timer_stop(DIAG_T_DRAW);
            diag_count(DIAG_C_AUDIO_UNDERRUN, i == 20);
            diag_frame_end();
        }
        clock_frames(f, 100);
        diag_shutdown();
    } else if (IS("stopping")) {    /* the link thread is inside a call that takes 1.5 s */
        setenv("DIAG_TEST_STUCK_MS", "1500", 1);
        start(0, 1);
        CHECK(diag_link_stop_within(0) == 1);       /* was never on */
        for (int round = 0; round < 2; round++) {
            diag_link_start();
            port_sleep_ms(100);
            uint64_t t = port_time();
            CHECK(diag_link_stop_within(100) == 0);
            CHECK(port_time() - t >= 90 * 10000 && port_time() - t < 700 * 10000);
            CHECK(diag_link_status() != DIAG_LINK_OFF);
            diag_link_start();                      /* does nothing: it must not take back the stop */
            CHECK(diag_link_stop_within(0) == 0);
            if (round) diag_link_stop();
            else CHECK(diag_link_stop_within(10000) == 1);
            CHECK(port_time() - t < 5000 * 10000);
            CHECK(diag_link_status() == DIAG_LINK_OFF && diag_link_stop_within(0) == 1);
        }
        diag_link_start();
        port_sleep_ms(100);
        CHECK(diag_link_stop_within(0) == 0);
        diag_shutdown();                            /* finishes it too */
        CHECK(diag_link_status() == DIAG_LINK_OFF);
    } else if (IS("x25519")) {
        char line[200];
        uint8_t k[32], u[32], o[32];
        while (fgets(line, sizeof line, stdin)) {
            unhex(k, line);
            unhex(u, line + 65);
            int r = x25519(o, k, u);
            for (int i = 0; i < 32; i++) printf("%02x", o[i]);
            printf(" %d\n", r);
        }
    } else if (IS("link")) {
        CHECK(argc >= 5);
        const char *mode = argc > 5 ? argv[5] : "";
        int32_t shown = -1;
        start(0, 1);
        diag_free_memory(12345);
        diag_link_online(!strcmp(mode, "online-too"));
        diag_link_start();
        ses = toy_session(!strncmp(mode, "online", 6));
        diag_session_start(&ses);
        uint32_t f = 0, end = (uint32_t)atoi(argv[3]) * 1000 / 5, said = 99;
        for (; f < end; f++) {
            uint16_t k[4] = { pad(f, 1), 0, 0, 0 };
            diag_frame_begin(f);
            diag_input(f, k, 0);
            if (f % 100 == 50) diag_event(DIAG_E_ROOM, 0, 7, "live check");
            if (f == 200 && strcmp(mode, "no-report") && strcmp(mode, "online-quiet")) diag_report("over the air");
            if (f == end / 2 && !strcmp(mode, "forget")) diag_link_forget();
            diag_frame_end();
            if ((uint32_t)diag_link_status() != said) {
                said = (uint32_t)diag_link_status();
                printf("%u link %u %s\n", f * 5, said, diag_link_text());
            }
            if (diag_link_number() != shown && (shown = diag_link_number()) >= 0) {
                printf("number %06d\n", (int)shown);
                diag_link_answer((shown + 1) % 1000000, 1);         /* a late answer to another number does not count */
                if (strcmp(argv[4], "silent")) diag_link_answer(shown, !strcmp(argv[4], "yes"));
            }
            fflush(stdout);
            port_sleep_ms(5);
        }
        diag_session_end("done");
        port_sleep_ms(1500);
        uint64_t t = port_time();
        diag_link_stop();
        printf("stopped in %u ms\n", (unsigned)((port_time() - t) / 10000));
        diag_shutdown();
    } else {
        fprintf(stderr, "see the top of test_diag.c\n");
        return 2;
    }
    return 0;
}

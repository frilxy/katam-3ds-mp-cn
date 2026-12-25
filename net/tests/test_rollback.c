/* Rollback core on its own: exact depths, call counts, drops, sync test. */
#include "../rollback.h"
#include "toy.h"

typedef struct {
    toy_state live, snap[KN_RB_MAX_SLOTS];
    int saves, loads, live_advances, replays, checksums;
    uint16_t last[4];
    uint8_t last_cpu;
    int slots;
    int leak_state, skew_replay;    /* deliberately broken games for the sync test */
    uint64_t leaked;
} game;

static void g_save(void *u, int s) { game *g = u; CHECK(s >= 0 && s < g->slots); g->snap[s] = g->live; g->saves++; }
static void g_load(void *u, int s) { game *g = u; CHECK(s >= 0 && s < g->slots); g->live = g->snap[s]; g->loads++; }
static uint64_t g_sum(void *u, int s) { game *g = u; g->checksums++; return toy_hash(&g->snap[s]); }
static void g_advance(void *u, const uint16_t in[4], uint8_t cpu, int replay)
{
    game *g = u;
    memcpy(g->last, in, sizeof g->last);
    g->last_cpu = cpu;
    if (replay) g->replays++; else g->live_advances++;
    for (int s = 0; s < 4; s++)
        CHECK(!(cpu >> s & 1) || in[s] == 0);
    toy_advance(&g->live, in, cpu);
    if (g->leak_state && ++g->leaked % 100 == 0) g->live.h++;   /* state outside the snapshot */
    if (g->skew_replay && replay) g->live.h++;                  /* replay differs from live */
}

static game G;
static kn_rollback rb;

static void setup(uint8_t mask, int r, int k, int sync)
{
    memset(&G, 0, sizeof G);
    toy_init(&G.live, NULL, 0, 1);
    kn_rb_config c;
    memset(&c, 0, sizeof c);
    c.player_mask = mask;
    c.max_rollback = (uint8_t)r;
    c.save_interval = (uint8_t)k;
    c.sync_test = (uint8_t)sync;
    c.cb.save = g_save; c.cb.load = g_load; c.cb.advance = g_advance; c.cb.checksum = g_sum;
    c.cb.user = &G;
    CHECK(kn_rb_init(&rb, &c) == 0);
    G.slots = kn_rb_slots_needed(&c);
}

static int tick(uint16_t keys)
{
    kn_rb_begin(&rb, &keys);
    return kn_rb_run(&rb);
}

static void give(int slot, uint32_t first, int count, uint16_t keys)
{
    kn_input_msg m;
    memset(&m, 0, sizeof m);
    m.first_frame = first;
    m.count = (uint8_t)count;
    m.ack[0] = rb.next[0];
    for (int i = 0; i < count; i++) m.keys[i] = keys;
    CHECK(kn_rb_remote_input(&rb, slot, &m) == 0);
}

/* Runs the toy straight through: slot 0 holds a, slot 1 holds b until change,
 * then c, and is CPU from cpu_from. */
static uint64_t reference(uint32_t frames, uint16_t a, uint16_t b, uint32_t change, uint16_t c, uint32_t cpu_from)
{
    toy_state t;
    toy_init(&t, NULL, 0, 1);
    for (uint32_t f = 0; f < frames; f++) {
        uint16_t in[4] = { a, f < change ? b : c, 0, 0 };
        uint8_t cpu = 12;
        if (f >= cpu_from) { in[1] = 0; cpu |= 2; }
        toy_advance(&t, in, cpu);
    }
    return toy_hash(&t);
}

int main(void)
{
    /* Stalls exactly at the limit, and a correct guess costs nothing. */
    for (int r = 1; r <= KN_RB_MAX_ROLLBACK; r++) {
        setup(3, r, 1, 0);
        for (int i = 0; i < r; i++) CHECK(tick(5) == 1);
        CHECK(tick(5) == 0 && tick(5) == 0 && rb.stats.stalls == 2);
        CHECK(kn_rb_frame(&rb) == (uint32_t)r && kn_rb_confirmed_frame(&rb) == 0);
        CHECK(G.saves == r && G.loads == 0);
        give(1, 0, r, 0);
        CHECK(tick(5) == 1 && G.loads == 0 && rb.stats.rollbacks == 0);

        /* Wrong from the very first frame: the deepest rollback. */
        setup(3, r, 1, 0);
        for (int i = 0; i < r; i++) tick(5);
        give(1, 0, r, 9);
        G.saves = 0;
        CHECK(tick(5) == 1 && G.loads == 1 && G.replays == r && G.live_advances == r + 1);
        CHECK(kn_rb_last_depth(&rb) == (uint32_t)r && G.saves == 1);
        CHECK(toy_hash(&G.live) == reference((uint32_t)r + 1, 5, 9, 1000, 0, 1000));
    }

    /* Worst case for saves: only the oldest frame is confirmed, and wrong. */
    setup(3, 12, 1, 0);
    for (int i = 0; i < 12; i++) tick(1);
    give(1, 0, 1, 2);
    G.saves = 0;
    CHECK(tick(1) == 1 && G.replays == 12 && G.loads == 1 && G.saves == 12);
    printf("  worst case R=12: 1 load, %d replays + 1 frame, %d saves, %d slots\n", G.replays, G.saves, G.slots);

    /* Rolls back to the first wrong frame, not further. */
    setup(3, 12, 1, 0);
    for (int i = 0; i < 10; i++) tick(1);
    give(1, 0, 7, 0);
    CHECK(tick(1) && G.loads == 0);
    give(1, 7, 2, 3);
    CHECK(tick(1) && G.loads == 1 && G.replays == 4);
    CHECK(toy_hash(&G.live) == reference(12, 1, 0, 7, 3, 1000));

    /* The prediction repeats the last known input, 0 before any. */
    setup(3, 12, 1, 0);
    tick(1);
    CHECK(G.last[0] == 1 && G.last[1] == 0 && G.last_cpu == 12);
    give(1, 0, 1, 0x155);
    tick(2);
    CHECK(G.last[0] == 2 && G.last[1] == 0x155);

    /* Remote ahead of us: everything known, nothing saved but checksum frames. */
    setup(3, 12, 1, 0);
    give(1, 0, 64, 7);
    for (int i = 0; i < 59; i++) CHECK(tick(1) == 1);
    CHECK(G.saves == 0 && G.loads == 0 && kn_rb_confirmed_frame(&rb) == 59);

    /* The first checksum is named 59 and is the state after frame 59 ran. */
    uint32_t cframe;
    uint64_t chash;
    CHECK(tick(1) == 1 && !kn_rb_pop_checksum(&rb, &cframe, &chash));
    CHECK(tick(1) == 1 && !kn_rb_pop_checksum(&rb, &cframe, &chash));   /* saved as frame 60 starts */
    CHECK(tick(1) == 1 && kn_rb_pop_checksum(&rb, &cframe, &chash) && cframe == 59);
    CHECK(chash == reference(60, 1, 7, 1000, 0, 1000) && !kn_rb_pop_checksum(&rb, &cframe, &chash));

    /* INPUT always carries at least the newest frame: when all is acked, when
     * stalled and when holding. Acks for own, empty and dropped slots are 0,
     * and an absurd ack from a peer is clamped. */
    {
        kn_input_msg out, in;
        kn_drop_msg gone;
        uint16_t key = 6;
        setup(7, 12, 1, 0);
        CHECK(!kn_rb_fill_input(&rb, &out));    /* no frame yet */
        for (int i = 0; i < 12; i++) tick(6);
        memset(&in, 0, sizeof in);
        in.count = 12;
        in.ack[0] = 4000000000u;
        CHECK(kn_rb_remote_input(&rb, 1, &in) == 0 && rb.peer_ack[1] == 12);
        in.count = 3;
        CHECK(kn_rb_remote_input(&rb, 2, &in) == 0);
        for (int hold = 0; hold < 2; hold++) {
            kn_rb_run(&rb);
            rb.next[2] = 0;                     /* force the stall */
            CHECK(kn_rb_begin(&rb, hold ? NULL : &key) == 0 && kn_rb_fill_input(&rb, &out));
            CHECK(out.count == 1 && out.first_frame == 11 && out.keys[0] == 6);
            CHECK(out.ack[0] == 0 && out.ack[1] == 12 && out.ack[2] == 0 && out.ack[3] == 0);
        }
        memset(&gone, 0, sizeof gone);
        gone.slot = 1; gone.cpu_frame = 12; gone.count = 12;
        CHECK(kn_rb_drop(&rb, &gone) == 0 && kn_rb_fill_input(&rb, &out) && out.ack[1] == 0);
    }

    /* Drop in the past, present and future; also when the guessed input was 0
     * anyway, because the CPU flag itself was wrong. */
    for (uint16_t held = 0; held < 2; held++) {
        for (uint32_t cpu = 20; cpu <= 40; cpu++) {
            setup(3, 12, 1, 0);
            kn_drop_msg d;
            memset(&d, 0, sizeof d);
            for (int i = 0; i < 30; i++) {
                if (i < 20) give(1, (uint32_t)i, 1, held);
                CHECK(tick(1) == 1);
            }
            d.slot = 1;
            d.cpu_frame = cpu;
            d.count = (uint8_t)cpu;
            for (uint32_t i = 0; i < cpu; i++) d.keys[i] = held;
            CHECK(kn_rb_drop(&rb, &d) == 0 && kn_rb_drop(&rb, &d) == 0);
            for (int i = 0; i < 30; i++) CHECK(tick(1) == 1);
            CHECK(G.loads == (cpu < 30) && kn_rb_confirmed_frame(&rb) == 60);
            CHECK(toy_hash(&G.live) == reference(60, 1, held, 1000, 0, cpu), "cpu %u", cpu);
            d.cpu_frame++;
            CHECK(kn_rb_drop(&rb, &d) == -1);
        }
    }
    /* A drop that contradicts inputs we hold, or leaves a gap, is refused. */
    setup(3, 12, 1, 0);
    give(1, 0, 10, 1);
    kn_drop_msg d;
    memset(&d, 0, sizeof d);
    d.slot = 1; d.cpu_frame = 9; d.count = 9;
    CHECK(kn_rb_drop(&rb, &d) == -1);
    d.cpu_frame = 20; d.first_frame = 11; d.count = 9;
    CHECK(kn_rb_drop(&rb, &d) == -1);

    /* Holding on purpose is not a stall and still applies corrections. */
    setup(3, 12, 1, 0);
    for (int i = 0; i < 5; i++) tick(1);
    give(1, 0, 2, 9);
    CHECK(kn_rb_begin(&rb, NULL) == 0 && kn_rb_run(&rb) == 0);
    CHECK(G.replays == 5 && kn_rb_frame(&rb) == 5 && rb.stats.stalls == 0);
    uint32_t cf = 0;
    CHECK(kn_rb_confirmed_snapshot(&rb, &cf) == 2 && cf == 2 && G.snap[2].frame == 2);

    /* Bad configurations. */
    kn_rb_config c = rb.cfg;
    c.local_slot = 2; CHECK(kn_rb_init(&rb, &c) == -1);
    c.local_slot = 0; c.max_rollback = 25; CHECK(kn_rb_init(&rb, &c) == -1);

    /* The offline sync test passes on a sound game and catches broken ones. */
    for (int n = 1; n <= 24; n += n < 12 ? 11 : 12) {
        uint64_t r = 5;
        for (int broken = 0; broken < 3; broken++) {
            setup(15, 12, 1, n);
            G.leak_state = broken == 1;
            G.skew_replay = broken == 2;
            uint32_t bad = 0;
            for (int f = 0; f < 5000; f++) {
                uint16_t keys[4];
                for (int s = 0; s < 4; s++) keys[s] = (uint16_t)(rnd(&r) & 0x3FF);
                bad += kn_rb_sync_test_tick(&rb, keys) != 0;
            }
            CHECK(broken ? bad > 0 : bad == 0, "n %d broken %d", n, broken);
            CHECK(rb.stats.replayed_frames == (uint32_t)(5000 - n + 1) * (uint32_t)n);
        }
    }
    printf("test_rollback: ok\n");
    return 0;
}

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

/* ---- every save interval ---- */

static void clear(void) { G.saves = G.loads = G.replays = G.live_advances = G.checksums = 0; }

/* Guessing since frame start with only the oldest frame confirmed, and wrong,
 * in every tick at the limit. Returns the most saves seen. */
static int deepest(int r, int k, uint32_t start, int print)
{
    int most = 0, replays = 0;
    setup(3, r, k, 0);
    for (uint32_t f = 0; f < start; f++) { give(1, f, 1, 0); CHECK(tick(1) == 1); }
    for (int i = 0; i < r; i++) {
        clear();
        CHECK(tick(1) == 1 && G.saves <= 1 && !G.loads && !G.replays);     /* no correction: never more than this */
    }
    CHECK(tick(1) == 0);
    for (uint32_t i = 0; i < 130; i++) {
        uint32_t bad = start + i, from;
        give(1, bad, 1, (uint16_t)(1 + i % 2));
        clear();
        CHECK(tick(1) == 1 && G.loads == 1 && G.live_advances == 1);
        CHECK(G.replays >= r && G.replays <= r + k - 1 && G.checksums <= 1);
        from = bad + (uint32_t)(r - G.replays);
        if (i) CHECK(from % (uint32_t)k == 0 || from == start || from % 60 == 0, "from %u", from);
        CHECK(G.saves <= most_saves(r, k, 0), "r %d k %d: %d saves", r, k, G.saves);
        if (i >= (uint32_t)(r + k) && 60 % k == 0) CHECK(G.saves <= (r + k - 1) / k);     /* all on multiples of k by now */
        if (G.saves > most) most = G.saves;
        if (G.replays > replays) replays = G.replays;
    }
    CHECK(replays == r + k - 1);
    if (print) printf("  R=%d K=%d: 1 load, %d replays + 1 frame, at most %d saves, %d slots\n", r, k, replays, most, G.slots);
    /* All known again: the state is that of a run that never guessed. */
    toy_state t;
    toy_init(&t, NULL, 0, 1);
    give(1, start + 130, 60, 3);
    CHECK(tick(1) == 1);
    for (uint32_t f = 0; f < rb.frame; f++) {
        uint16_t in[4] = { 1, f < start ? 0 : f < start + 130 ? (uint16_t)(1 + (f - start) % 2) : 3, 0, 0 };
        toy_advance(&t, in, 12);
    }
    CHECK(toy_hash(&t) == toy_hash(&G.live) && kn_rb_confirmed_frame(&rb) == kn_rb_frame(&rb));
    return most;
}

/* The one more save: the snapshot before the guesses is off the multiples of k,
 * and the multiple after it ran again with known inputs, so it was not kept. */
static void unlucky(int r, int k)
{
    uint32_t from = (uint32_t)k - 1, bad = from + (uint32_t)k - 1;
    setup(3, r, k, 0);
    give(1, 0, (int)from, 0);
    while (rb.frame < from + (uint32_t)r) CHECK(tick(1) == 1);
    give(1, from, k - 1, 7);
    while (rb.frame < bad + (uint32_t)r) CHECK(tick(1) == 1);
    give(1, bad, 1, 9);
    clear();
    CHECK(tick(1) == 1 && G.replays == r + k - 1 && G.saves == most_saves(r, k, 0), "r %d k %d: %d saves", r, k, G.saves);
}

/* Three remote players whose inputs come one by one, in bursts, late, not at
 * all, or end with a DROP; holds and stalls in between. Checks every state that
 * is called confirmed, every checksum and the number of calls of every tick. */
static void random_session(uint64_t seed, int r, int k)
{
    enum { FRAMES = 700 };
    static uint16_t keys[4][FRAMES + 300];
    static uint64_t truth[FRAMES + 300];
    uint64_t R = seed;
    uint32_t cpu_from[4], sums = 0;
    toy_state t;
    int style = (int)rnd_below(&R, 4);
    for (int s = 0; s < 4; s++) {
        uint16_t held = 0;
        cpu_from[s] = s && rnd_below(&R, 3) == 0 ? rnd_below(&R, FRAMES) : UINT32_MAX;
        for (int f = 0; f < FRAMES + 300; f++) {
            if (rnd_below(&R, style == 1 ? 2 : 12) == 0) held = (uint16_t)rnd_below(&R, 1024);
            keys[s][f] = held;
        }
    }
    toy_init(&t, NULL, 0, 1);
    for (uint32_t f = 0; f < FRAMES + 300; f++) {
        uint16_t in[4];
        uint8_t cpu = 0;
        truth[f] = toy_hash(&t);
        for (int s = 0; s < 4; s++) {
            in[s] = f < cpu_from[s] ? keys[s][f] : 0;
            if (f >= cpu_from[s]) cpu |= (uint8_t)(1u << s);
        }
        toy_advance(&t, in, cpu);
    }

    setup(15, r, k, 0);
    while (rb.frame < FRAMES) {
        for (int s = 1; s < 4; s++) {
            uint32_t next = rb.next[s], end = next, lag = next < rb.frame ? rb.frame - next : 0;
            if (!(rb.live_mask >> s & 1)) continue;
            switch (style) {
            case 0: end += rnd_below(&R, 3); break;
            case 1: end += lag >= (uint32_t)r ? 1 : rnd_below(&R, 2); break;                 /* always at the limit */
            case 2: end += rnd_below(&R, 20) == 0 ? lag : 0; break;                          /* bursts */
            default: end += rnd_below(&R, 200) == 0 ? lag : lag > 3 && lag < (uint32_t)r ? 1 : rnd_below(&R, 3); break;
            }
            if (end > rb.frame + 20) end = next;
            if (end > next + KN_MAX_KEYS) end = next + KN_MAX_KEYS;
            if (cpu_from[s] <= next + KN_MAX_KEYS && (end >= cpu_from[s] || (lag >= (uint32_t)r && rnd_below(&R, 30) == 0))) {
                kn_drop_msg d = { .slot = (uint8_t)s, .cpu_frame = cpu_from[s], .first_frame = next, .count = (uint8_t)(cpu_from[s] - next) };
                memcpy(d.keys, keys[s] + next, d.count * sizeof d.keys[0]);
                if (cpu_from[s] <= rb.frame + 100) CHECK(kn_rb_drop(&rb, &d) == 0);
                continue;
            }
            if (end == next) continue;
            uint32_t first = next - (next ? rnd_below(&R, next < 4 ? next : 4) : 0);        /* with repeats */
            if (end - first > KN_MAX_KEYS) first = next;
            kn_input_msg m;
            memset(&m, 0, sizeof m);
            m.first_frame = first;
            m.count = (uint8_t)(end - first);
            m.ack[0] = rb.next[0];
            memcpy(m.keys, keys[s] + first, m.count * sizeof m.keys[0]);
            CHECK(kn_rb_remote_input(&rb, s, &m) == 0);
        }
        clear();
        int hold = rnd_below(&R, 50) == 0;
        uint16_t key = keys[0][rb.frame];
        int ran = kn_rb_begin(&rb, hold ? NULL : &key);
        CHECK(kn_rb_run(&rb) == ran && G.live_advances == ran && G.loads <= 1 && G.checksums <= 1);
        CHECK(G.replays <= (G.loads ? r + k - 1 : 0) && G.live.frame == rb.frame);
        CHECK(G.saves <= (G.loads ? most_saves(r, k, !ran) : ran), "r %d k %d ran %d: %d saves", r, k, ran, G.saves);

        uint32_t c = kn_rb_confirmed_frame(&rb), at = 0, name;
        uint64_t h;
        if (c == rb.frame) CHECK(toy_hash(&G.live) == truth[c]);
        int slot = kn_rb_confirmed_snapshot(&rb, &at);
        CHECK(slot >= 0 || c == rb.frame || c == 0);
        if (slot >= 0) CHECK(at <= c && toy_hash(&G.snap[slot]) == truth[at], "seed %llu frame %u", (unsigned long long)seed, at);
        if (c < rb.frame) CHECK(slot >= 0 && c - at < (uint32_t)k);         /* what the next correction needs */
        while (kn_rb_pop_checksum(&rb, &name, &h)) {
            CHECK(name == 60 * ++sums - 1 && h == truth[name + 1]);         /* none is missing, all are right */
            CHECK(name + 1 <= c);
        }
        CHECK(sums == (c < rb.frame ? c : c - 1) / 60 || c == 0 || (ran && rb.next_check <= c), "%u sums at %u", sums, c);
    }
}

static void interval_tests(void)
{
    for (int r = 1; r <= KN_RB_MAX_ROLLBACK; r++)
        for (int k = 1; k <= KN_RB_MAX_INTERVAL; k++) {
            int most = 0;
            for (uint32_t start = 0; start < 60; start++) {
                int n = deepest(r, k, start, 0);
                if (n > most) most = n;
            }
            CHECK(60 % k || most == (r + k - 1) / k, "r %d k %d: %d", r, k, most);
            if (k > 2 && r >= k && 60 % k == 0) unlucky(r, k);
        }
    for (int k = 1; k <= 4; k++) deepest(12, k, 0, 1);
    kn_rb_config c;
    memset(&c, 0, sizeof c);
    CHECK(kn_rb_slots_needed(&c) == KN_RB_DEFAULT_ROLLBACK + KN_RB_DEFAULT_INTERVAL - 1);
    int runs = 0;
    for (int k = 1; k <= KN_RB_MAX_INTERVAL; k++)
        for (int i = 0; i < 1500; i++, runs++) random_session((uint64_t)(k * 100000 + i), i % 2 ? 12 : 1 + i / 2 % KN_RB_MAX_ROLLBACK, k);
    printf("  %d random sessions with save intervals 1 to %d: ok\n", runs, KN_RB_MAX_INTERVAL);
}

int main(void)
{
    interval_tests();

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

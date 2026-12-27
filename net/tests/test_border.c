/* The rollback limit itself. Two consoles whose buttons reach the other exactly
 * 11, 12 or 13 frames late, different in every frame so that every guess is
 * wrong, and a console that stands still for 0.2 s: one, the other, both.
 * The stop begins at every phase of the snapshot ring. Speed corrections and
 * the frames run after a stop are the app's own (ctr/source/pacing.c).
 *
 *   test_border [table]       table: stalls and recovery for each distance */
#include "../rollback.h"
#include "../../ctr/source/pacing.c"
#include "toy.h"

enum { R = 12, STOP = 12, FRAMES = 500, LOG = 1024 };    /* STOP: refreshes in 0.2 s */

typedef struct { uint32_t at; int slot, count; kn_input_msg m; } packet;

typedef struct {
    int id, k;
    kn_rollback rb;
    Pacer pacer;
    toy_state live, snap[KN_RB_MAX_SLOTS];
    uint64_t log[LOG];              /* hash of the state at each frame, as last computed */
    uint32_t missed, replays, wanted, checked, last_stall;
    int loaded;
    packet box[LOG * 2];
    uint32_t head, tail;
    /* results */
    uint32_t oldest, most_replays;
} console;

static console C[2];
static uint16_t keys_of[2][LOG];
static uint64_t truth[LOG];

static void g_save(void *u, int s) { console *c = u; CHECK(s >= 0 && s < R + c->k - 1); c->snap[s] = c->live; }
static void g_load(void *u, int s)
{
    console *c = u;
    c->live = c->snap[s];
    c->loaded = 1;
    CHECK(c->live.frame == c->wanted, "slot %d holds frame %u, not %u", s, c->live.frame, c->wanted);
    CHECK(toy_hash(&c->live) == truth[c->live.frame], "the state of frame %u was made with wrong buttons", c->live.frame);
}
static uint64_t g_sum(void *u, int s) { console *c = u; return toy_hash(&c->snap[s]); }
static void g_advance(void *u, const uint16_t in[4], uint8_t cpu, int replay)
{
    console *c = u;
    c->replays += replay != 0;
    toy_advance(&c->live, in, cpu);
    CHECK(c->live.frame < LOG);
    c->log[c->live.frame] = toy_hash(&c->live);
}
static void on_trace(void *u, const kn_trace *ev) { if (ev->type == KN_TR_ROLLBACK) ((console *)u)->wanted = ev->frame; }

static void begin(int k)
{
    static int made;
    uint64_t r = 77;
    toy_state t;
    toy_init(&t, NULL, 0, 1);
    for (uint32_t f = 0; f + 1 < LOG && !made; f++) {
        uint16_t in[4] = { 0 };
        truth[f] = toy_hash(&t);
        for (int i = 0; i < 2; i++) {
            do keys_of[i][f] = (uint16_t)(rnd(&r) & 0x3FF); while (f && keys_of[i][f] == keys_of[i][f - 1]);
            in[i] = keys_of[i][f];
        }
        toy_advance(&t, in, 12);
    }
    made = 1;
    for (int i = 0; i < 2; i++) {
        console *c = &C[i];
        memset(c, 0, sizeof *c);
        c->id = i;
        c->k = k;
        toy_init(&c->live, NULL, 0, 1);
        c->log[0] = toy_hash(&c->live);
        pacer_reset(&c->pacer);
        kn_rb_config rc = { .local_slot = (uint8_t)i, .player_mask = 3, .max_rollback = R, .save_interval = (uint8_t)k,
                            .cb = { g_save, g_load, g_advance, g_sum, c }, .trace = on_trace, .trace_user = c };
        CHECK(kn_rb_init(&c->rb, &rc) == 0 && kn_rb_slots_needed(&rc) == R + k - 1);
    }
}

/* One refresh of one console, as in the app: packets, then up to two frames. */
static void refresh(console *c, uint32_t t, uint32_t late, int stopped)
{
    console *o = &C[!c->id];
    if (stopped) { c->missed++; return; }
    int n = pacer_step(&c->pacer, 1 + c->missed);
    c->missed = 0;
    for (int i = 0; i < n; i++) {
        for (; c->tail < c->head && c->box[c->tail].at <= t; c->tail++) {
            const kn_input_msg *m = &c->box[c->tail].m;
            uint32_t next = c->rb.next[o->id];
            CHECK(kn_rb_remote_input(&c->rb, o->id, m) == 0);
            if (c->rb.next[o->id] > next && next < c->rb.frame && c->rb.frame - next > c->oldest) c->oldest = c->rb.frame - next;
        }
        uint32_t f = c->rb.frame;
        c->replays = 0;
        c->loaded = 0;
        int ran = kn_rb_begin(&c->rb, &keys_of[c->id][f]);
        kn_input_msg m;
        if (kn_rb_fill_input(&c->rb, &m)) {
            CHECK(o->head < sizeof o->box / sizeof *o->box);
            o->box[o->head++] = (packet){ .at = t + late, .m = m };
        }
        CHECK(kn_rb_run(&c->rb) == ran && c->live.frame == f + (uint32_t)ran);
        CHECK(c->loaded || !c->replays);
        if (c->replays > c->most_replays) c->most_replays = c->replays;
        if (!ran) c->last_stall = t;
        for (; c->checked <= c->rb.confirmed; c->checked++)
            CHECK(c->log[c->checked] == truth[c->checked], "console %d: confirmed frame %u is wrong", c->id, c->checked);
    }
    pacer_set_speed(&c->pacer, -kn_rb_pace_ppm(&c->rb));
}

typedef struct { uint32_t before, during[2], back, frames; uint32_t oldest, replays; } result;

/* who: bit per console that stops, gap: refreshes between the two stops. */
static result run(uint32_t late, int k, uint32_t phase, int who, uint32_t gap)
{
    result r = { 0 };
    begin(k);
    uint32_t start = 100 + phase, end = start + gap + STOP, base[2] = { 0 }, settled = 0;
    for (uint32_t t = 0; t < FRAMES; t++) {
        if (t == start) for (int i = 0; i < 2; i++) base[i] = C[i].rb.stats.stalls;
        for (int i = 0; i < 2; i++) {
            uint32_t from = start + (i ? gap : 0);
            refresh(&C[i], t, late, (who >> i & 1) && t >= from && t < from + STOP);
        }
        int lead = (int)(C[0].rb.frame - C[1].rb.frame);
        if (t > end && !settled && abs(lead) <= 1) settled = t;
        /* The one that was ahead only gives up what the other had lost. */
        CHECK(!settled || late > R || abs(lead) <= 1, "late %u k %d phase %u: overshoot, lead %d", late, k, phase, lead);
    }
    r.before = base[0] + base[1];
    for (int i = 0; i < 2; i++) {
        r.during[i] = C[i].rb.stats.stalls - base[i];
        if (C[i].oldest > r.oldest) r.oldest = C[i].oldest;
        if (C[i].most_replays > r.replays) r.replays = C[i].most_replays;
    }
    r.back = settled ? settled - end : 0;
    r.frames = C[0].rb.frame < C[1].rb.frame ? C[0].rb.frame : C[1].rb.frame;
    /* It waits no longer than the first new button needs to come over. */
    for (int i = 0; i < 2 && late < R; i++)
        CHECK(C[i].last_stall <= end + late, "late %u: console %d still waits %u refreshes after the stop", late, i, C[i].last_stall - end);
    CHECK(settled, "late %u k %d phase %u who %d: never together again", late, k, phase, who);
    return r;
}

int main(int argc, char **argv)
{
    int table = argc > 1 && !strcmp(argv[1], "table");
    if (table) {
        printf("late  stops         stalls before | after: stopped  other | refreshes until level | oldest wrong  most replays\n");
        for (uint32_t late = 6; late <= 13; late++)
            for (int who = 1; who < 4; who += 2) {
                result r = run(late, 3, 0, who, who == 3 ? 20 : 0);
                printf("%4u  %-12s  %13u | %14u %6u | %21u | %12u %13u\n", late, who == 1 ? "one" : "both, 1/3 s", r.before,
                       r.during[0], r.during[1], r.back, r.oldest, r.replays);
            }
        return 0;
    }
    for (int k = 1; k <= 4; k++) {
        uint32_t ring = (uint32_t)(R + k - 1) * (uint32_t)k, most = 0;
        for (uint32_t late = 11; late <= 13; late++) {
            uint32_t oldest = 0;
            for (uint32_t phase = 0; phase < ring; phase++)
                for (int how = 0; how < 5; how++) {
                    /* one, the other, both at once, one after the other, overlapping */
                    static const struct { int who; uint32_t gap; } hows[] = { { 1, 0 }, { 2, 0 }, { 3, 0 }, { 3, 20 }, { 3, 5 } };
                    result r = run(late, k, phase, hows[how].who, hows[how].gap);
                    CHECK(r.oldest <= R, "went back to a button %u frames old", r.oldest);
                    CHECK(r.replays <= (uint32_t)(R + k - 1), "%u replays", r.replays);
                    CHECK(late > R || r.before == 0, "stalls without a stop, %u late", late);
                    CHECK(late <= R || r.before > 0, "no stalls at %u late", late);
                    if (r.oldest > oldest) oldest = r.oldest;
                    if (r.replays > most) most = r.replays;
                }
            CHECK(oldest == R, "%u late never reached the limit", late);
        }
        CHECK(most == (uint32_t)(R + k - 1), "k %d: the longest replay was only %u", k, most);
        printf("  save every %d: goes back %d frames at most, replays up to %u, %d slots\n", k, R, most, R + k - 1);
    }
    printf("test_border: ok\n");
    return 0;
}

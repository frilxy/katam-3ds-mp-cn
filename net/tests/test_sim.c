/* Deterministic simulation: 2-4 real clients, the relay of host.c, bad links and
 * drifting clocks, all in one process on virtual time. Every client must reach
 * the same confirmed states as a reference run that has no network at all.
 *
 *   test_sim [frames per case] [queued | mixed | local]      default 36000 (10 minutes of play)
 *
 * mixed: only games between consoles with different rollback limits.
 * local: only local wireless, where player 1's console does the server's part.
 * queued: packets wait in the transport until the client's next tick, in a
 * buffer as small as the one of the 3DS's local wireless, and are lost if it is
 * full. Otherwise a client gets each packet the moment it arrives. */
#include "../session.h"
#include "../transport.h"
#include "../host.h"
#include "toy.h"
#include "link.h"

#define FRAME_US (1e6 / 59.7275)
enum { MAX_FRAMES = 400000, MAX_PACKETS = 20000 };

typedef enum { NO_FAULT, SAY_BYE, GO_SILENT, OUTAGE } fault_kind;
typedef struct { int client; fault_kind kind; uint32_t at_frame, ms; } fault;

typedef struct {
    const char *name;
    int players;
    double delay, jitter, loss;     /* player to player: ms, +-ms, fraction */
    double link[KN_SLOTS];          /* if set: each player's own ms to the server */
    const char *profile[KN_SLOTS];  /* if set: from link.h, instead of all of the above */
    double drift[KN_SLOTS];         /* clock speed error, 0.01 = 1% fast */
    int max_rollback, save_interval, slow_only, app_limits, record;
    int every[KN_SLOTS];            /* if set: each player's own save interval */
    int limit[KN_SLOTS];            /* if set: each player's own rollback limit */
    int told[KN_SLOTS];             /* if set: the limit that this player tells the others */
    kn_pace_mode pace;
    fault faults[3];
    uint32_t frames;
    int host_polls;                 /* client 0's console does the server's part, and looks for packets so often per frame; 0: at once */
    double max_stall_pct;           /* asserted when > 0 */
} sim_case;

typedef struct { kn_trace *ev; size_t n, cap; } recording;

/* A transport that never leaves this program. */
enum { BOX_BYTES = 0x2E30, BOX_OVERHEAD = 32, BOX_PACKETS = BOX_BYTES / BOX_OVERHEAD };
typedef struct {
    struct { uint16_t len; uint8_t data[KN_MAX_DATAGRAM]; } p[BOX_PACKETS];
    unsigned head, count, bytes, lost;
    int id, open;
} mailbox;

typedef struct { uint8_t load, replay, save, hash, live; } tick_work;    /* calls in one tick */

typedef struct {
    int id, used, alive;
    kn_session s;
    kn_transport net;
    mailbox box;
    uint8_t save_buf[KN_SAVE_MAX];
    toy_state live, snap[KN_RB_MAX_SLOTS];
    double next_tick, period, clock_rate;
    uint32_t clock_base;
    double outage_until;
    uint16_t expect_key;
    int live_seen, sent_input;
    uint32_t confirmed_done;
    uint64_t *log, *confirmed;      /* hash of the state at each frame */
    recording rec;
    tick_work now, *work;
    uint32_t work_n;
    link_state link;
    double pace_sum, pace_max, pace_net, started_at, finished_at;
    uint32_t play_ticks, pace_swings;
    int swinging;
} client_t;

typedef struct { double at; uint64_t order; int to, from; size_t len; int next_free; uint8_t data[KN_MAX_DATAGRAM]; } packet;

static const sim_case *K;
static int queued;
static client_t C[KN_SLOTS];
static kn_host Rl;
static uint8_t relay_save[KN_SAVE_MAX];
static packet *pool;
static int heap[MAX_PACKETS], heap_n, free_head;
static uint64_t R, order;
static double T;
static uint32_t frames_default = 36000;
static uint16_t *truth[KN_SLOTS];

/* ---- network ---- */

static int before(int a, int b)
{
    return pool[a].at < pool[b].at || (pool[a].at == pool[b].at && pool[a].order < pool[b].order);
}

static void push(int p)
{
    int i = heap_n++;
    while (i && before(p, heap[(i - 1) / 2])) { heap[i] = heap[(i - 1) / 2]; i = (i - 1) / 2; }
    heap[i] = p;
}

static int pop(void)
{
    int top = heap[0], p = heap[--heap_n], i = 0;
    for (;;) {
        int k = 2 * i + 1;
        if (k >= heap_n) break;
        if (k + 1 < heap_n && before(heap[k + 1], heap[k])) k++;
        if (!before(heap[k], p)) break;
        heap[i] = heap[k];
        i = k;
    }
    heap[i] = p;
    return top;
}

static double unit(void) { return (double)(rnd(&R) >> 11) / 9007199254740992.0; }

static double hop_ms(int client)
{
    if (K->link[client] < 0) return 0;          /* on the same console */
    double base = K->link[client] > 0 ? K->link[client] : K->delay / 2;
    double d = base + (unit() - 0.5) * K->jitter;
    if (unit() < 0.005) d += unit() * 40;       /* a straggler, overtaken by later packets */
    return d < 0.1 ? 0.1 : d;
}

static void deliver(double at, int to, int from, const uint8_t *data, size_t len)
{
    CHECK(free_head >= 0, "too many packets in flight");
    int p = free_head;
    free_head = pool[p].next_free;
    pool[p].at = at;
    pool[p].order = order++;
    pool[p].to = to;
    pool[p].from = from;
    pool[p].len = len;
    memcpy(pool[p].data, data, len);
    push(p);
}

static void transmit(int to, int from, const uint8_t *data, size_t len)
{
    int client = to < 0 ? from : to;
    if (K->profile[client]) {
        double at = link_arrival(&C[client].link, link_find(K->profile[client]), to < 0 ? LINK_UP : LINK_DOWN, T, &R);
        if (at >= 0 && T >= C[client].outage_until) deliver(at, to, from, data, len);
        return;
    }
    if (unit() < 1 - sqrt(1 - K->loss) || T < C[client].outage_until) return;
    for (int copies = unit() < 0.01 ? 2 : 1; copies; copies--)
        deliver(T + hop_ms(client) * 1000, to, from, data, len);
}

static void box_send(void *self, const uint8_t *d, size_t n)
{
    mailbox *b = self;
    CHECK(b->open && n <= KN_MAX_DATAGRAM);
    if (d[5] == KN_INPUT) C[b->id].sent_input = 1;
    transmit(-1, b->id, d, n);
}

static void box_put(mailbox *b, const uint8_t *d, size_t n)
{
    if (!b->open || b->count == BOX_PACKETS || b->bytes + n + BOX_OVERHEAD > BOX_BYTES) { b->lost++; return; }
    unsigned i = (b->head + b->count++) % BOX_PACKETS;
    b->p[i].len = (uint16_t)n;
    memcpy(b->p[i].data, d, n);
    b->bytes += (unsigned)n + BOX_OVERHEAD;
}

static size_t box_recv(void *self, uint8_t *buf, size_t cap)
{
    mailbox *b = self;
    if (!b->open || !b->count) return 0;
    size_t n = b->p[b->head].len;
    CHECK(n <= cap);
    memcpy(buf, b->p[b->head].data, n);
    b->head = (b->head + 1) % BOX_PACKETS;
    b->count--;
    b->bytes -= (unsigned)n + BOX_OVERHEAD;
    return n;
}

static void box_close(void *self) { ((mailbox *)self)->open = 0; }

static void relay_send(void *u, uint64_t addr, const uint8_t *d, size_t n) { (void)u; transmit((int)addr, -1, d, n); }

/* ---- game ---- */

static void g_save(void *u, int s)
{
    client_t *c = u;
    CHECK(s >= 0 && s < c->s.rb.slots);
    c->snap[s] = c->live;
    c->now.save++;
    c->now.hash += c->live.frame % KN_RB_CHECK_INTERVAL == 0;     /* the app hashes these at once */
}
static void g_load(void *u, int s) { client_t *c = u; c->live = c->snap[s]; c->now.load++; }
static uint64_t g_sum(void *u, int s) { client_t *c = u; return toy_hash(&c->snap[s]); }

static void g_advance(void *u, const uint16_t in[4], uint8_t cpu, int replay)
{
    client_t *c = u;
    if (!replay) {
        /* Zero local input delay: the buttons read in this very tick are the
         * ones this frame runs on, and they were already on their way. */
        c->live_seen++;
        CHECK(in[c->s.client.slot] == c->expect_key, "local input is not applied at once");
        CHECK(c->sent_input || c->s.send_every > 1, "input was not sent before simulating");
    }
    if (replay) c->now.replay++; else c->now.live++;
    toy_advance(&c->live, in, cpu);
    CHECK(c->live.frame <= MAX_FRAMES);
    c->log[c->live.frame] = toy_hash(&c->live);
    CHECK(c->live.frame > c->confirmed_done || c->log[c->live.frame] == c->confirmed[c->live.frame],
          "a confirmed state changed later");
}

static int g_start(void *u, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    client_t *c = u;
    (void)slot; (void)mask;
    toy_init(&c->live, save, len, seed);
    c->log[0] = c->confirmed[0] = toy_hash(&c->live);
    c->confirmed_done = 0;
    c->started_at = T;
    return 0;
}

static void on_trace(void *u, const kn_trace *ev)
{
    recording *r = u;
    if (r->n == r->cap) {
        r->cap = r->cap ? r->cap * 2 : 4096;
        r->ev = realloc(r->ev, r->cap * sizeof *r->ev);
        CHECK(r->ev);
    }
    r->ev[r->n++] = *ev;
}

/* ---- replaying a recorded session without any network ---- */

typedef struct { toy_state live, snap[KN_RB_MAX_SLOTS]; } replay_game;
static void p_save(void *u, int s) { replay_game *g = u; g->snap[s] = g->live; }
static void p_load(void *u, int s) { replay_game *g = u; g->live = g->snap[s]; }
static uint64_t p_sum(void *u, int s) { replay_game *g = u; return toy_hash(&g->snap[s]); }
static void p_advance(void *u, const uint16_t in[4], uint8_t cpu, int replay) { replay_game *g = u; (void)replay; toy_advance(&g->live, in, cpu); }

static void check_replay(const client_t *c, const uint8_t *save, uint32_t len)
{
    static replay_game g;
    static kn_rollback rb;
    static recording again;
    const kn_rb_stats *a = &c->s.rb.stats, *b = &rb.stats;
    if (!c->rec.n) return;
    again.n = 0;
    toy_init(&g.live, save, len, Rl.seed);
    kn_rb_config rc = c->s.rb.cfg;
    rc.cb = (kn_rb_callbacks){ p_save, p_load, p_advance, p_sum, &g };
    rc.trace = on_trace;
    rc.trace_user = &again;
    CHECK(kn_rb_init(&rb, &rc) == 0);
    for (size_t i = 0; i < c->rec.n; i++)
        CHECK(kn_rb_replay_event(&rb, &c->rec.ev[i]) == 0, "event %zu type %d", i, c->rec.ev[i].type);
    CHECK(again.n == c->rec.n, "%zu events replayed as %zu", c->rec.n, again.n);
    for (size_t i = 0; i < again.n; i++) {
        kn_trace x = c->rec.ev[i], y = again.ev[i];
        if (x.type == KN_TR_FRAME) x.value = y.value = 0;   /* pacing depends on acks */
        CHECK(x.type == y.type && x.local_frame == y.local_frame && x.frame == y.frame && x.hash == y.hash &&
              x.value == y.value && !memcmp(x.keys, y.keys, sizeof x.keys) && x.slot == y.slot && x.cpu_mask == y.cpu_mask,
              "event %zu type %d/%d", i, x.type, y.type);
    }
    CHECK(rb.frame == c->s.rb.frame && toy_hash(&g.live) == toy_hash(&c->live));
    CHECK(a->rollbacks == b->rollbacks && a->replayed_frames == b->replayed_frames && a->max_depth == b->max_depth &&
          a->stalls == b->stalls && a->saves == b->saves && a->loads == b->loads);
}

/* ---- one client ---- */

static uint32_t client_ms(const client_t *c) { return c->clock_base + (uint32_t)(uint64_t)(T * c->clock_rate / 1000); }

/* A swing is a correction of more than 0.3%, counted once until it is below 0.1%. */
static void note_pace(client_t *c, int32_t ppm)
{
    int size = abs(ppm);
    c->pace_sum += size;
    c->pace_net += ppm;
    if (size > c->pace_max) c->pace_max = size;
    if (size > 3000 && !c->swinging) { c->swinging = 1; c->pace_swings++; }
    if (size < 1000) c->swinging = 0;
}

/* The limits of rollback.h for every single tick, and the snapshot that the
 * next correction, or whoever wants confirmed state, will rely on. */
static void check_tick(const client_t *c)
{
    const kn_rollback *rb = &c->s.rb;
    const tick_work *w = &c->now;
    int r = rb->cfg.max_rollback, k = rb->cfg.save_interval;
    CHECK(w->live <= 1 && w->load <= 1 && w->hash <= 1 && w->replay <= (w->load ? r + k - 1 : 0));
    CHECK(w->save <= (w->load ? most_saves(r, k, !w->live) : w->live), "r %d k %d: %d saves", r, k, w->save);
    uint32_t conf = kn_rb_confirmed_frame(rb), at = 0;
    int slot = kn_rb_confirmed_snapshot(rb, &at);
    if (conf < rb->frame) CHECK(slot >= 0 && conf - at < (uint32_t)k);
    if (slot >= 0) CHECK(at <= conf && toy_hash(&c->snap[slot]) == c->confirmed[at]);
}

static void client_tick(client_t *c)
{
    kn_session *s = &c->s;
    uint8_t buf[KN_MAX_DATAGRAM];
    for (size_t n; (n = c->net.recv(c->net.self, buf, sizeof buf)) > 0;) kn_session_recv(s, buf, n, client_ms(c));
    int playing = kn_client_state(&s->client) == KN_PLAYING;
    uint32_t f = s->rb.frame;
    for (int i = 0; i < 3 && playing; i++) {
        const fault *ft = &K->faults[i];
        if (ft->kind == NO_FAULT || ft->client != c->id || f < ft->at_frame) continue;
        if (ft->kind == SAY_BYE) { kn_client_leave(&s->client, KN_BYE_LEFT, client_ms(c)); c->alive = 0; return; }
        if (ft->kind == GO_SILENT) { c->alive = 0; return; }
        if (ft->kind == OUTAGE && c->outage_until == 0) c->outage_until = T + ft->ms * 1000.0;
    }
    int hold = playing && f >= K->frames;
    uint16_t key = playing && !hold ? truth[s->client.slot][f] : 0;
    c->expect_key = key;
    c->live_seen = c->sent_input = 0;
    memset(&c->now, 0, sizeof c->now);
    kn_frame_result r = kn_session_frame(s, client_ms(c), hold ? NULL : &key);

    double period = c->period;
    if (playing && kn_client_state(&s->client) == KN_PLAYING) {
        CHECK(c->live_seen == (r == KN_FRAME_ADVANCED) && s->rb.frame == f + (uint32_t)c->live_seen);
        CHECK(c->live.frame == s->rb.frame);
        uint32_t conf = kn_rb_confirmed_frame(&s->rb);
        CHECK(conf >= c->confirmed_done && conf <= s->rb.frame);
        for (uint32_t k = c->confirmed_done + 1; k <= conf; k++) c->confirmed[k] = c->log[k];
        c->confirmed_done = conf;
        check_tick(c);
        if (!hold && c->work_n < 2 * MAX_FRAMES) c->work[c->work_n++] = c->now;
        int32_t ppm = kn_rb_pace_ppm(&s->rb);
        if (K->slow_only && ppm < 0) ppm = 0;
        if (K->app_limits) ppm = ppm < -1700 ? -1700 : ppm > 20000 ? 20000 : ppm;  /* as in ctr/source/pacing.h */
        period *= 1 + ppm / 1e6;
        if (!hold) { c->play_ticks++; note_pace(c, ppm); }
        else if (c->finished_at == 0) c->finished_at = T;
        if (s->rb.frame == K->frames && c->finished_at == 0) c->finished_at = c->next_tick + period;
    }
    if (kn_client_state(&s->client) > KN_PLAYING) c->alive = 0;
    c->next_tick += period;
}

/* ---- one case ---- */

enum { QUIET, TABLE, LINKS, COSTS, EACH };

/* Average milliseconds of each call on a New 3DS, wide view. A save is what it
 * takes within a rollback. The hash is not measured and not included. */
static const double MS_LOAD = 1.61, MS_REPLAY = 0.41, MS_SAVE = 0.70, MS_LIVE = 3.87, MS_REFRESH = 16.74;

static int ascending(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void print_costs(const sim_case *k)
{
    uint32_t n = 0, late = 0, most_a = 0, most_s = 0;
    double sum = 0;
    for (int i = 0; i < k->players; i++) n += C[i].work_n;
    double *ms = malloc(n * sizeof *ms);
    CHECK(ms && n);
    n = 0;
    for (int i = 0; i < k->players; i++)
        for (uint32_t t = 0; t < C[i].work_n; t++, n++) {
            const tick_work *w = &C[i].work[t];
            ms[n] = w->load * MS_LOAD + w->replay * MS_REPLAY + w->save * MS_SAVE + w->live * MS_LIVE;
            sum += ms[n];
            late += ms[n] > MS_REFRESH;
            if ((uint32_t)w->replay + w->live > most_a) most_a = (uint32_t)w->replay + w->live;
            if (w->save > most_s) most_s = w->save;
        }
    qsort(ms, n, sizeof *ms, ascending);
    printf("%-30s %d %d | %5.2f %6.2f %6.2f %6.2f | %6.3f%% | %3u %3u\n", k->name, k->players, k->save_interval, sum / n,
           ms[(uint64_t)n * 99 / 100], ms[(uint64_t)n * 999 / 1000], ms[n - 1], 100.0 * late / n, most_a, most_s);
    free(ms);
}

/* Pictures a second that are left out if a tick that replays draws nothing, but
 * never more than `row` times running; *late: ticks that had to do both. */
static double left_out(const client_t *c, int row, double seconds, double *late)
{
    uint32_t skipped = 0, both = 0;
    int running = 0;
    for (uint32_t t = 0; t < c->work_n; t++) {
        const tick_work *w = &c->work[t];
        if (!w->replay || !w->live) running = 0;
        else if (running < row) running++, skipped++;
        else running = 0, both++;
    }
    *late = both / seconds;
    return skipped / seconds;
}

static void print_each(const sim_case *k)
{
    printf("%-15s %3.0f", k->name, k->delay);
    for (int i = 0; i < k->players; i++) {
        const client_t *c = &C[i];
        const kn_rb_stats *st = &c->s.rb.stats;
        double sec = (c->finished_at - c->started_at) / 1e6;
        printf(" | %2d: %5.2f %5.2f%% %4.1f %4.1f %2u", c->s.rb.cfg.max_rollback, K->frames / sec, 100.0 * st->stalls / c->play_ticks,
               st->rollbacks / sec, st->rollbacks ? (double)st->replayed_frames / st->rollbacks : 0, st->max_depth);
        if (c->s.rb.cfg.max_rollback < 12)
            for (int row = 1; row <= 3; row++) {
                double late, skipped = left_out(c, row, sec, &late);
                printf(" %4.1f+%3.1f", skipped, late);
            }
    }
    printf("\n");
}

static int host_box[MAX_PACKETS], host_n;      /* waiting for the console that does the server's part to look */

static void empty_host_box(void)
{
    for (int i = 0; i < host_n; i++) {
        packet *p = &pool[host_box[i]];
        kn_host_recv(&Rl, (uint64_t)p->from, p->data, p->len, (uint32_t)(T / 1000));
        p->next_free = free_head;
        free_head = host_box[i];
    }
    host_n = 0;
}

static void run_case(const sim_case *kase, uint64_t seed, int print)
{
    static uint8_t save[3000];
    static sim_case local;
    local = *kase;
    if (!local.frames) local.frames = frames_default;
    K = &local;
    CHECK(K->frames < MAX_FRAMES);
    R = seed;
    T = 0;
    order = 0;
    heap_n = 0;
    free_head = 0;
    for (int i = 0; i < MAX_PACKETS; i++) pool[i].next_free = i + 1 < MAX_PACKETS ? i + 1 : -1;
    for (int s = 0; s < KN_SLOTS; s++) {
        uint16_t held = 0;
        for (uint32_t f = 0; f < K->frames; f++) {      /* about 6 button changes per second */
            if (rnd_below(&R, 10) == 0) held ^= (uint16_t)(1u << rnd_below(&R, 10));
            truth[s][f] = held;
        }
    }
    for (size_t i = 0; i < sizeof save; i++) save[i] = (uint8_t)rnd(&R);

    kn_host_config hc = { .send = relay_send, .save_buf = relay_save, .seed = rnd(&R) };
    CHECK(kn_host_init(&Rl, &hc) == 0);
    for (int i = 0; i < K->players; i++) {
        client_t *c = &C[i];
        uint64_t *log = c->log, *confirmed = c->confirmed;
        tick_work *work = c->work;
        recording rec = c->rec;
        memset(c, 0, sizeof *c);
        c->log = log;
        c->confirmed = confirmed;
        c->work = work;
        c->rec = rec;
        c->rec.n = 0;
        c->id = i;
        c->used = c->alive = 1;
        c->clock_rate = 1 + K->drift[i];
        c->clock_base = (uint32_t)rnd(&R);
        c->period = FRAME_US / c->clock_rate;
        c->next_tick = i * 30000.0 + unit() * FRAME_US;
        kn_session_config sc;
        kn_client_config cc;
        memset(&sc, 0, sizeof sc);
        memset(&cc, 0, sizeof cc);
        sc.game = (kn_rb_callbacks){ g_save, g_load, g_advance, g_sum, c };
        sc.start = g_start;
        sc.max_rollback = (uint8_t)(K->limit[i] ? K->limit[i] : K->max_rollback);
        sc.told_rollback = (uint8_t)K->told[i];
        sc.save_interval = (uint8_t)(K->every[i] ? K->every[i] : K->save_interval);
        sc.pace = K->pace;
        sc.trace = K->record ? on_trace : NULL;
        sc.trace_user = &c->rec;
        snprintf(cc.tag, sizeof cc.tag, "P%d", i);
        cc.save_buf = c->save_buf;
        c->box.id = i;
        c->box.open = 1;
        c->net = (kn_transport){ box_send, box_recv, box_close, &c->box };
        cc.send = c->net.send;
        cc.send_user = c->net.self;
        CHECK(kn_session_init(&c->s, &sc, &cc) == 0);
        CHECK(kn_client_join(&c->s.client, (uint32_t)rnd(&R), client_ms(c)) == 0);
    }
    for (int i = K->players; i < KN_SLOTS; i++) C[i].used = C[i].alive = 0;

    double next_relay = 0, next_sample = 0, spread_sum = 0, spread_max = 0, begun = 0;
    uint32_t samples = 0;
    int poll_n = 0;
    double polled_from = 0;
    host_n = 0;
    double limit = (K->frames * (K->limit[0] ? 20.0 : 3.0) + 6000) * FRAME_US;     /* a limit of 1 crawls at a distance */
    for (;;) {
        CHECK(T < limit, "case \"%s\" did not finish: frames %u %u %u %u", K->name,
              C[0].s.rb.frame, C[1].s.rb.frame, C[2].s.rb.frame, C[3].s.rb.frame);
        double t = next_relay;
        int who = -1;
        for (int i = 0; i < K->players; i++)
            if (C[i].alive && C[i].next_tick < t) { t = C[i].next_tick; who = i; }
        double poll = K->host_polls && poll_n < K->host_polls ? polled_from + poll_n * FRAME_US / K->host_polls : 1e18;
        if (poll < t) { t = poll; who = -2; }
        if (heap_n && pool[heap[0]].at <= t) {          /* arrivals before ticks */
            int p = pop();
            T = pool[p].at;
            if (pool[p].to < 0 && K->host_polls && pool[p].from != 0) { host_box[host_n++] = p; continue; }
            if (pool[p].to < 0) kn_host_recv(&Rl, (uint64_t)pool[p].from, pool[p].data, pool[p].len, (uint32_t)(T / 1000));
            else if (C[pool[p].to].alive && queued) box_put(&C[pool[p].to].box, pool[p].data, pool[p].len);
            else if (C[pool[p].to].alive) kn_session_recv(&C[pool[p].to].s, pool[p].data, pool[p].len, client_ms(&C[pool[p].to]));
            pool[p].next_free = free_head;
            free_head = p;
            continue;
        }
        T = t;
        if (who == -2) {
            empty_host_box();
            poll_n++;
            continue;
        }
        if (who >= 0) {
            client_t *c = &C[who];
            if (who == 0 && K->host_polls) {
                empty_host_box();
                poll_n = 1;
                polled_from = T;
            }
            client_tick(c);
            if (kn_client_can_start(&c->s.client)) {
                int n = 0;
                for (int m = kn_client_present(&c->s.client); m; m &= m - 1) n++;
                if (n == K->players) CHECK(kn_client_start(&c->s.client, save, sizeof save, client_ms(c)) == 0);
            }
            continue;
        }
        kn_host_update(&Rl, (uint32_t)(T / 1000));
        next_relay += 5000;

        int done = 1, alive = 0, playing = 1;
        uint32_t lo = UINT32_MAX, hi = 0;
        for (int i = 0; i < K->players; i++) {
            if (!C[i].alive) continue;
            alive++;
            playing &= kn_client_state(&C[i].s.client) == KN_PLAYING;
            uint32_t f = C[i].s.rb.frame;
            if (f < lo) lo = f;
            if (f > hi) hi = f;
            done &= C[i].confirmed_done == K->frames;
        }
        CHECK(alive, "everyone left");
        if (playing && begun == 0) begun = T;
        if (playing && lo < K->frames && T > begun + 10e6 && T >= next_sample) {
            spread_sum += hi - lo;
            if (hi - lo > spread_max) spread_max = hi - lo;
            samples++;
            next_sample = T + 50000;
        }
        if (playing && done) break;
    }

    /* ---- compare with a run that never saw a network ---- */
    toy_state ref;
    toy_init(&ref, save, sizeof save, Rl.seed);
    for (uint32_t f = 0; f <= K->frames; f++) {
        uint64_t h = toy_hash(&ref);
        for (int i = 0; i < K->players; i++) {
            const client_t *c = &C[i];
            uint32_t upto = c->confirmed_done;
            /* A leaver knows its own last inputs, the server may not. */
            const kn_host_client *rc = &Rl.c[c->s.client.slot];
            if (!c->alive && rc->next < upto) upto = rc->next;
            if (f <= upto)
                CHECK(c->confirmed[f] == h, "case \"%s\" seed %llu: client %d differs from the reference at frame %u",
                      K->name, (unsigned long long)seed, i, f);
        }
        uint16_t in[4] = { 0 };
        uint8_t cpu = 0;
        for (int s = 0; s < KN_SLOTS; s++) {
            if ((Rl.player_mask >> s & 1) && !(Rl.c[s].is == KN_HOST_GONE && f >= Rl.c[s].next)) in[s] = f < K->frames ? truth[s][f] : 0;
            else cpu |= (uint8_t)(1u << s);
        }
        toy_advance(&ref, in, cpu);
    }
    const kn_host_stats *hs = &Rl.stats;
    CHECK(hs->desyncs == 0 && hs->gaps == 0 && hs->contradictions == 0 && hs->overruns == 0 && hs->bad_packets == 0,
          "desyncs %u gaps %u contradictions %u overruns %u bad %u", hs->desyncs, hs->gaps, hs->contradictions, hs->overruns, hs->bad_packets);
    /* Each checksum is sent once, and compared if all players' copies arrive. Whoever is alone has nobody to compare with. */
    int left = 0;
    for (int i = 0; i < K->players; i++) left += C[i].alive;
    CHECK(left < 2 || hs->checks_compared >= K->frames / 60 / (K->every[0] && K->loss > 0.05 ? 8 : 2), "case \"%s\" seed %llu, %d players: only %u checksums compared", K->name,
          (unsigned long long)seed, K->players, hs->checks_compared);

    double rollbacks = 0, replayed = 0, stalls = 0, ticks = 0, pace = 0, seconds = 0;
    uint32_t max_depth = 0, worst_a = 0, worst_s = 0, n = 0;
    for (int i = 0; i < K->players; i++) {
        const kn_rb_stats *st = &C[i].s.rb.stats;
        int r = C[i].s.rb.cfg.max_rollback, k = C[i].s.rb.cfg.save_interval;
        CHECK(k == (K->every[i] ? K->every[i] : K->save_interval ? K->save_interval : KN_RB_DEFAULT_INTERVAL));
        CHECK(C[i].s.bad_inputs == 0 && C[i].s.client.stats.rejected == 0);
        CHECK(st->max_depth <= (uint32_t)(r + k - 1) && st->worst_advances <= (uint32_t)(r + k));
        CHECK(st->worst_saves <= (uint32_t)most_saves(r, k, 0), "saves %u", st->worst_saves);
        if (C[i].alive) CHECK(st->checksums == (K->frames - 1) / KN_RB_CHECK_INTERVAL, "%u checksums", st->checksums);
        check_replay(&C[i], save, sizeof save);
        /* An estimate: repeats sent while stalled, when overtaken, make it read low. */
        if (K->delay <= 100 && K->jitter <= 20 && !K->every[0] && K->loss > 0.05 && C[i].alive && !K->faults[0].kind) {
            double lost = C[i].s.client.stats.input_lost / ((K->players - 1) * (double)K->frames);
            CHECK(lost > K->loss * 0.7 && lost < K->loss * 1.3, "loss counter says %.3f", lost);
        }
        if (st->worst_saves > worst_s) worst_s = st->worst_saves;
        if (st->worst_advances > worst_a) worst_a = st->worst_advances;
        if (st->max_depth > max_depth) max_depth = st->max_depth;
        if (!C[i].alive) continue;
        rollbacks += st->rollbacks;
        replayed += st->replayed_frames;
        stalls += st->stalls;
        ticks += C[i].play_ticks;
        pace += C[i].pace_sum;
        seconds += (C[i].finished_at - C[i].started_at) / 1e6;
        n++;
    }
    double stall_pct = 100 * stalls / ticks;
    if (print == LINKS) {
        double net = 0, top = 0, swings = 0;
        for (int i = 0; i < K->players; i++) {
            net += C[i].pace_net;
            swings += C[i].pace_swings;
            if (C[i].pace_max > top) top = C[i].pace_max;
        }
        printf("%-34s %d | %6.1f %5.2f %4u | %6.2f %6.2f | %5.2f %4.0f | %6.3f%% %6.3f%% %5.2f%% %6.1f\n", K->name, K->players,
               60 * rollbacks / seconds, rollbacks ? replayed / rollbacks : 0, max_depth, 60 * stalls / seconds, n * K->frames / seconds,
               samples ? spread_sum / samples : 0, spread_max, pace / ticks / 1e4, -net / ticks / 1e4, top / 1e4, 60 * swings / seconds);
        if (K->pace == KN_PACE_PAIRWISE) {      /* the correction must not follow the bursts */
            int home = !strncmp(K->name, "home", 4);
            /* A short run has few of them: allow for chance. */
            CHECK(swings < (home ? seconds / 60 : seconds / 10 + 8), "%.1f swings per minute", 60 * swings / seconds);
            CHECK(fabs(net / ticks) < (home ? 500 : K->frames < 12000 ? 4000 : 2000) && (!home || stalls == 0));
        }
    } else if (print == EACH)
        print_each(K);
    else if (print == COSTS)
        print_costs(K);
    else if (print)
        printf("%-26s %d %4.0f %3.0f %3.0f%% | %6.1f %5.2f %4u %6.2f | %6.0f %6.2f%% %6.2f | %5.2f %4.0f %6.2f%% | %3u %3u\n",
               K->name, K->players, K->delay, K->jitter, K->loss * 100,
               60 * rollbacks / seconds, rollbacks ? replayed / rollbacks : 0, max_depth, replayed / (n * (double)K->frames),
               stalls / n, stall_pct, n * K->frames / seconds,
               samples ? spread_sum / samples : 0, spread_max, pace / ticks / 1e4, worst_a, worst_s);
    fflush(stdout);
    if (K->max_stall_pct > 0) CHECK(stall_pct <= K->max_stall_pct, "stalled %.2f%% of ticks", stall_pct);
}

static void header(const char *title)
{
    printf("\n%s\n%-26s %s %4s %3s %4s | %6s %5s %4s %6s | %6s %7s %6s | %5s %4s %7s | %3s %3s\n", title,
           "case", "P", "ms", "+-", "loss", "rb/min", "depth", "max", "replay", "stalls", "stall", "fps",
           "lead", "max", "pace", "adv", "sav");
}

static double average_depth(const client_t *c)
{
    return c->s.rb.stats.rollbacks ? (double)c->s.rb.stats.replayed_frames / c->s.rb.stats.rollbacks : 0;
}

/* Consoles that can go back 12 frames (New) with ones that can do less (Old). */
static void mixed_consoles(int short_games)
{
    /* sound: up to this delay everyone must play at full speed.
     * calm: up to this one the Old console has next to nothing to correct. */
    static const struct { const char *name; int players, limit[KN_SLOTS]; double sound, calm; int told[KN_SLOTS]; } who[] = {
        { "New", 2, { 12, 12 }, 125, 0, { 0 } },
        { "New, Old 6", 2, { 12, 6 }, 125, 25, { 0 } },
        { "New, Old 4", 2, { 12, 4 }, 100, 50, { 0 } },
        { "New, Old 2", 2, { 12, 2 }, 75, 75, { 0 } },
        { "3 New, Old 6", 4, { 12, 12, 12, 6 }, 100, 25, { 0 } },
        { "3 New, Old 4", 4, { 12, 12, 12, 4 }, 100, 50, { 0 } },
        { "3 New, Old 2", 4, { 12, 12, 12, 2 }, 50, 50, { 0 } },
        { "2 New, 2 Old 4", 4, { 12, 12, 4, 4 }, 25, 0, { 0 } },
        { "Old 4, Old 4", 2, { 4, 4 }, 25, 0, { 0 } },
        /* What the app does: an Old one goes back up to 8, and says 4. */
        { "New, Old 8/4", 2, { 12, 8 }, 100, 50, { 0, 4 } },
        { "3 New, Old 8/4", 4, { 12, 12, 12, 8 }, 100, 50, { 0, 0, 0, 4 } },
        { "2 New, 2 Old 8/4", 4, { 12, 12, 8, 8 }, 100, 0, { 0, 0, 4, 4 } },
        { "New, 3 Old 8/4", 4, { 12, 8, 8, 8 }, 100, 0, { 0, 4, 4, 4 } },
        { "Old 8/4, Old 8/4", 2, { 8, 8 }, 100, 0, { 4, 4 } },
        { "New, Old 8", 2, { 12, 8 }, 125, 0, { 0 } },
    };
    static const double delays[] = { 5, 25, 50, 75, 100, 125 };
    printf("Per console: rollback limit: frames per second, stalled ticks, rollbacks per second, frames replayed per\n"
           "rollback, deepest. For an Old one also the pictures per second it leaves out if a tick that replays draws\n"
           "nothing + ticks that must do both, when at most 1, 2 or 3 pictures in a row may be left out. 2%% loss, jitter\n"
           "+-5 ms (+-2 at 5 ms), one-way delay from player to player, correction limits of the app.\n");
    for (unsigned w = 0; w < sizeof who / sizeof *who; w++)
        for (unsigned d = 0; d < sizeof delays / sizeof *delays; d++) {
            sim_case c = { .name = who[w].name, .players = who[w].players, .delay = delays[d], .jitter = d ? 10 : 4, .loss = 0.02, .app_limits = 1 };
            memcpy(c.limit, who[w].limit, sizeof c.limit);
            memcpy(c.told, who[w].told, sizeof c.told);
            run_case(&c, 7000 + d, EACH);
            int same = 1;
            for (int i = 0; i < c.players; i++) {
                const kn_rb_stats *st = &C[i].s.rb.stats;
                double seconds = (C[i].finished_at - C[i].started_at) / 1e6;
                same &= c.limit[i] == c.limit[0];
                if (delays[d] <= who[w].sound)
                    CHECK(seconds < K->frames * FRAME_US / 1e6 * 1.0025 + 0.15 && st->stalls < 0.003 * C[i].play_ticks, "player %d: %.2f fps", i, K->frames / seconds);
                if (delays[d] <= who[w].calm && c.limit[i] < 12)
                    CHECK(st->rollbacks < 1.5 * seconds, "player %d: %.1f rollbacks a second", i, st->rollbacks / seconds);
            }
            if (same)       /* nobody runs ahead of an equal */
                CHECK(fabs(average_depth(&C[0]) - average_depth(&C[1])) < 0.4);
            for (int i = 0; i < c.players && delays[d] <= who[w].sound; i++)    /* the lead is at most the delay */
                CHECK(average_depth(&C[i]) < 2 * delays[d] * 1000 / FRAME_US + 2.6, "player %d: %.1f frames", i, average_depth(&C[i]));
        }

    for (int i = 0; i < short_games; i++) {
        uint64_t q = 190000 + (uint64_t)i;
        sim_case c = { .name = "any limits", .players = 2 + (int)rnd_below(&q, 3), .delay = 5 + rnd_below(&q, 150), .jitter = rnd_below(&q, 40),
                       .loss = rnd_below(&q, 10) / 100.0, .frames = 1500, .record = 1 };
        for (int p = 0; p < c.players; p++) {
            c.limit[p] = 1 + (int)rnd_below(&q, i % 2 ? 12 : KN_RB_MAX_ROLLBACK);
            c.every[p] = 1 + (int)rnd_below(&q, 4);
            if (rnd_below(&q, 2)) c.told[p] = 1 + (int)rnd_below(&q, (uint32_t)c.limit[p]);
            if (i % 4 == 3) {               /* New and Old ones as in the app */
                c.limit[p] = rnd_below(&q, 2) ? 12 : 8;
                c.told[p] = c.limit[p] == 8 ? 4 : 0;
                c.every[p] = 0;
            }
        }
        if (i % 3 == 0) c.faults[0] = (fault){ (int)rnd_below(&q, (uint32_t)c.players), i % 2 ? GO_SILENT : SAY_BYE, rnd_below(&q, 1000), 0 };
        run_case(&c, 8000 + (uint64_t)i, QUIET);
    }
    printf("%d short games, each player with another limit from 1 to %d or 12 and 8 told as 4, some leave: all converged\n", short_games, KN_RB_MAX_ROLLBACK);
}

/* Player 1 hosts. The others are 3 ms +-2 away from it, now and then up to 40 ms more, so two hops from each other. */
static void local_wireless(void)
{
    static const struct { const char *name; int players, limit[KN_SLOTS]; } who[] = {
        { "New hosts New", 2, { 12, 12 } },
        { "New hosts 3 New", 4, { 12, 12, 12, 12 } },
        { "New hosts Old", 2, { 12, 8 } },
        { "Old hosts New", 2, { 8, 12 } },
        { "New: 2 New, Old", 4, { 12, 12, 12, 8 } },
        { "Old hosts 3 New", 4, { 8, 12, 12, 12 } },
        { "New: New, 2 Old", 4, { 12, 12, 8, 8 } },
        { "Old: 2 New, Old", 4, { 8, 12, 12, 8 } },
        { "Old hosts Old", 2, { 8, 8 } },
        { "Old hosts 3 Old", 4, { 8, 8, 8, 8 } },
    };
    printf("Local wireless. After the name how often per frame the host passes packets on, 0 = at once. Columns as in \"mixed\".\n");
    for (int l = 0; l < 2; l++)
        for (unsigned w = 0; w < sizeof who / sizeof *who; w++)
            for (int polls = 0; polls < 3; polls++) {
                char name[40];
                sim_case c = { .name = name, .players = who[w].players, .delay = 6, .jitter = 4, .loss = l ? 0.05 : 0.01,
                               .link = { -1, 3, 3, 3 }, .host_polls = polls, .app_limits = 1 };
                snprintf(name, sizeof name, "%s %d", who[w].name, polls);
                memcpy(c.limit, who[w].limit, sizeof c.limit);
                for (int i = 0; i < c.players; i++) c.told[i] = c.limit[i] == 8 ? 4 : 0;     /* an Old one */
                run_case(&c, 7100 + w, EACH);
                for (int i = 0; i < c.players; i++)
                    CHECK(K->frames / ((C[i].finished_at - C[i].started_at) / 1e6) > 59.4, "player %d too slow", i);
            }
}

int main(int argc, char **argv)
{
    queued = argc > 2 && !strcmp(argv[2], "queued");
    if (argc > 1) frames_default = (uint32_t)strtoul(argv[1], NULL, 10);
    CHECK(frames_default >= 600 && frames_default < MAX_FRAMES);
    int quick = frames_default < 36000;
    pool = malloc(sizeof *pool * MAX_PACKETS);
    for (int i = 0; i < KN_SLOTS; i++) {
        truth[i] = malloc(sizeof **truth * (MAX_FRAMES + 1));
        C[i].log = malloc(sizeof(uint64_t) * (MAX_FRAMES + 2));
        C[i].confirmed = malloc(sizeof(uint64_t) * (MAX_FRAMES + 2));
        C[i].work = malloc(sizeof(tick_work) * 2 * MAX_FRAMES);
    }

    if (argc > 2 && !strcmp(argv[2], "mixed")) {
        mixed_consoles(frames_default < 12000 ? 100 : 400);
        printf("test_sim: ok\n");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[2], "local")) {
        local_wireless();
        printf("test_sim: ok\n");
        return 0;
    }

    printf("Per client, %u frames per case. rb/min: rollbacks per minute. depth/max: frames replayed per\n"
           "rollback. replay: replayed frames per frame. stalls: ticks without a new frame. lead: frames\n"
           "between the furthest-ahead and furthest-behind player (mean, max). pace: mean speed\n"
           "correction. adv/sav: most advance and save calls in one tick.\n", frames_default);

    header("Distance and loss (1% duplicated and 0.5% stragglers up to +40 ms, per hop)");
    static const double delays[] = { 50, 100, 150, 200 };
    for (int p = 2; p <= 4; p++)
        for (int d = 0; d < 4; d++)
            for (int l = 0; l < 2; l++) {
                sim_case c = { .name = "equal distance", .players = p, .delay = delays[d], .jitter = 10, .loss = l ? 0.10 : 0.02 };
                if (d < 2) c.max_stall_pct = 1;
                run_case(&c, 1000 + (uint64_t)(p * 100 + d * 10 + l), 1);
            }

    printf("\nMeasured and harsher links with bursts (link.h), correction limits of the app\n%-34s P | %6s %5s %4s | %6s %6s | %5s %4s | %7s %7s %6s %6s\n",
           "case", "rb/min", "depth", "max", "st/min", "fps", "lead", "max", "pace", "net", "top", "swings");
    static const sim_case links[] = {
        { .name = "home", .players = 2, .profile = { "home-near", "home-far" } },
        { .name = "home, slow and late up", .players = 2, .profile = { "home-near", "home-far-up" } },
        { .name = "home, slow and late down", .players = 2, .profile = { "home-near", "home-far-down" } },
        { .name = "home, 2 and 2", .players = 4, .profile = { "home-near", "home-near", "home-far", "home-far" } },
        { .name = "console", .players = 2, .profile = { "console-near", "console-far" } },
        { .name = "console, slow and late up", .players = 2, .profile = { "console-near", "console-far-up" } },
        { .name = "console, slow and late down", .players = 2, .profile = { "console-near", "console-far-down" } },
        { .name = "console, 2 and 2", .players = 4, .profile = { "console-near", "console-near", "console-far", "console-far" } },
    };
    for (unsigned i = 0; i < sizeof links / sizeof *links; i++) {
        sim_case c = links[i];
        c.app_limits = 1;
        run_case(&c, 1500 + i, LINKS);
        if (i % 4) continue;
        char name[60];
        c.name = name;
        snprintf(name, sizeof name, "  same, no pacing at all");
        c.pace = KN_PACE_OFF;
        run_case(&c, 1500 + i, LINKS);
        snprintf(name, sizeof name, "  same, clocks 0.02%% apart");
        c.pace = KN_PACE_PAIRWISE;
        c.drift[0] = 0.0002;
        run_case(&c, 1500 + i, LINKS);
    }

    header("Local wireless, assumed 3 ms +-2 per hop: player 1's console hosts, the others are one hop away");
    for (int p = 2; p <= 4; p += 2)
        for (int polls = 0; polls < 2; polls++)
            for (int l = 0; l < 2; l++) {
                sim_case c = { .name = polls ? "host once per frame" : "host at once", .players = p, .delay = 6, .jitter = 4,
                               .loss = l ? 0.05 : 0.01, .link = { -1, 3, 3, 3 }, .host_polls = polls, .max_stall_pct = 0.1 };
                run_case(&c, 1800 + (uint64_t)(p * 10 + polls * 2 + l), 1);
            }

    header("Clocks that run at different speeds");
    static const double drifts[] = { 0.001, 0.003, 0.01 };
    for (int i = 0; i < 3; i++) {
        sim_case c = { .name = i == 0 ? "drift 0.1%" : i == 1 ? "drift 0.3%" : "drift 1%", .players = 2, .delay = 100, .jitter = 10, .loss = 0.02,
                       .drift = { drifts[i], 0 }, .max_stall_pct = 1 };
        run_case(&c, 2000 + (uint64_t)i, 1);
        c.players = 4;
        c.drift[1] = drifts[i] / 2; c.drift[2] = 0; c.drift[3] = -drifts[i] / 2;
        run_case(&c, 2010 + (uint64_t)i, 1);
    }
    {
        sim_case c = { .name = "drift 1%, slow-only pace", .players = 4, .delay = 100, .jitter = 10, .loss = 0.02,
                       .drift = { 0.005, 0, -0.005, 0.002 }, .slow_only = 1, .max_stall_pct = 1 };
        run_case(&c, 2020, 1);
        c.name = "drift 1%, no pacing"; c.pace = KN_PACE_OFF; c.slow_only = 0; c.max_stall_pct = 0;
        run_case(&c, 2020, 1);
    }

    header("Players at unequal distance: 20, 20 and 120 ms from the server (one way)");
    {
        sim_case c = { .name = "pace: pairwise acks", .players = 3, .delay = 140, .jitter = 6, .loss = 0.02, .link = { 20, 20, 120 } };
        run_case(&c, 3000, 1);
        c.name = "pace: advantage field"; c.pace = KN_PACE_FIELD;
        run_case(&c, 3000, 1);
    }

    header("Other rollback limits and save intervals");
    {
        sim_case c = { .name = "limit 8", .players = 2, .delay = 100, .jitter = 10, .loss = 0.02, .max_rollback = 8 };
        run_case(&c, 4000, 1);
        c.name = "limit 16"; c.delay = 200; c.max_rollback = 16;
        run_case(&c, 4001, 1);
        c.name = "limit 12, save every 2nd"; c.delay = 150; c.max_rollback = 12; c.save_interval = 2;
        run_case(&c, 4002, 1);
        c.name = "limit 12, save every 4th"; c.save_interval = 4; c.players = 4;
        run_case(&c, 4003, 1);
    }

    printf("\nCost of one tick in ms for each save interval K, from times measured on a New 3DS, wide view, without\n"
           "the hash of every 60th frame. over: ticks longer than one refresh. Each session is replayed from its trace.\n"
           "%-30s P K | %5s %6s %6s %6s | %7s | %3s %3s\n", "case", "avg", "99%", "99.9%", "most", "over", "adv", "sav");
    static const sim_case costs[] = {
        { .name = "home", .players = 2, .profile = { "home-near", "home-far" }, .app_limits = 1 },
        { .name = "console, 2 and 2", .players = 4, .profile = { "console-near", "console-near", "console-far", "console-far" }, .app_limits = 1 },
        { .name = "100 ms, 2% loss", .players = 4, .delay = 100, .jitter = 10, .loss = 0.02 },
        { .name = "150 ms +-30, 10% loss", .players = 4, .delay = 150, .jitter = 30, .loss = 0.10 },
        { .name = "200 ms, 5% loss: stalls", .players = 3, .delay = 200, .jitter = 20, .loss = 0.05 },
        { .name = "100 ms, clocks 1% apart", .players = 3, .delay = 100, .jitter = 10, .loss = 0.02, .drift = { 0.005, 0, -0.005 } },
        { .name = "100 ms, 3 s outage", .players = 3, .delay = 100, .jitter = 10, .loss = 0.02, .faults = { { 1, OUTAGE, 900, 3000 } } },
    };
    for (unsigned i = 0; i < sizeof costs / sizeof *costs; i++)
        for (int k = 1; k <= 4; k++) {
            sim_case c = costs[i];
            c.save_interval = k;
            c.record = 1;
            run_case(&c, 4200 + i, COSTS);
        }

    /* ---- every kind of link with every limit, each player with its own interval ---- */
    int mixed = quick ? 150 : 1000;
    for (int i = 0; i < mixed; i++) {
        uint64_t q = 90000 + (uint64_t)i;
        sim_case c = { .name = "mixed", .players = 2 + (int)rnd_below(&q, 3), .delay = 10 + rnd_below(&q, 200), .jitter = rnd_below(&q, 60),
                       .loss = rnd_below(&q, 20) / 100.0, .frames = 1500, .record = 1 };
        c.max_rollback = i % 2 ? 12 : 4 + (int)rnd_below(&q, KN_RB_MAX_ROLLBACK - 3);
        for (int p = 0; p < c.players; p++) {
            c.every[p] = 1 + (i % 3 ? (i + p) % 4 : (int)rnd_below(&q, KN_RB_MAX_INTERVAL));
            c.drift[p] = (rnd_below(&q, 101) - 50.0) / 20000;
        }
        run_case(&c, 6000 + (uint64_t)i, QUIET);
    }
    printf("\n%d short games, each player with another save interval, limits 4 to %d: all converged\n", mixed, KN_RB_MAX_ROLLBACK);

    header("Recorded, then replayed from the trace alone: same rollbacks, stalls and hashes");
    {
        sim_case c = { .name = "record and replay", .players = 3, .delay = 200, .jitter = 20, .loss = 0.10, .record = 1 };
        run_case(&c, 4100, 1);
    }

    /* ---- players leaving at awkward moments; each session is replayed too ---- */
    int runs = 0;
    static const uint32_t moments[] = { 0, 1, 5, 11, 12, 13, 59, 60, 61, 119, 120, 300, 777 };
    for (int seed = 0; seed < (quick ? 2 : 12); seed++)
        for (unsigned m = 0; m < sizeof moments / sizeof *moments; m++)
            for (int kind = 0; kind < 6; kind++) {
                sim_case c = { .name = "leaver", .players = 2 + (seed + (int)m) % 3, .delay = 50.0 * (1 + seed % 4), .jitter = 20,
                               .loss = 0.10, .frames = 1500, .save_interval = 1 + (seed + (int)m + kind) % 4, .record = 1 };
                if (seed % 3 == 2) for (int p = 0; p < 4; p++) c.every[p] = 1 + (p + kind) % 4;
                if ((kind == 2 || kind == 3) && c.players < 3) c.players = 3;
                c.faults[0].client = (seed + kind) % c.players;
                c.faults[0].at_frame = moments[m];
                c.faults[0].kind = kind % 2 ? GO_SILENT : SAY_BYE;
                if (kind == 2 || kind == 3) {           /* two at about the same time */
                    c.faults[1] = c.faults[0];
                    c.faults[1].client = (c.faults[0].client + 1) % c.players;
                    c.faults[1].at_frame += (uint32_t)seed % 4;
                    c.faults[1].kind = seed % 2 ? GO_SILENT : SAY_BYE;
                }
                if (kind == 4) { c.faults[0].kind = OUTAGE; c.faults[0].ms = m % 2 ? 11000 : 3000; }    /* comes back */
                if (kind == 5) { c.faults[0].kind = OUTAGE; c.faults[0].ms = 14000; }   /* too late */
                run_case(&c, 5000 + (uint64_t)(seed * 1000 + (int)m * 10 + kind), 0);
                int gone = 0;
                for (int i = 0; i < K->players; i++) gone += !C[i].alive;
                CHECK(gone == (kind == 4 ? 0 : kind == 2 || kind == 3 ? 2 : 1), "gone %d kind %d", gone, kind);
                runs++;
            }
    printf("\n%d games with players leaving, dying, two at once, or losing the network for 3, 11 and 14 s: all converged\n", runs);
    printf("test_sim: ok\n");
    return 0;
}

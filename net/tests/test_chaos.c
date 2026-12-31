/* Whole sessions of 2 to 4 real clients (session.c, client.c, rollback.c) and the relay of host.c on a bad
 * network, with people who leave, vanish, come back and start again at any moment, also two at once.
 *   test_chaos [first seed] [seeds] [hostile]
 * What must hold, whatever happens:
 *   - consoles in the same game agree on every confirmed hash and got the same save, seed, players and colours
 *   - nobody fails, no DESYNC, no input that contradicts another
 *   - once the network is good and nobody leaves any more, everybody still there plays at full speed or stands in the lobby
 * hostile: packets are changed on the way. Then only the memory checks and the limits of the state count. */
#include "../session.h"
#include "../host.h"
#include "toy.h"

enum { QUEUE = 30000, PEERS = 6, LOG = 4000 };
typedef struct { uint32_t at; int to; uint64_t from; uint32_t order; size_t len; uint8_t *data; } packet;
static packet Q[QUEUE];
static int qn;
static uint32_t order_;
static uint64_t R, SEED;
static uint32_t now, loss, dup, min_delay, jitter, spike;
static int hostile, calm;

typedef struct {
    kn_session s;
    uint8_t save_buf[KN_SAVE_MAX];
    int used, cut_up, cut_down, slow_poll, polled, in_game, want_leave;
    uint32_t cut_until, frames_at, clock_off, next_tick, tick_every, wish_at;
    uint32_t game, save_crc, seed; uint8_t mask, colours[4];
    toy_state live, snap[KN_RB_MAX_SLOTS];
    int fails_ok;
    packet in[4096]; int inn;    /* waits in the socket */
} peer;
static peer P[PEERS];
static kn_host H;
static uint8_t host_save[KN_SAVE_MAX];
static uint32_t games, plays, drops2, rejoins, desyncs, gaps;

/* what the games so far agreed on */
static struct { uint32_t id, crc, seed; uint8_t mask, colours[4]; uint64_t hash[LOG]; uint8_t have[LOG], who[LOG]; uint32_t at[LOG]; } G[64];
static uint32_t alone, compared;
static int gn;

static void show(void)
{
    printf("seed %llu now %u host state %d\n", (unsigned long long)SEED, now, H.state);
    for (int i = 0; i < PEERS; i++)
        if (P[i].used) {
            const kn_rollback *rb = &P[i].s.rb;
            printf(" peer %d state %d slot %d frame %u conf %u next %u %u %u %u live %x bad_inputs %u rx %u game %x\n", i, P[i].s.client.state, P[i].s.client.slot, rb->frame,
                   rb->confirmed, rb->next[0], rb->next[1], rb->next[2], rb->next[3], rb->live_mask, P[i].s.bad_inputs, now - P[i].s.client.last_rx, P[i].s.client.game_id);
        }
    for (int i = 0; i < 4; i++) printf(" host slot %d is %d next %u loaded %d started %d\n", i, H.c[i].is, H.c[i].next, H.c[i].loaded, H.c[i].started);
}
#define MUST(c, ...) do { if (!(c)) { show(); CHECK(c, __VA_ARGS__); } } while (0)

static void post(int to, uint64_t from, const uint8_t *data, size_t len)
{
    for (int copies = rnd_below(&R, 1000) < dup ? 2 : 1; copies > 0; copies--) {
        if (rnd_below(&R, 100) < loss) continue;
        MUST(qn < QUEUE, "queue full");
        packet *p = &Q[qn++];
        p->at = now + 1 + min_delay + (jitter ? rnd_below(&R, jitter) : 0) + (rnd_below(&R, 1000) < spike ? rnd_below(&R, 1500) : 0);
        p->to = to; p->from = from; p->len = len; p->order = order_++;
        p->data = malloc(len);
        memcpy(p->data, data, len);
    }
}
static void peer_send(void *u, const uint8_t *d, size_t n) { peer *p = u; if ((int32_t)(now - p->cut_until) >= 0 || !p->cut_up) post(-1, (uint64_t)(p - P) + 2, d, n); }
static void relay_send(void *u, uint64_t addr, const uint8_t *d, size_t n) { (void)u; post((int)addr - 2, 0, d, n); }
static void g_save(void *u, int s) { peer *p = u; p->snap[s] = p->live; }
static void g_load(void *u, int s) { peer *p = u; p->live = p->snap[s]; }
static uint64_t g_sum(void *u, int s) { peer *p = u; return toy_hash(&p->snap[s]); }
static void g_adv(void *u, const uint16_t in[4], uint8_t cpu, int r) { peer *p = u; (void)r; toy_advance(&p->live, in, cpu); }
static int g_start(void *u, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    peer *p = u;
    (void)slot;
    p->save_crc = kn_crc32(save, len); p->seed = seed; p->mask = mask;
    toy_init(&p->live, save, len, seed);
    p->in_game = 1;
    return 0;
}
static int game_of(const peer *p)
{
    uint32_t id = p->s.client.game_id;
    for (int i = 0; i < gn; i++)
        if (G[i].id == id) {
            if (!hostile) MUST(G[i].crc == p->save_crc && G[i].seed == p->seed && G[i].mask == p->mask && !memcmp(G[i].colours, p->s.client.start_colour, 4), "different START");
            return i;
        }
    if (gn == 64) return -1;
    memset(&G[gn], 0, sizeof G[gn]);
    G[gn].id = id; G[gn].crc = p->save_crc; G[gn].seed = p->seed; G[gn].mask = p->mask;
    memcpy(G[gn].colours, p->s.client.start_colour, 4);
    games++;
    return gn++;
}
static void on_trace(void *u, const kn_trace *ev)
{
    peer *p = u;
    if (ev->type == KN_TR_DESYNC) { desyncs++; if (!hostile) MUST(0, "DESYNC"); }
    if (ev->type != KN_TR_HASH || hostile) return;
    int g = game_of(p);
    uint32_t k = ev->frame / 60;
    if (g < 0) return;
    k %= LOG;
    /* Whoever was removed plays on with its own buttons until it hears of it: only what the relay has of it counts. */
    int me = p->s.client.slot;
    if (H.game_id != G[g].id || (H.c[me].is == KN_HOST_GONE && H.c[me].next <= ev->frame)) { alone++; return; }
    if (G[g].have[k] && H.c[G[g].who[k]].is == KN_HOST_GONE && H.c[G[g].who[k]].next <= ev->frame) G[g].have[k] = 0;
    if (G[g].at[k] != ev->frame) G[g].have[k] = 0, G[g].at[k] = ev->frame;
    if (G[g].have[k]) { compared++; MUST(G[g].hash[k] == ev->hash, "hash of frame %u differs", ev->frame); }
    G[g].have[k] = 1; G[g].hash[k] = ev->hash; G[g].who[k] = (uint8_t)me;
}

static void make(int i)
{
    peer *p = &P[i];
    for (int k = 0; k < p->inn; k++) free(p->in[k].data);
    memset(p, 0, sizeof *p);
    static const uint8_t limits[][2] = { { 12, 0 }, { 12, 0 }, { 8, 4 }, { 8, 0 }, { 24, 0 } };
    const uint8_t *l = limits[rnd_below(&R, 5)];
    kn_session_config sc = { .game = { g_save, g_load, g_adv, g_sum, p }, .start = g_start, .trace = on_trace, .trace_user = p, .max_rollback = l[0], .told_rollback = l[1],
                             .save_interval = (uint8_t)(1 + rnd_below(&R, 4)) };
    kn_client_config cc = { .save_buf = p->save_buf, .send = peer_send, .send_user = p };
    snprintf(cc.tag, sizeof cc.tag, "P%d", i);
    MUST(kn_session_init(&p->s, &sc, &cc) == 0, "init");
    p->used = 1;
    p->cut_until = now;
    p->clock_off = (uint32_t)rnd(&R);
    p->tick_every = 16 + (uint32_t)rnd_below(&R, 2);
    p->next_tick = now;
    MUST(kn_client_join(&p->s.client, (uint32_t)rnd(&R), now + p->clock_off) == 0, "join");
}

static int over_now(const peer *p) { return p->s.client.state >= KN_REFUSED; }

static void take(packet *q)
{
    if (hostile && rnd_below(&R, 6) == 0) {
        for (int k = (int)rnd_below(&R, 4); k >= 0; k--) {
            size_t at = rnd_below(&R, 3) ? rnd_below(&R, q->len > 60 ? 60 : (uint32_t)q->len) : rnd_below(&R, (uint32_t)q->len);
            if (at >= 8 && at < 16) continue;          /* the token stays right */
            q->data[at] = rnd_below(&R, 2) ? (uint8_t)rnd(&R) : (uint8_t)(q->data[at] ^ 1u << rnd_below(&R, 8));
        }
        if (rnd_below(&R, 12) == 0) {
            size_t n = rnd_below(&R, (uint32_t)q->len) + 1;
            uint8_t *d = malloc(n); memcpy(d, q->data, n); free(q->data); q->data = d; q->len = n;
        }
    }
    if (q->to < 0) {
        uint32_t g0 = H.stats.gaps;
        kn_host_recv(&H, q->from, q->data, q->len, now);
        uint8_t here = kn_host_present(&H);
        if (!hostile) MUST(H.stats.gaps == g0 || !(here & (here - 1)), "a gap that would stop the game");
        free(q->data);
    } else if (q->to < PEERS && P[q->to].used && !(P[q->to].cut_down && (int32_t)(now - P[q->to].cut_until) < 0) && P[q->to].inn < 4096) {
        P[q->to].in[P[q->to].inn++] = *q;
    } else free(q->data);
}

static void tick(int i)
{
    peer *p = &P[i];
    for (int k = 0; k < p->inn; k++) { kn_session_recv(&p->s, p->in[k].data, p->in[k].len, now + p->clock_off); free(p->in[k].data); }
    p->inn = 0;
    kn_client_update(&p->s.client, now + p->clock_off);
    uint16_t keys = (uint16_t)(rnd_below(&R, 4) ? P[i].live.vel[0] & 0x3FF : rnd(&R) & 0x3FF);
    if (!calm && rnd_below(&R, 2000) == 0) p->next_tick += rnd_below(&R, 1500);     /* loads something, or the lid */
    kn_session_frame(&p->s, now + p->clock_off, calm || rnd_below(&R, 300) ? &keys : NULL);
    const kn_client *c = &p->s.client;
    if (c->state == KN_PLAYING) {
        const kn_rollback *rb = &p->s.rb;
        MUST(rb->live_mask >> c->slot & 1 && rb->frame - rb->confirmed <= rb->cfg.max_rollback && p->live.frame == rb->frame, "rollback state");
        if (!hostile) game_of(p);
    }
    if (c->state == KN_FAILED && !hostile) MUST(0, "FAILED");
    MUST(c->chunk_done <= c->chunk_total && c->chunk_total <= KN_MAX_CHUNKS, "chunks");
    if (!hostile) MUST(p->s.bad_inputs == 0, "bad inputs");
}

static void run_ms(uint32_t ms, uint32_t host_every)
{
    for (uint32_t end = now + ms; now != end; now++) {
        /* in the order of their arrival times; equal times in order of sending */
        for (;;) {
            int best = -1;
            for (int i = 0; i < qn; i++)
                if ((int32_t)(now - Q[i].at) >= 0 && (best < 0 || (int32_t)(Q[i].at - Q[best].at) < 0 || (Q[i].at == Q[best].at && Q[i].order < Q[best].order))) best = i;
            if (best < 0) break;
            packet q = Q[best];
            Q[best] = Q[--qn];
            take(&q);
        }
        if (now % host_every == 0) kn_host_update(&H, now);
        for (int i = 0; i < PEERS; i++)
            if (P[i].used && (int32_t)(now - P[i].next_tick) >= 0) { P[i].next_tick += P[i].tick_every; if ((int32_t)(now - P[i].next_tick) > 100) P[i].next_tick = now; tick(i); }
    }
}

static void session(uint64_t seed)
{
    static uint8_t save[KN_SAVE_MAX];
    SEED = seed; R = seed * 77777 + 5;
    for (int i = 0; i < qn; i++) free(Q[i].data);
    qn = 0; gn = 0; calm = 0;
    for (int i = 0; i < PEERS; i++) { for (int k = 0; k < P[i].inn; k++) free(P[i].in[k].data); memset(&P[i], 0, sizeof P[i]); }
    now = (uint32_t)rnd(&R);
    if (rnd_below(&R, 3) == 0) now = 0u - rnd_below(&R, 60000);
    static const uint32_t L[] = { 0, 2, 5, 20, 40 }, D[] = { 0, 20, 60, 120 }, J[] = { 0, 10, 40, 150 };
    loss = L[rnd_below(&R, 5)]; min_delay = D[rnd_below(&R, 4)]; jitter = J[rnd_below(&R, 4)]; dup = rnd_below(&R, 60); spike = rnd_below(&R, 3) ? 0 : 10;
    kn_host_config hc = { .send = relay_send, .save_buf = host_save, .seed = seed };
    MUST(kn_host_init(&H, &hc) == 0, "host");
    uint32_t host_every = rnd_below(&R, 2) ? 10 : 17;
    int people = 2 + (int)rnd_below(&R, 3);
    for (int i = 0; i < people; i++) make(i);
    int steps = 60 + (int)rnd_below(&R, 200);
    for (int t = 0; t < steps; t++) {
        run_ms(rnd_below(&R, 400), host_every);
        for (int i = 0; i < PEERS; i++) {
            peer *p = &P[i];
            if (!p->used) { if (rnd_below(&R, 60) == 0) make(i), rejoins++; continue; }
            kn_client *c = &p->s.client;
            if (over_now(p)) {
                if (kn_client_flushed(c) && rnd_below(&R, 5) == 0) { if (rnd_below(&R, 2)) make(i), rejoins++; else p->used = 0; }
                continue;
            }
            if (rnd_below(&R, 6) == 0) kn_client_set_colour(c, (uint8_t)rnd_below(&R, 24), now + p->clock_off);
            if (rnd_below(&R, 10) == 0) { uint8_t tr[36]; for (int k = 0; k < 36; k++) tr[k] = (uint8_t)rnd(&R); kn_client_set_treasures(c, rnd_below(&R, 5) ? tr : NULL, now + p->clock_off); }
            if (kn_client_can_start(c) && rnd_below(&R, 4) == 0) {
                uint32_t len = rnd_below(&R, 3) ? 1 + rnd_below(&R, 9000) : 1 + rnd_below(&R, KN_SAVE_MAX);
                for (uint32_t k = 0; k < len; k += 97) save[k] = (uint8_t)rnd(&R);
                kn_client_start(c, save, len, now + p->clock_off);
            }
            uint32_t rare = c->state == KN_PLAYING ? 80 : c->state >= KN_REQUESTING && c->state < KN_PLAYING ? 25 : 120;
            if (rnd_below(&R, rare) == 0) {
                kn_client_leave(c, (kn_client_bye)rnd_below(&R, 3), now + p->clock_off);
                if (rnd_below(&R, 3) == 0)      /* somebody else in the same millisecond */
                    for (int k = 0; k < PEERS; k++) if (k != i && P[k].used && !over_now(&P[k])) { kn_client_leave(&P[k].s.client, KN_BYE_LEFT, now + P[k].clock_off); drops2++; break; }
            } else if (rnd_below(&R, rare) == 0) {
                p->cut_until = now + rnd_below(&R, rnd_below(&R, 3) ? 3000 : 14000);
                p->cut_up = rnd_below(&R, 3) != 0; p->cut_down = !p->cut_up || rnd_below(&R, 2);
            } else if (rnd_below(&R, 4 * rare) == 0) {      /* wireless: the node is gone */
                kn_host_lost(&H, (uint64_t)i + 2, now);
                p->used = 0;
            }
        }
    }
    /* now all is well */
    calm = 1; loss = 0; jitter = 5; min_delay = 10; spike = 0; dup = 0;
    for (int i = 0; i < PEERS; i++) P[i].cut_until = now;
    run_ms(45000, host_every);
    int in_game = 0;
    uint32_t f0[PEERS] = { 0 };
    for (int i = 0; i < PEERS; i++)
        if (P[i].used && P[i].s.client.state == KN_PLAYING) f0[i] = P[i].s.rb.frame, in_game++;
    plays += in_game;
    run_ms(6000, host_every);
    for (int i = 0; i < PEERS && !hostile; i++) {
        peer *p = &P[i];
        if (!p->used || over_now(p)) continue;
        kn_state st = p->s.client.state;
        MUST(st == KN_PLAYING || st == KN_LOBBY_JOINED, "peer %d hangs in state %d", i, st);
        if (st == KN_PLAYING) MUST(p->s.rb.frame - f0[i] > 250, "peer %d: %u frames in 6 s", i, p->s.rb.frame - f0[i]);
        if (st == KN_PLAYING) MUST(H.state == KN_LOBBY_IN_GAME && p->s.client.game_id == H.game_id, "peer %d plays alone", i);
        int s = p->s.client.slot;
        MUST(H.c[s].is == KN_HOST_PRESENT && H.c[s].token == p->s.client.token, "the relay does not know peer %d", i);
    }
    if (!hostile) MUST(H.stats.contradictions == 0 && H.stats.overruns == 0 && H.stats.bad_packets == 0 && H.stats.desyncs == 0, "relay: gaps %u contradictions %u overruns %u bad %u desyncs %u",
                       H.stats.gaps, H.stats.contradictions, H.stats.overruns, H.stats.bad_packets, H.stats.desyncs);
    gaps += H.stats.gaps;
}

int main(int argc, char **argv)
{
    uint64_t first = argc > 1 ? strtoull(argv[1], NULL, 10) : 1, n = argc > 2 ? strtoull(argv[2], NULL, 10) : 200;
    hostile = argc > 3 && !strcmp(argv[3], "hostile");
    for (uint64_t s = first; s < first + n; s++) session(s);
    printf("test_chaos%s: seeds %llu to %llu ok. %u games, %u players still in a game at the end, %u times two left at once, %u joins later, %u gaps at the relay, %u desyncs, %u hashes compared, %u of removed players\n",
           hostile ? " hostile" : "", (unsigned long long)first, (unsigned long long)(first + n - 1), games, plays, drops2, rejoins, gaps, desyncs, compared, alone);
    return 0;
}

/* A console behind a radio that carries only so many packets a second, both ways together, with long
 * queues in front of it. Real clients, the host's relay, virtual time.
 *
 * The game must come back by itself once the radio is fast enough again. Waiting consoles that repeat
 * their last packet at the full rate would keep the queues full for minutes. And a good link, also one
 * with loss, must get every packet as soon as there is one. */
#include "../host.h"
#include "../session.h"
#include "toy.h"

#define FRAME_MS (1000 / 59.7275)
enum { HEALED_AFTER_S = 10, QUEUE = 4096, PACKET_MAX = 1200, UP_MAX = 60, DOWN_MAX = 1200 };

typedef struct { double at; size_t len; uint8_t data[PACKET_MAX]; } packet;
typedef struct { packet *p; int head, count; } fifo;

typedef struct {
    int players;
    double bad_rate, bad_for, rate_after;   /* packets a second, seconds from the 5th on, packets a second */
    double loss, delay;                     /* of every packet; ms from each other console to the relay */
} slow_case;

typedef struct {
    int id;
    kn_session s;
    uint8_t save[KN_SAVE_MAX];
    toy_state live, snap[KN_RB_MAX_SLOTS];
    double next_tick, delay;
} console;

static console C[KN_SLOTS];
static kn_host H;
static uint8_t host_save[KN_SAVE_MAX];
static fifo up[KN_SLOTS], down[KN_SLOTS];   /* on the wire */
static fifo radio_up, radio_down;           /* waiting for the radio of console 1 */
static const slow_case *K;
static double T, started_at;
static uint64_t R;

static double unit(void) { return (double)(rnd(&R) >> 11) / 9007199254740992.0; }

static void put(fifo *f, int limit, double at, const uint8_t *d, size_t n)
{
    if (!f->p) f->p = malloc(QUEUE * sizeof *f->p);
    CHECK(f->p && n <= PACKET_MAX);
    if (f->count >= limit) return;
    packet *p = &f->p[(f->head + f->count++) % QUEUE];
    p->at = at;
    p->len = n;
    memcpy(p->data, d, n);
}

static packet *due(fifo *f) { return f->count && f->p[f->head].at <= T ? &f->p[f->head] : NULL; }
static void drop(fifo *f) { f->head = (f->head + 1) % QUEUE; f->count--; }
static int lost(void) { return started_at > 0 && unit() < K->loss; }

static void from_console(void *u, const uint8_t *d, size_t n)
{
    console *c = u;
    if (lost()) return;
    if (c->id == 1) put(&radio_up, UP_MAX, T, d, n);
    else put(&up[c->id], QUEUE, T + c->delay, d, n);
}

static void from_host(void *u, uint64_t addr, const uint8_t *d, size_t n)
{
    int i = (int)addr - 1;
    (void)u;
    if (lost()) return;
    if (i == 1) put(&radio_down, DOWN_MAX, T, d, n);
    else put(&down[i], QUEUE, T + C[i].delay, d, n);
}

static void g_save(void *u, int s) { console *c = u; c->snap[s] = c->live; }
static void g_load(void *u, int s) { console *c = u; c->live = c->snap[s]; }
static void g_advance(void *u, const uint16_t in[4], uint8_t cpu, int replay) { (void)replay; toy_advance(&((console *)u)->live, in, cpu); }
static uint64_t g_sum(void *u, int s) { return toy_hash(&((console *)u)->snap[s]); }

static int g_start(void *u, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    (void)slot; (void)mask;
    toy_init(&((console *)u)->live, save, len, seed);
    return 0;
}

static double rate_now(void)
{
    double t = started_at > 0 ? (T - started_at) / 1000 : 0;
    return t < 5 || K->bad_rate == 0 ? 1000 : t < 5 + K->bad_for ? K->bad_rate : K->rate_after;
}

/* Plays for so many seconds; fps[] gets the slowest console's frames in each of them. */
static void play(const slow_case *k, int seconds, int *fps)
{
    static const uint8_t save[3000];
    double radio_free = 0, next_second = 0;
    uint32_t before[KN_SLOTS] = { 0 };
    int turn = 0, second = 0;
    K = k; T = 0; started_at = 0; R = 1;
    for (int i = 0; i < KN_SLOTS; i++) up[i].count = down[i].count = 0;
    radio_up.count = radio_down.count = 0;
    kn_host_config hc = { .send = from_host, .save_buf = host_save, .seed = 5 };
    CHECK(kn_host_init(&H, &hc) == 0);
    for (int i = 0; i < k->players; i++) {
        console *c = &C[i];
        c->id = i;
        c->delay = i == 1 ? 1 : k->delay;
        c->next_tick = 300 * i;
        kn_session_config sc = { .game = { g_save, g_load, g_advance, g_sum, c }, .start = g_start };
        kn_client_config cc = { .tag = "P", .save_buf = c->save, .send = from_console, .send_user = c };
        CHECK(kn_session_init(&c->s, &sc, &cc) == 0);
    }
    while (second < seconds) {
        uint32_t now = 1000 + (uint32_t)T;
        for (int i = 0; i < k->players; i++)
            for (packet *p; (p = due(&up[i])); drop(&up[i])) kn_host_recv(&H, (uint64_t)i + 1, p->data, p->len, now);
        kn_host_update(&H, now);
        while (radio_free <= T && (radio_up.count || radio_down.count)) {   /* serves both ways in turn */
            int upward = radio_up.count && (!radio_down.count || turn);
            fifo *f = upward ? &radio_up : &radio_down;
            turn = !upward;
            put(upward ? &up[1] : &down[1], QUEUE, T + C[1].delay, f->p[f->head].data, f->p[f->head].len);
            drop(f);
            radio_free = (radio_free > T - 1 ? radio_free : T) + 1000 / rate_now();
        }
        int playing = 0;
        for (int i = 0; i < k->players; i++) {
            console *c = &C[i];
            uint16_t keys = (uint16_t)(toy_mix(c->s.rb.frame / 20 * 4 + (uint32_t)i) & KN_KEYS_VALID);
            if (T >= c->next_tick) {
                if (c->s.client.state == KN_IDLE) CHECK(kn_client_join(&c->s.client, 100u + (uint32_t)i, now) == 0);
                for (packet *p; (p = due(&down[i])); drop(&down[i])) kn_session_recv(&c->s, p->data, p->len, now);
                if (i == 0 && T > 2500 && kn_client_can_start(&c->s.client)) kn_client_start(&c->s.client, save, sizeof save, now);
                kn_session_frame(&c->s, now, &keys);
                CHECK(c->s.client.state <= KN_PLAYING, "console %d: %s", i, kn_client_error_text(&c->s.client));
                CHECK(!c->s.client.desync && !c->s.client.dropped_mask);
                c->next_tick += FRAME_MS * (1 + (c->s.client.state == KN_PLAYING ? kn_rb_pace_ppm(&c->s.rb) * 1e-6 : 0));
            }
            playing += c->s.client.state == KN_PLAYING;
        }
        CHECK(started_at > 0 || T < 20000, "the game did not start");
        if (started_at == 0 && playing == k->players) next_second = started_at = T;
        if (started_at > 0 && T - next_second >= 1000) {
            fps[second] = 99;
            for (int i = 0; i < k->players; i++) {
                int ran = (int)(C[i].s.rb.frame - before[i]);
                before[i] = C[i].s.rb.frame;
                if (ran < fps[second]) fps[second] = ran;
            }
            next_second += 1000;
            second++;
            for (int i = 0; i < k->players; i++) {
                kn_link_info at = kn_session_link(&C[i].s);
                CHECK(at.waits_for >= 0 && at.waits_for != C[i].s.client.slot && at.behind <= 12);
                CHECK(at.unconfirmed_by >= 0 && at.unconfirmed <= KN_MAX_KEYS && at.send_every >= 1);
                /* The game stands still because of console 1, and only console 1 waits for somebody else. */
                if (i != 1 && at.behind >= 12) CHECK(at.waits_for == C[1].s.client.slot, "console %d waits for slot %d", i, at.waits_for);
            }
        }
        T += 0.5;
    }
}

static int mean(const int *fps, int from, int to)
{
    int sum = 0;
    for (int i = from; i < to; i++) sum += fps[i];
    return sum / (to - from);
}

int main(void)
{
    static int fps[120];
    /* Good links, also with loss: nothing is ever left out. */
    for (int players = 2; players <= 4; players++) {
        for (int loss = 0; loss <= 5; loss += 5) {
            slow_case k = { players, 0, 0, 0, loss / 100.0, 50 };
            play(&k, 30, fps);
            CHECK(mean(fps, 1, 30) >= 58, "%d players, %d %% loss: %d fps", players, loss, mean(fps, 1, 30));
            for (int i = 0; i < players; i++) CHECK(C[i].s.left_out == 0, "%u INPUTs left out on a good link", (unsigned)C[i].s.left_out);
        }
    }
    /* A radio that was too slow for a while. Afterwards it carries a little more than the game needs. */
    static const slow_case heal[] = {
        { 2, 60, 20, 140, 0, 70 },
        { 2, 90, 20, 140, 0, 70 },
        { 2, 60, 20, 500, 0.02, 70 },
        { 3, 90, 20, 220, 0, 70 },
        { 4, 120, 20, 300, 0, 50 },
    };
    for (size_t i = 0; i < sizeof heal / sizeof *heal; i++) {
        const slow_case *k = &heal[i];
        play(k, 60, fps);
        int well = 25;      /* the second in which it runs well again, for good */
        for (int s = 25; s < 60; s++)
            if (fps[s] < 55) well = s + 1;
        printf("slow link: %d players, %3.0f packets/s for 20 s: %2d fps meanwhile, well again after %d s\n",
               k->players, k->bad_rate, mean(fps, 6, 25), well - 25);
        CHECK(well - 25 <= HEALED_AFTER_S, "%d s", well - 25);
    }
    printf("slow link: ok\n");
    return 0;
}

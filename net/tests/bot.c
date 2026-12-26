/* Headless client: the real sockets and netcode with the toy game.
 *
 *   bot <ip> <port> <tag> [options]
 *     --players N    leader starts once N players are present (default 2)
 *     --frames N     frames to play (default 3600)
 *     --delay MS     extra one-way delay, player to player: half is added to
 *                    what this bot sends, half to what it receives. Give every
 *                    bot the same value to get MS between any two of them.
 *     --jitter MS    +- variation of that delay
 *     --loss P       percent lost, player to player (split the same way)
 *     --link NAME    this bot's connection to the server, from link.h, instead
 *                    of the three above
 *     --rollback N   rollback limit (default 12)
 *     --every K      save every K-th guessed frame (default 3)
 *     --save N       bytes of save data the leader uploads (default 5000)
 *     --quit-at F    leave with BYE at frame F
 *     --die-at F     vanish without a word at frame F
 *     --corrupt-at F change our own state at frame F, to provoke a DESYNC
 *     --rom N --build N   fill byte of the hashes, to test refusals (default 1)
 *     --wait SEC     give up if the game has not started by then (default 30)
 *
 * The last line starts with RESULT. All bots that finish a game print the same
 * hash. Exit: 0 finished, 1 usage or socket, 2 refused, 3 timeout, 4 failed,
 * desync or server closed. */
#include "../session.h"
#include "../udp.h"
#include "toy.h"
#include "link.h"

#include <time.h>
#include <unistd.h>

enum { QUEUE = 1024 };
typedef struct { int used; double at; size_t len; uint8_t data[KN_MAX_DATAGRAM]; } delayed;

static delayed outq[QUEUE], inq[QUEUE];
static kn_udp udp;
static kn_transport net;
static uint64_t R;
static double delay_ms, jitter_ms, loss;
static const link_profile *profile;
static link_state link_now;
static double pace_sum;
static uint32_t pace_ticks, pace_swings;
static int swinging;
static toy_state live, snaps[KN_RB_MAX_SLOTS];
static kn_session S;
static uint8_t save_buf[KN_SAVE_MAX], my_save[KN_SAVE_MAX];
static int desync;
static uint32_t corrupt_at = UINT32_MAX;

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static uint32_t to_ms(double us) { return (uint32_t)(uint64_t)(us / 1000); }
static double unit(void) { return link_unit(&R); }

static void enqueue(delayed *q, const uint8_t *data, size_t len)
{
    double at = now_us();
    if (profile) {
        at = link_arrival(&link_now, profile, q == outq ? LINK_UP : LINK_DOWN, at, &R);
        if (at < 0) return;
    } else {
        if (unit() < 1 - sqrt(1 - loss)) return;
        double ms = delay_ms / 2 + (unit() - 0.5) * jitter_ms;
        if (ms > 0) at += ms * 1000;
    }
    for (int i = 0; i < QUEUE; i++) {
        if (q[i].used) continue;
        q[i].used = 1;
        q[i].at = at;
        q[i].len = len;
        memcpy(q[i].data, data, len);
        return;
    }
}

static void on_send(void *u, const uint8_t *d, size_t n)
{
    (void)u;
    if (!profile && delay_ms <= 0 && jitter_ms <= 0 && loss <= 0) net.send(net.self, d, n);
    else enqueue(outq, d, n);
}

static void pump(int force)
{
    uint8_t buf[KN_MAX_DATAGRAM + 1];   /* one extra byte, so oversize shows */
    size_t n;
    while ((n = net.recv(net.self, buf, sizeof buf)) > 0)
        if (n <= KN_MAX_DATAGRAM) enqueue(inq, buf, n);
    double t = now_us();
    for (int i = 0; i < QUEUE; i++) {
        if (outq[i].used && (force || outq[i].at <= t)) {
            outq[i].used = 0;
            net.send(net.self, outq[i].data, outq[i].len);
        }
        if (inq[i].used && inq[i].at <= t) {
            inq[i].used = 0;
            kn_session_recv(&S, inq[i].data, inq[i].len, to_ms(t));
        }
    }
}

static void nap_us(double us)
{
    struct timespec ts = { 0, (long)((us < 1000 ? us : 1000) * 1000) };
    nanosleep(&ts, NULL);
}

static void g_save(void *u, int s) { (void)u; snaps[s] = live; }
static void g_load(void *u, int s) { (void)u; live = snaps[s]; }
static uint64_t g_sum(void *u, int s) { (void)u; return toy_hash(&snaps[s]); }
static void g_advance(void *u, const uint16_t in[4], uint8_t cpu, int r)
{
    (void)u; (void)r;
    toy_advance(&live, in, cpu);
    if (live.frame == corrupt_at) live.h ^= 1;
}
static int g_start(void *u, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    (void)u;
    toy_init(&live, save, len, seed);
    printf("start: player %d, players 0x%X, seed %08x, save %u bytes crc %08x\n",
           slot + 1, (unsigned)mask, seed, len, kn_crc32(save, len));
    return 0;
}
static void on_trace(void *u, const kn_trace *ev)
{
    (void)u;
    if (ev->type == KN_TR_DESYNC) {
        desync = 1;
        printf("DESYNC reported at frame %u (we are at %u)\n", ev->frame, ev->local_frame);
    } else if (ev->type == KN_TR_CPU_SWITCH) {
        printf("player %d is CPU from frame %u (we are at %u)\n", ev->slot + 1, ev->frame, ev->local_frame);
    }
}

static int usage(void)
{
    fprintf(stderr, "usage: bot <ip> <port> <tag> [--players N] [--frames N] [--loss P] [--delay MS] [--jitter MS] [--link NAME]\n"
                    "           [--rollback N] [--every K] [--save N] [--quit-at F] [--die-at F] [--corrupt-at F]\n"
                    "           [--rom N] [--build N] [--wait SEC]\n");
    return 1;
}

int main(int argc, char **argv)
{
    int players = 2, rom = 1, build = 1, limit = 0, every = 0;
    uint32_t frames = 3600, save_len = 5000, quit_at = UINT32_MAX, die_at = UINT32_MAX;
    double wait_s = 30;
    if (argc < 4) return usage();
    for (int i = 4; i < argc; i += 2) {
        char *end;
        if (i + 1 >= argc) return usage();
        const char *o = argv[i];
        if (!strcmp(o, "--link")) {
            if (!(profile = link_find(argv[i + 1]))) return usage();
            continue;
        }
        double v = strtod(argv[i + 1], &end);
        if (*end || !(v >= 0 && v < 4e9)) return usage();
        if (!strcmp(o, "--players")) players = (int)v;
        else if (!strcmp(o, "--frames")) frames = (uint32_t)v;
        else if (!strcmp(o, "--loss")) loss = v / 100;
        else if (!strcmp(o, "--delay")) delay_ms = v;
        else if (!strcmp(o, "--jitter")) jitter_ms = v;
        else if (!strcmp(o, "--rollback")) limit = (int)v;
        else if (!strcmp(o, "--every")) every = (int)v;
        else if (!strcmp(o, "--save")) save_len = (uint32_t)v;
        else if (!strcmp(o, "--quit-at")) quit_at = (uint32_t)v;
        else if (!strcmp(o, "--die-at")) die_at = (uint32_t)v;
        else if (!strcmp(o, "--corrupt-at")) corrupt_at = (uint32_t)v;
        else if (!strcmp(o, "--rom")) rom = (int)v;
        else if (!strcmp(o, "--build")) build = (int)v;
        else if (!strcmp(o, "--wait")) wait_s = v;
        else return usage();
    }
    if (loss > 1 || save_len < 1 || save_len > KN_SAVE_MAX || limit > KN_RB_MAX_ROLLBACK || every > KN_RB_MAX_INTERVAL || strlen(argv[3]) > KN_TAG_MAX)
        return usage();
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (kn_udp_open(&udp, argv[1], (uint16_t)strtoul(argv[2], NULL, 10)) != 0) {
        fprintf(stderr, "bad address or no socket\n");
        return 1;
    }
    net = kn_udp_transport(&udp);

    R = (uint64_t)now_us() ^ (uint64_t)getpid() << 40;
    kn_session_config sc;
    kn_client_config cc;
    memset(&sc, 0, sizeof sc);
    memset(&cc, 0, sizeof cc);
    sc.game = (kn_rb_callbacks){ g_save, g_load, g_advance, g_sum, NULL };
    sc.start = g_start;
    sc.max_rollback = (uint8_t)limit;
    sc.save_interval = (uint8_t)every;
    sc.trace = on_trace;
    memset(cc.rom_sha1, rom, sizeof cc.rom_sha1);
    memset(cc.build_hash, build, sizeof cc.build_hash);
    snprintf(cc.tag, sizeof cc.tag, "%s", argv[3]);
    cc.save_buf = save_buf;
    cc.send = on_send;
    if (kn_session_init(&S, &sc, &cc) != 0) {
        fprintf(stderr, "invalid nametag\n");
        return 1;
    }
    for (uint32_t i = 0; i < save_len; i++) my_save[i] = (uint8_t)rnd(&R);

    kn_client *cl = &S.client;
    double begin = now_us(), next = begin, started = 0, finished = 0;
    uint16_t held = 0;
    uint8_t shown = 0;
    int code = 0;
    kn_client_join(cl, (uint32_t)rnd(&R), to_ms(begin));
    for (;;) {
        pump(0);
        double t = now_us();
        if (t < next) {
            nap_us(next - t);
            continue;
        }
        if (t - next > 250000) next = t;    /* the machine was busy: do not race to catch up */

        uint32_t ms = to_ms(t), f = S.rb.frame;
        kn_state st = kn_client_state(cl);
        if (st > KN_PLAYING) {
            printf("stopped: %s\n", kn_client_error_text(cl));
            code = st == KN_REFUSED ? 2 : st == KN_TIMED_OUT ? 3 : 4;
            break;
        }
        if (st != KN_PLAYING && t - begin > wait_s * 1e6) {
            printf("stopped: the game did not start in time\n");
            kn_client_leave(cl, KN_BYE_LEFT, ms);
            code = 3;
            break;
        }
        int n = 0;
        for (int m = kn_client_present(cl); m; m &= m - 1) n++;
        if (kn_client_present(cl) != shown) {
            shown = kn_client_present(cl);
            printf("lobby: I am player %d, leader %d:", kn_client_slot(cl) + 1, kn_client_leader(cl) + 1);
            for (int i = 0; i < KN_SLOTS; i++)
                if (shown >> i & 1) printf(" %d=%s", i + 1, kn_client_tag(cl, i));
            printf("\n");
        }
        if (kn_client_can_start(cl) && n >= players) kn_client_start(cl, my_save, save_len, ms);
        if (st == KN_PLAYING) {
            if (started == 0) started = t;
            if (f >= die_at) { printf("vanishing at frame %u\n", f); code = -1; break; }
            if (f >= quit_at) { printf("leaving at frame %u\n", f); kn_client_leave(cl, KN_BYE_LEFT, ms); code = -1; break; }
        }
        if (rnd_below(&R, 10) == 0) held ^= (uint16_t)(1u << rnd_below(&R, 10));
        kn_session_frame(&S, ms, st == KN_PLAYING && f >= frames ? NULL : &held);

        if (st == KN_PLAYING && S.rb.frame >= frames) {
            if (finished == 0) finished = t;
            int done = kn_rb_confirmed_frame(&S.rb) >= frames;
            for (int i = 0; i < KN_SLOTS; i++)      /* the others have all our inputs too */
                if (i != cl->slot && (S.rb.live_mask >> i & 1) && S.rb.peer_ack[i] < frames) done = 0;
            if (done) { kn_client_leave(cl, KN_BYE_LEFT, ms); break; }
        }
        int32_t ppm = kn_rb_pace_ppm(&S.rb);
        ppm = ppm < -1700 ? -1700 : ppm > 20000 ? 20000 : ppm;     /* as in ctr/source/pacing.h */
        if (st == KN_PLAYING) {
            pace_ticks++;
            pace_sum += abs(ppm);
            if (abs(ppm) > 3000 && !swinging) swinging = 1, pace_swings++;
            if (abs(ppm) < 1000) swinging = 0;
        }
        next += 1e6 / 59.7275 * (1 + ppm / 1e6);
    }
    while (!kn_client_flushed(cl)) {    /* the rest of the BYEs */
        kn_client_update(cl, to_ms(now_us()));
        pump(0);
        nap_us(1000);
    }
    if (S.rb.frame < die_at) pump(1);
    net.close(net.self);

    const kn_rb_stats *r = &S.rb.stats;
    const kn_client_stats *c = kn_client_get_stats(cl);
    if (started > 0) {
        printf("rollbacks %u, average depth %.2f, max %u, replayed %u, stalls %u, %.2f fps, RTT %d ms\n",
               r->rollbacks, r->rollbacks ? (double)r->replayed_frames / r->rollbacks : 0.0, r->max_depth,
               r->replayed_frames, r->stalls,
               finished > 0 ? frames / ((finished - started) / 1e6) : 0.0, kn_client_rtt_ms(cl));
        printf("rollbacks per minute %.0f, mean correction %.3f%%, swings %u\n",
               r->rollbacks * 3583.65 / (S.rb.frame ? S.rb.frame : 1), pace_sum / (pace_ticks ? pace_ticks : 1) / 1e4, pace_swings);
        printf("packets in %u, out %u, rejected %u, late %u, lost about %u, unusable inputs %u\n",
               c->packets_in, c->packets_out, c->rejected, c->input_late, c->input_lost, S.bad_inputs);
    }
    if (code == 0 && desync) code = 4;
    if (code == 0) printf("RESULT ok tag=%s player=%d frames=%u hash=%016llx\n", argv[3], cl->slot + 1, frames, (unsigned long long)toy_hash(&live));
    else if (code < 0) { printf("RESULT left tag=%s frames=%u\n", argv[3], S.rb.frame); code = 0; }
    else printf("RESULT failed tag=%s code=%d\n", argv[3], code);
    return code;
}

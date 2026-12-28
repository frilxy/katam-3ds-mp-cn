/* Client state machine against the relay of host.c, plus seeded fuzzing. */
#include "../session.h"
#include "../host.h"
#include "toy.h"

/* ---- a tiny network: random loss, delay up to max_delay ms, 1 ms steps ---- */

enum { QUEUE = 8192, PEERS = 6 };
typedef struct { int used; uint32_t at; int to; uint64_t from; size_t len; uint8_t data[KN_MAX_DATAGRAM]; } packet;
static packet Q[QUEUE];
static int q_top;               /* no packet at or above this index */
static uint64_t R;
static uint32_t now, loss_pct, min_delay, max_delay;    /* max_delay comes on top */

typedef struct {
    kn_session s;
    uint8_t save_buf[KN_SAVE_MAX], got[KN_SAVE_MAX];
    uint32_t got_len, seed;
    uint8_t mask;
    int starts, refuse_start, cut, mute;
    toy_state live, snap[KN_RB_MAX_SLOTS];
} peer;
static peer P[PEERS];
static kn_host Rl;
static uint8_t relay_save[KN_SAVE_MAX];
static uint32_t way[PEERS];     /* extra delay between this peer and the relay, each way */

static void post(int to, uint64_t from, const uint8_t *data, size_t len)
{
    if (rnd_below(&R, 100) < loss_pct) return;
    for (int i = 0; i < QUEUE; i++) {
        if (Q[i].used) continue;
        if (i >= q_top) q_top = i + 1;
        Q[i].used = 1;
        Q[i].at = now + 1 + min_delay + way[to < 0 ? from - 1 : (uint64_t)to] + (max_delay ? rnd_below(&R, max_delay) : 0);
        Q[i].to = to;
        Q[i].from = from;
        Q[i].len = len;
        memcpy(Q[i].data, data, len);
        return;
    }
    CHECK(0, "queue full");
}

static void peer_send(void *u, const uint8_t *d, size_t n) { peer *p = u; if (!p->cut && !p->mute) post(-1, (uint64_t)(p - P) + 1, d, n); }
static void relay_send(void *u, uint64_t addr, const uint8_t *d, size_t n) { (void)u; post((int)addr - 1, 0, d, n); }
static void g_save(void *u, int s) { peer *p = u; p->snap[s] = p->live; }
static void g_load(void *u, int s) { peer *p = u; p->live = p->snap[s]; }
static uint64_t g_sum(void *u, int s) { peer *p = u; return toy_hash(&p->snap[s]); }
static void g_adv(void *u, const uint16_t in[4], uint8_t cpu, int r) { peer *p = u; (void)r; toy_advance(&p->live, in, cpu); }
static int g_start(void *u, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    peer *p = u;
    (void)slot;
    memcpy(p->got, save, len);
    p->got_len = len;
    p->seed = seed;
    p->mask = mask;
    p->starts++;
    toy_init(&p->live, save, len, seed);
    return p->refuse_start;
}

static void make(int i, const char *tag, uint8_t rom, uint8_t build)
{
    peer *p = &P[i];
    memset(p, 0, sizeof *p);
    kn_session_config sc;
    kn_client_config cc;
    memset(&sc, 0, sizeof sc);
    memset(&cc, 0, sizeof cc);
    sc.game.save = g_save; sc.game.load = g_load; sc.game.advance = g_adv; sc.game.checksum = g_sum;
    sc.game.user = p;
    sc.start = g_start;
    memset(cc.rom_sha1, rom, 20);
    memset(cc.build_hash, build, 16);
    snprintf(cc.tag, sizeof cc.tag, "%s", tag);
    cc.save_buf = p->save_buf;
    cc.send = peer_send;
    cc.send_user = p;
    CHECK(kn_session_init(&p->s, &sc, &cc) == 0);
}

static void join(int i) { CHECK(kn_client_join(&P[i].s.client, (uint32_t)rnd(&R), now) == 0); }
static kn_state st(int i) { return kn_client_state(&P[i].s.client); }

static void run(uint32_t ms)
{
    for (uint32_t end = now + ms; now != end; now++) {
        for (int i = 0; i < q_top; i++) {
            if (!Q[i].used || (int32_t)(now - Q[i].at) < 0) continue;
            Q[i].used = 0;
            if (Q[i].to < 0) kn_host_recv(&Rl, Q[i].from, Q[i].data, Q[i].len, now);
            else if (Q[i].to < PEERS && !P[Q[i].to].cut) kn_session_recv(&P[Q[i].to].s, Q[i].data, Q[i].len, now);
        }
        while (q_top && !Q[q_top - 1].used) q_top--;
        if (now % 5 == 0) kn_host_update(&Rl, now);
        if (now % 16 == 0)
            for (int i = 0; i < PEERS; i++) {
                uint16_t k = (uint16_t)(rnd(&R) & 0x3FF);
                if (P[i].s.cfg.start) kn_session_frame(&P[i].s, now, &k);
            }
    }
}

static void reset(uint64_t seed, uint32_t loss, uint32_t delay)
{
    R = seed;
    for (int i = 0; i < QUEUE; i++) Q[i].used = 0;
    q_top = 0;
    memset(P, 0, sizeof P);
    memset(way, 0, sizeof way);
    loss_pct = loss;
    min_delay = 0;
    max_delay = delay;
    now = 0xFFFFF000u;          /* the clock wraps 4 s into every test */
    kn_host_config hc = { .send = relay_send, .save_buf = relay_save, .seed = seed };
    CHECK(kn_host_init(&Rl, &hc) == 0);
}

static void lobby_tests(void)
{
    reset(1, 0, 20);
    make(0, "Ann", 1, 1); make(1, "Bob", 1, 1); make(2, "Rom", 2, 1); make(3, "Bld", 1, 2);
    join(0); run(300); join(1); run(300); join(2); join(3); run(600);
    CHECK(st(0) == KN_LOBBY_JOINED && st(1) == KN_LOBBY_JOINED);
    CHECK(st(2) == KN_REFUSED && P[2].s.client.refuse_reason == KN_REFUSE_ROM);
    CHECK(st(3) == KN_REFUSED && P[3].s.client.refuse_reason == KN_REFUSE_BUILD);
    CHECK(strlen(kn_client_error_text(&P[2].s.client)) > 0);
    CHECK(kn_client_slot(&P[1].s.client) == 1 && kn_client_leader(&P[1].s.client) == 0);
    CHECK(kn_client_present(&P[0].s.client) == 3 && !strcmp(kn_client_tag(&P[0].s.client, 1), "Bob"));
    CHECK(kn_client_tag(&P[0].s.client, 2)[0] == 0 && kn_client_tag(&P[0].s.client, 9)[0] == 0);
    CHECK(kn_client_rtt_ms(&P[0].s.client) >= 1 && kn_client_rtt_ms(&P[0].s.client) <= 60);
    CHECK(kn_client_can_start(&P[0].s.client) && !kn_client_can_start(&P[1].s.client));
    uint8_t b = 0;
    CHECK(kn_client_start(&P[1].s.client, &b, 1, now) == -1);
    CHECK(kn_client_start(&P[0].s.client, &b, 0, now) == -1);

    make(2, "Cat", 1, 1); make(3, "Dan", 1, 1); make(4, "Eve", 1, 1);
    join(2); join(3); run(300); join(4); run(300);
    CHECK(st(2) == KN_LOBBY_JOINED && st(3) == KN_LOBBY_JOINED);
    CHECK(st(4) == KN_REFUSED && P[4].s.client.refuse_reason == KN_REFUSE_FULL);

    /* The leader leaves: the next slot leads, and the free slot is reused. */
    kn_client_leave(&P[0].s.client, KN_BYE_LEFT, now);
    CHECK(st(0) == KN_LEFT);
    run(300);
    CHECK(kn_client_leader(&P[1].s.client) == 1 && kn_client_can_start(&P[1].s.client));
    join(0); run(300);
    CHECK(st(0) == KN_LOBBY_JOINED && kn_client_slot(&P[0].s.client) == 0);

    /* A client whose network dies is told so after 5 s; the others stay. */
    P[1].cut = 1; run(5400);
    CHECK(st(1) == KN_TIMED_OUT && st(0) == KN_LOBBY_JOINED && kn_client_present(&P[0].s.client) == 13);

    /* Start, then a latecomer is refused. */
    CHECK(kn_client_start(&P[0].s.client, &b, 1, now) == 0);
    run(800);
    CHECK(st(0) == KN_PLAYING && st(2) == KN_PLAYING && st(3) == KN_PLAYING && P[0].mask == 13);
    P[1].cut = 0; join(1); run(300);
    CHECK(st(1) == KN_REFUSED && P[1].s.client.refuse_reason == KN_REFUSE_STARTED);

    /* Nobody answers. */
    make(5, "Zed", 1, 1); P[5].cut = 1; join(5); run(4900);
    CHECK(st(5) == KN_JOINING);
    run(300);
    CHECK(st(5) == KN_TIMED_OUT);

    /* Invalid nametags never reach the network. */
    kn_client_config cc = P[0].s.client.cfg;
    kn_client c;
    snprintf(cc.tag, sizeof cc.tag, " bad");
    CHECK(kn_client_init(&c, &cc) == -1);
}

/* A console without Wi-Fi for some seconds. */
static void silence_tests(void)
{
    static const uint32_t limit[] = { 5000, 12000 };
    uint8_t b = 0;
    for (int game = 0; game < 2; game++) {
        reset(4, 0, 0);
        make(0, "Ann", 1, 1); make(1, "Bob", 1, 1);
        join(0); run(100); join(1); run(2000);
        kn_client *c = &P[1].s.client;
        CHECK(kn_client_silent_ms(c, now) < 600);
        if (game) {
            CHECK(kn_client_start(&P[0].s.client, &b, 1, now) == 0);
            run(1000);
            CHECK(st(0) == KN_PLAYING && st(1) == KN_PLAYING);
        }
        P[1].cut = 1;
        run(1000);
        uint32_t sent = c->stats.packets_out;
        run(3000);                  /* a router may give us a new port, so the server has to hear us soon */
        CHECK(c->stats.packets_out - sent >= 11, "%u packets", c->stats.packets_out - sent);
        CHECK(kn_client_silent_ms(c, now) >= 3900 && kn_client_silent_ms(c, now) <= 4300, "%u ms", kn_client_silent_ms(c, now));
        P[1].cut = 0; run(1500);
        CHECK(st(1) == (game ? KN_PLAYING : KN_LOBBY_JOINED) && kn_client_silent_ms(c, now) < 600);
        P[1].cut = 1; run(limit[game] - 100 - (now - c->last_rx));
        CHECK(st(1) == (game ? KN_PLAYING : KN_LOBBY_JOINED), "state %d", st(1));
        run(200);
        CHECK(st(1) == KN_TIMED_OUT && kn_client_silent_ms(c, now) == 0);
    }
}

/* Leaving before the server's answer: nobody waits for a timeout. */
static void cancel_tests(void)
{
    reset(3, 0, 0);
    make(0, "Ann", 1, 1); make(1, "Bob", 1, 1);
    join(0); run(100);
    min_delay = 100;
    max_delay = 60;
    for (int i = 0; i < 200; i++) {
        make(1, "Bob", 1, i % 4 == 3 ? 2 : 1);          /* every fourth is refused */
        join(1); run(rnd_below(&R, 350));
        kn_client_leave(&P[1].s.client, KN_BYE_LEFT, now);
        CHECK(st(1) == KN_LEFT);
        run(620);
        CHECK(kn_client_flushed(&P[1].s.client) && st(1) == KN_LEFT);
        run(200);
        CHECK(kn_client_present(&P[0].s.client) == 1);
    }
    make(1, "Bob", 1, 1); P[1].cut = 1;                 /* no server: give up soon */
    join(1); run(50);
    uint32_t sent = P[1].s.client.stats.packets_out;
    kn_client_leave(&P[1].s.client, KN_BYE_LEFT, now);
    CHECK(!kn_client_flushed(&P[1].s.client));
    run(580);
    CHECK(!kn_client_flushed(&P[1].s.client));
    run(60);
    CHECK(kn_client_flushed(&P[1].s.client) && P[1].s.client.stats.packets_out == sent);
}

static void direct(peer *p, kn_msg *m)
{
    uint8_t buf[KN_MAX_DATAGRAM];
    size_t n = kn_encode(m, buf, sizeof buf);
    CHECK(n);
    kn_session_recv(&p->s, buf, n, now);
}

/* Everybody sees everybody's latency, and about the same number for the same player. */
static void ping_tests(int players)
{
    static const uint32_t ways[] = { 5, 70, 20, 140 };
    reset(5, 0, 0);
    for (int i = 0; i < players; i++) {
        make(i, "Pat", 1, 1);
        way[i] = ways[i];
        join(i);
        run(600);
    }
    kn_client *c = &P[0].s.client;
    CHECK(kn_client_ping_ms(c, -1) == -1 && kn_client_ping_ms(c, 4) == -1);
    uint8_t b = 0;
    for (int game = 0; game < 2; game++) {
        run(3000);
        for (int i = 0; i < players; i++) {
            c = &P[i].s.client;
            CHECK(st(i) == (game ? KN_PLAYING : KN_LOBBY_JOINED));
            CHECK(kn_client_ping_ms(c, i) == kn_client_rtt_ms(c));
            for (int k = 0; k < KN_SLOTS; k++) {
                int ms = kn_client_ping_ms(c, k), real = k < players ? (int)(2 * ways[k] + 2) : -1;
                CHECK(k < players ? ms >= real && ms <= real + 6 : ms == -1, "player %d sees %d ms for player %d, not %d", i, ms, k, real);
            }
        }
        if (!game) CHECK(kn_client_start(&P[0].s.client, &b, 1, now) == 0);
    }
    /* Who leaves has no latency any more. */
    kn_client_leave(&P[1].s.client, KN_BYE_LEFT, now);
    run(400);
    CHECK(kn_client_ping_ms(&P[0].s.client, 1) == -1 && kn_client_ping_ms(&P[0].s.client, 0) >= 0);
    CHECK(kn_client_gone(&P[0].s.client, 1) == KN_GONE_LEFT);
}

/* The host's own client is 0, whatever its packets take. */
static void own_ping_test(void)
{
    reset(6, 0, 0);
    Rl.cfg.own_addr = 1;
    make(0, "Ann", 1, 1); make(1, "Bob", 1, 1);
    way[0] = 16; way[1] = 10;
    join(0); run(200); join(1); run(2500);
    CHECK(kn_client_ping_ms(&P[1].s.client, 0) == 0, "%d", kn_client_ping_ms(&P[1].s.client, 0));
    CHECK(kn_client_ping_ms(&P[0].s.client, 1) >= 22 && kn_client_ping_ms(&P[0].s.client, 1) <= 28);
}

/* Left while joining. A HELLO that arrived after the BYE gets a second slot with
 * another token, and that one is given back too. */
static void overtaken_test(void)
{
    reset(4, 0, 0);
    make(0, "Ann", 1, 1);
    P[0].cut = 1;
    kn_client *c = &P[0].s.client;
    CHECK(kn_client_join(c, 77, now) == 0);
    run(600);                           /* a few HELLOs */
    kn_client_leave(c, KN_BYE_LEFT, now);
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.type = KN_WELCOME; m.slot = KN_SLOT_NONE; m.token = 5;
    m.u.welcome.nonce = 77; m.u.welcome.slot = 1; m.u.welcome.max_players = 4;
    uint32_t sent = c->stats.packets_out;
    direct(&P[0], &m);
    CHECK(c->stats.packets_out == sent + 1 && c->token == 5 && c->slot == 1);
    m.token = 6; m.u.welcome.slot = 2;
    direct(&P[0], &m);
    CHECK(c->stats.packets_out == sent + 2 && c->token == 6 && c->slot == 2 && st(0) == KN_LEFT);
}

/* Hand-made packets: stale, forged and odd ones. */
static void packet_tests(void)
{
    reset(2, 0, 0);
    make(0, "Ann", 1, 1);
    P[0].cut = 1;
    CHECK(kn_client_join(&P[0].s.client, 77, now) == 0);
    kn_client *c = &P[0].s.client;
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.type = KN_WELCOME; m.slot = KN_SLOT_NONE; m.token = 5;
    m.u.welcome.nonce = 78; m.u.welcome.slot = 1; m.u.welcome.max_players = 4;
    direct(&P[0], &m);
    CHECK(st(0) == KN_JOINING);         /* someone else's nonce */
    m.u.welcome.nonce = 77;
    direct(&P[0], &m);
    CHECK(st(0) == KN_LOBBY_JOINED && c->token == 5 && c->slot == 1);
    m.token = 6; m.u.welcome.slot = 2;
    direct(&P[0], &m);
    CHECK(c->token == 5 && c->slot == 1);

    memset(&m, 0, sizeof m);
    m.type = KN_LOBBY; m.slot = KN_SLOT_NONE; m.token = 5;
    m.u.lobby.seq = 10; m.u.lobby.present_mask = 2; m.u.lobby.leader_slot = 1;
    m.u.lobby.tags[1].len = 1; m.u.lobby.tags[1].text[0] = 'x';
    direct(&P[0], &m);
    m.u.lobby.seq = 9; m.u.lobby.leader_slot = 3;
    direct(&P[0], &m);
    CHECK(kn_client_leader(c) == 1);    /* older seq ignored */
    m.u.lobby.seq = 11; m.token = 6;
    direct(&P[0], &m);
    CHECK(kn_client_leader(c) == 1);    /* wrong token ignored */
    m.token = 5;
    direct(&P[0], &m);
    CHECK(kn_client_leader(c) == 3);

    /* A server of another version can still tell us so. */
    make(0, "Ann", 1, 1);
    CHECK(kn_client_join(c, 99, now) == 0);
    uint8_t buf[KN_MAX_DATAGRAM];
    memset(&m, 0, sizeof m);
    m.type = KN_REFUSE; m.slot = KN_SLOT_NONE;
    m.u.refuse.nonce = 99; m.u.refuse.reason = KN_REFUSE_VERSION;
    size_t n = kn_encode(&m, buf, sizeof buf);
    buf[4] = 2;
    kn_session_recv(&P[0].s, buf, n, now);
    CHECK(st(0) == KN_REFUSED && strstr(kn_client_error_text(c), "version"));
}

/* Things a server does, one packet at a time. */
static int byes, drop_acks, start_acks, desyncs_seen;
static void count_send(void *u, const uint8_t *d, size_t n)
{
    kn_msg m;
    (void)u;
    CHECK(kn_decode(&m, d, n) == KN_OK);
    byes += m.type == KN_BYE;
    drop_acks += m.type == KN_DROP_ACK;
    start_acks += m.type == KN_START_ACK;
    if (m.type == KN_INPUT) CHECK(m.u.input.count >= 1);
}
static void count_trace(void *u, const kn_trace *ev) { (void)u; desyncs_seen += ev->type == KN_TR_DESYNC; }

static kn_msg from_server(int type)
{
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.type = (uint8_t)type;
    m.slot = KN_SLOT_NONE;
    m.token = 5;
    return m;
}

static void begin_game(void)
{
    static const uint8_t save[2000];
    reset(3, 0, 0);
    make(0, "Ann", 1, 1);
    P[0].s.client.cfg.send = count_send;
    P[0].s.cfg.trace = count_trace;
    byes = drop_acks = start_acks = desyncs_seen = 0;
    CHECK(kn_client_join(&P[0].s.client, 7, now) == 0);
    kn_msg m = from_server(KN_WELCOME);
    m.u.welcome.nonce = 7; m.u.welcome.max_players = 4;
    direct(&P[0], &m);
    m = from_server(KN_LOBBY);
    m.u.lobby.seq = 1; m.u.lobby.state = KN_LOBBY_SENDING;
    direct(&P[0], &m);

    /* One of two chunks, then state 0: the partial save is thrown away. */
    kn_msg k = from_server(KN_SAVE_CHUNK);
    k.u.chunk.save_crc32 = kn_crc32(save, sizeof save); k.u.chunk.save_len = sizeof save;
    k.u.chunk.count = 2; k.u.chunk.data_len = 1024; k.u.chunk.data = save;
    direct(&P[0], &k);
    CHECK(P[0].s.client.chunk_done == 1);
    m.u.lobby.seq = 2; m.u.lobby.state = KN_LOBBY_WAITING;
    direct(&P[0], &m);
    CHECK(st(0) == KN_LOBBY_JOINED && P[0].s.client.chunk_done == 0 && P[0].s.client.chunk_total == 0);
    m.u.lobby.seq = 3; m.u.lobby.state = KN_LOBBY_SENDING;
    direct(&P[0], &m);
    direct(&P[0], &k);
    CHECK(P[0].s.client.chunk_done == 1 && !P[0].s.client.save_ready);
    k.u.chunk.index = 1; k.u.chunk.data_len = 976;
    direct(&P[0], &k);
    CHECK(P[0].s.client.save_ready);

    /* DROP before START: no ack, no effect. */
    kn_msg d = from_server(KN_DROP);
    d.u.drop.game_id = 42; d.u.drop.slot = 1;
    direct(&P[0], &d);
    CHECK(drop_acks == 0 && st(0) == KN_DOWNLOADING);
    m = from_server(KN_START);
    m.u.start.game_id = 42; m.u.start.player_mask = 7; m.u.start.save_crc32 = kn_crc32(save, sizeof save);
    memcpy(m.u.start.max_rollback, "\3\4\5", KN_SLOTS);
    direct(&P[0], &m);
    CHECK(st(0) == KN_DOWNLOADING, "a START with another limit for us than ours");
    m.u.start.max_rollback[0] = KN_RB_DEFAULT_ROLLBACK;
    direct(&P[0], &m);
    direct(&P[0], &m);
    CHECK(st(0) == KN_PLAYING && start_acks == 2 && P[0].starts == 1);
    CHECK(P[0].s.rb.cfg.max_rollback == 12 && P[0].s.rb.cfg.peer_rollback[1] == 4 && P[0].s.rb.cfg.peer_rollback[2] == 5);
    d.u.drop.game_id = 41;
    direct(&P[0], &d);
    CHECK(drop_acks == 0 && P[0].s.rb.live_mask == 7);
    d.u.drop.game_id = 42;                      /* never played a frame */
    d.u.drop.reason = KN_GONE_BEHIND;
    CHECK(kn_client_gone(&P[0].s.client, 1) == -1);
    direct(&P[0], &d);
    CHECK(kn_client_gone(&P[0].s.client, 1) == KN_GONE_BEHIND && kn_client_gone(&P[0].s.client, 2) == -1 && kn_client_gone(&P[0].s.client, 4) == -1);
    direct(&P[0], &d);
    CHECK(drop_acks == 2 && P[0].s.rb.live_mask == 5 && P[0].s.rb.cpu_from[1] == 0);
}

/* One packet with the inputs of several players counts like one INPUT from each of them. */
static void combined_test(void)
{
    begin_game();                               /* we are slot 0; slot 1 has left, slot 2 plays */
    uint32_t next[KN_SLOTS];
    memcpy(next, P[0].s.rb.next, sizeof next);
    kn_msg m = from_server(KN_INPUTS);
    m.u.inputs.count = 3;
    for (int i = 0; i < 3; i++) {
        m.u.inputs.slot[i] = (uint8_t)i;
        m.u.inputs.msg[i].game_id = 41;
        m.u.inputs.msg[i].count = 5;
    }
    direct(&P[0], &m);
    CHECK(P[0].s.rb.next[2] == 0, "inputs of another game");
    for (int i = 0; i < 3; i++) m.u.inputs.msg[i].game_id = 42;
    direct(&P[0], &m);
    CHECK(P[0].s.rb.next[2] == 5 && P[0].s.rb.next[0] == next[0] && P[0].s.rb.next[1] == next[1]);
    for (int i = 0; i < 3; i++) m.u.inputs.msg[i].first_frame = 7;
    m.u.inputs.slot[0] = 3;                     /* nobody there */
    direct(&P[0], &m);
    CHECK(P[0].s.rb.next[2] == 5 && P[0].s.client.stats.input_lost == 2 * (4 + 6), "counted like INPUT: %u", (unsigned)P[0].s.client.stats.input_lost);
    CHECK(st(0) == KN_PLAYING);
}

static void server_tests(void)
{
    begin_game();
    kn_client *c = &P[0].s.client;
    uint16_t key = 1;
    for (int i = 0; i < 30; i++) { now += 16; kn_session_frame(&P[0].s, now, &key); }
    CHECK(P[0].s.rb.frame == 12 && P[0].s.rb.stats.stalls == 18);   /* player 3 is silent */

    kn_msg m = from_server(KN_DESYNC);
    m.u.desync.game_id = 41;
    direct(&P[0], &m);
    CHECK(desyncs_seen == 0);
    m.u.desync.game_id = 42; m.u.desync.frame = 59; m.u.desync.present_mask = 5;
    for (int i = 0; i < 10; i++) direct(&P[0], &m);
    CHECK(desyncs_seen == 1 && c->desync && c->desync_info.frame == 59 && st(0) == KN_PLAYING);

    /* Leaving: BYE three times, 20 ms apart. */
    kn_client_leave(c, KN_BYE_APP_CLOSED, now);
    CHECK(st(0) == KN_LEFT && byes == 1 && !kn_client_flushed(c));
    now += 19; kn_client_update(c, now); CHECK(byes == 1);
    now += 1; kn_client_update(c, now); CHECK(byes == 2);
    now += 20; kn_client_update(c, now); CHECK(byes == 3 && kn_client_flushed(c));
    now += 20; kn_client_update(c, now); CHECK(byes == 3);

    /* The server says goodbye: only with our token, and we do not answer. */
    static const char *const says[] = { "closed", "heard nothing", "behind", "save", "dropped", "restarted", "dropped" };     /* the last: a newer server */
    for (uint8_t reason = 0; reason < 7; reason++) {
        begin_game();
        m = from_server(KN_BYE);
        m.u.bye.reason = reason;
        m.token = 6;
        direct(&P[0], &m);
        CHECK(st(0) == KN_PLAYING);
        m.token = 5;
        direct(&P[0], &m);
        direct(&P[0], &m);
        CHECK(st(0) == KN_SERVER_ENDED && byes == 0);
        CHECK(strstr(kn_client_error_text(c), says[reason]), "%s", kn_client_error_text(c));
        now += 6000;
        kn_client_update(c, now);
        CHECK(st(0) == KN_SERVER_ENDED && kn_client_join(c, 8, now) == 0);
    }
}

static void lobby(uint32_t seq, uint8_t state, uint8_t present, uint8_t leader)
{
    kn_msg m = from_server(KN_LOBBY);
    m.u.lobby.seq = seq; m.u.lobby.state = state; m.u.lobby.present_mask = present; m.u.lobby.leader_slot = leader;
    for (int i = 0; i < KN_SLOTS; i++)
        if (present >> i & 1) { m.u.lobby.tags[i].len = 1; m.u.lobby.tags[i].text[0] = 'x'; }
    direct(&P[0], &m);
}

static void chunk(const uint8_t *save, uint32_t len)    /* one that fits into a single chunk */
{
    kn_msg m = from_server(KN_SAVE_CHUNK);
    m.u.chunk.save_crc32 = kn_crc32(save, len); m.u.chunk.save_len = len;
    m.u.chunk.count = 1; m.u.chunk.data_len = (uint16_t)len; m.u.chunk.data = save;
    direct(&P[0], &m);
}

/* Starts that cross with a change of leader, an abandoned start or an older save. */
static void start_tests(void)
{
    static const uint8_t mine[700] = { 1 }, old[600] = { 2 }, new[500] = { 3 };
    kn_client *c = &P[0].s.client;
    for (int kind = 0; kind < 4; kind++) {
        reset(4, 0, 0);
        make(0, "Ann", 1, 1);
        c->cfg.send = count_send;
        byes = 0;
        CHECK(kn_client_join(c, 7, now) == 0);
        kn_msg m = from_server(KN_WELCOME);
        m.u.welcome.nonce = 7; m.u.welcome.slot = 1; m.u.welcome.max_players = 4;
        direct(&P[0], &m);
        lobby(1, KN_LOBBY_WAITING, 6, 1);
        if (kind < 3) CHECK(kn_client_start(c, mine, sizeof mine, now) == 0 && st(0) == KN_REQUESTING);
        if (kind == 0) {                /* someone took slot 0: that is the leader now */
            lobby(2, KN_LOBBY_WAITING, 7, 0);
            CHECK(st(0) == KN_LOBBY_JOINED && !kn_client_can_start(c));
        } else if (kind == 1) {         /* and has pressed Start already */
            lobby(2, KN_LOBBY_SENDING, 7, 0);
            CHECK(st(0) == KN_DOWNLOADING);
            chunk(new, sizeof new);
            CHECK(c->save_ready && c->save_len == sizeof new);
        } else if (kind == 2) {         /* abandoned, then a late copy of the request arrives */
            lobby(2, KN_LOBBY_SENDING, 6, 1);
            CHECK(st(0) == KN_UPLOADING);
            lobby(3, KN_LOBBY_WAITING, 2, 1);
            CHECK(st(0) == KN_LOBBY_JOINED);
            lobby(4, KN_LOBBY_SENDING, 6, 1);
            CHECK(st(0) == KN_UPLOADING && c->save_crc == kn_crc32(mine, sizeof mine) && c->chunk_total == 1);
            uint32_t sent = c->stats.packets_out;
            now += 100; kn_client_update(c, now);
            CHECK(c->stats.packets_out > sent && !memcmp(P[0].save_buf, mine, sizeof mine));
        } else {                        /* late chunks of an older save after ours is complete */
            lobby(2, KN_LOBBY_SENDING, 7, 0);
            chunk(new, sizeof new);
            now += 2000;
            for (int i = 0; i < 3; i++) chunk(old, sizeof old);
            CHECK(c->save_ready && c->save_len == sizeof new && !memcmp(P[0].save_buf, new, sizeof new));
            chunk(new, sizeof new);
            now += 2000;
            for (int i = 0; i < 3; i++) chunk(old, sizeof old);
            CHECK(c->save_len == sizeof new);
            chunk(old, sizeof old);     /* the fourth in a row: that is the current one */
            CHECK(c->save_ready && c->save_len == sizeof old);
        }
        /* Not hearing the server any more: say goodbye, it may still hear us. */
        now = c->last_rx + (st(0) == KN_JOINING || st(0) == KN_LOBBY_JOINED ? 4999 : 11999); kn_client_update(c, now);
        CHECK(st(0) != KN_TIMED_OUT && byes == 0);
        now += 1; kn_client_update(c, now);
        CHECK(st(0) == KN_TIMED_OUT && byes == 1);
        now += 20; kn_client_update(c, now); now += 20; kn_client_update(c, now);
        CHECK(byes == 3 && kn_client_flushed(c) && st(0) == KN_TIMED_OUT);
    }
}

/* Every DESYNC was lost: LOBBY says it as well, and it counts only once. */
static void missed_desync_test(void)
{
    for (int after = 0; after < 2; after++) {           /* 1: DESYNC itself comes too, before or after */
        begin_game();
        kn_client *c = &P[0].s.client;
        CHECK(st(0) == KN_PLAYING);
        uint32_t seq = c->lobby.seq;
        kn_msg d = from_server(KN_DESYNC), m = from_server(KN_LOBBY);
        d.u.desync.game_id = c->game_id; d.u.desync.frame = 179; d.u.desync.present_mask = 3;
        m.u.lobby.state = KN_LOBBY_IN_GAME;
        m.u.lobby.seq = ++seq;
        direct(&P[0], &m);
        CHECK(!desyncs_seen && !c->desync);
        if (after) direct(&P[0], &d);
        m.u.lobby.desync_frame = 179; m.u.lobby.seq = ++seq;
        direct(&P[0], &m);
        CHECK(desyncs_seen == 1 && c->desync && c->desync_info.frame == 179);
        m.u.lobby.seq = ++seq;
        direct(&P[0], &m);
        direct(&P[0], &d);
        CHECK(desyncs_seen == 1 && st(0) == KN_PLAYING);
    }
}

/* A connection with loss and late packets is a good one: no sign of silence, so no new socket. */
static void good_link_test(void)
{
    reset(6, 3, 120);
    make(0, "Ann", 1, 1); make(1, "Bob", 1, 1);
    join(0); run(500); join(1); run(2000);
    uint8_t b = 0;
    uint32_t longest = 0;
    CHECK(kn_client_start(&P[0].s.client, &b, 1, now) == 0);
    run(3000);
    CHECK(st(0) == KN_PLAYING && st(1) == KN_PLAYING);
    for (int i = 0; i < 1800 * 4; i++) {                /* half an hour */
        run(250);
        for (int p = 0; p < 2; p++) {
            uint32_t ms = kn_client_silent_ms(&P[p].s.client, now);
            if (ms > longest) longest = ms;
        }
    }
    CHECK(longest < 2000, "%u ms", longest);
    /* Nothing of ours arrives any more, but everything comes in. */
    P[1].mute = 1;
    run(1900);
    CHECK(kn_client_silent_ms(&P[1].s.client, now) < 2000);
    run(1300);
    CHECK(st(1) == KN_PLAYING && now - P[1].s.client.last_rx < 500);
    CHECK(kn_client_silent_ms(&P[1].s.client, now) >= 2000, "%u ms", kn_client_silent_ms(&P[1].s.client, now));
    P[1].mute = 0;
    run(1000);
    CHECK(st(1) == KN_PLAYING && kn_client_silent_ms(&P[1].s.client, now) < 1000);
}

static void transfer_tests(void)
{
    static const uint32_t sizes[] = { 1, 1023, 1024, 1025, 65536, 131071, 131072 };
    static uint8_t save[KN_SAVE_MAX];
    for (unsigned k = 0; k < sizeof sizes / sizeof *sizes; k++) {
        for (uint32_t loss = 0; loss <= 20; loss += 10) {
            reset(100 + k * 7 + loss, loss, 60);
            for (uint32_t i = 0; i < sizes[k]; i++) save[i] = (uint8_t)rnd(&R);
            make(0, "A", 1, 1); make(1, "B", 1, 1); make(2, "C", 1, 1);
            join(0); run(1000); join(1); join(2);
            for (int i = 0; i < 40 && kn_client_present(&P[0].s.client) != 7; i++) run(100);    /* a lost packet costs up to 1 s */
            CHECK(kn_client_present(&P[0].s.client) == 7, "loss %u: %d", loss, kn_client_present(&P[0].s.client));
            CHECK(kn_client_start(&P[0].s.client, save, sizes[k], now) == 0);
            uint32_t t0 = now;
            while ((st(0) != KN_PLAYING || st(1) != KN_PLAYING || st(2) != KN_PLAYING) && now - t0 < 60000)
                run(10);
            for (int i = 0; i < 3; i++) {
                CHECK(st(i) == KN_PLAYING, "size %u loss %u client %d state %d", sizes[k], loss, i, st(i));
                CHECK(P[i].starts == 1 && P[i].got_len == sizes[k] && !memcmp(P[i].got, save, sizes[k]));
                CHECK(P[i].seed == P[0].seed && P[i].mask == 7, "size %u loss %u client %d: mask %d and %d, seed %08x and %08x", sizes[k], loss, i, P[i].mask, P[0].mask, P[i].seed, P[0].seed);
            }
            if (sizes[k] == 131072)
                printf("  save transfer 128 KB to 2 players, 0-60 ms per hop, %u%% loss per hop: %u ms\n", loss, now - t0);
        }
    }

    /* A receiver vanishes mid-transfer. Three players: go on. Two: back to the
     * lobby, then start again with another save. */
    for (uint32_t i = 0; i < sizeof save; i++) save[i] = (uint8_t)rnd(&R);
    reset(500, 5, 40);
    make(0, "A", 1, 1); make(1, "B", 1, 1); make(2, "C", 1, 1);
    join(0); run(1000); join(1); join(2); run(1500);
    CHECK(kn_client_start(&P[0].s.client, save, 131072, now) == 0);
    run(900);
    kn_client_leave(&P[2].s.client, KN_BYE_LEFT, now);
    run(6000);
    CHECK(st(0) == KN_PLAYING && st(1) == KN_PLAYING);
    CHECK(P[1].mask == (1 << P[0].s.client.slot | 1 << P[1].s.client.slot));   /* join order may differ */

    reset(501, 5, 40);
    make(0, "A", 1, 1); make(1, "B", 1, 1);
    join(0); run(1000); join(1); run(1500);
    CHECK(kn_client_start(&P[0].s.client, save, 131072, now) == 0);
    run(1500);
    unsigned done, total;
    kn_client_save_progress(&P[0].s.client, &done, &total);
    CHECK(st(0) == KN_UPLOADING && total == 128);
    kn_client_leave(&P[1].s.client, KN_BYE_LEFT, now);
    run(1000);
    CHECK(st(0) == KN_LOBBY_JOINED);
    join(1); run(1500);
    save[0] ^= 1;
    CHECK(kn_client_start(&P[0].s.client, save, 5000, now) == 0);
    run(4000);
    CHECK(st(0) == KN_PLAYING && st(1) == KN_PLAYING && !memcmp(P[1].got, save, 5000));

    /* The leader vanishes mid-upload: the others return to the lobby. */
    reset(502, 0, 40);
    make(0, "A", 1, 1); make(1, "B", 1, 1); make(2, "C", 1, 1);
    join(0); run(500); join(1); join(2); run(1000);
    CHECK(kn_client_start(&P[0].s.client, save, 131072, now) == 0);
    run(200);
    CHECK(st(1) == KN_DOWNLOADING);
    kn_client_leave(&P[0].s.client, KN_BYE_LEFT, now);
    run(600);
    CHECK(st(1) == KN_LOBBY_JOINED && st(2) == KN_LOBBY_JOINED && kn_client_leader(&P[2].s.client) == 1);
    CHECK(kn_client_can_start(&P[1].s.client) || kn_client_can_start(&P[2].s.client));

    /* The game cannot load the save. */
    reset(503, 0, 10);
    make(0, "A", 1, 1); make(1, "B", 1, 1);
    P[1].refuse_start = 1;
    join(0); run(500); join(1); run(500);
    CHECK(kn_client_start(&P[0].s.client, save, 10, now) == 0);
    run(1000);
    CHECK(st(1) == KN_FAILED && st(0) == KN_PLAYING);
}

/* Random but often well-formed packets with the right token, in every state. */
static void fuzz(void)
{
    uint32_t reached[KN_FAILED + 1] = { 0 }, played = 0;
    static uint8_t data[KN_CHUNK_SIZE], whole[3000];
    for (int round = 0; round < 3000; round++) {
        reset(9000 + (uint64_t)round, 0, 0);
        make(0, "Fuzz", 1, 1);
        P[0].cut = 1;
        kn_client *c = &P[0].s.client;
        CHECK(kn_client_join(c, 7, now) == 0);
        uint32_t game = (uint32_t)rnd(&R) & 1, crc = 0, len = 0;
        for (int step = 0; step < 400; step++) {
            kn_msg m;
            memset(&m, 0, sizeof m);
            m.type = (uint8_t)(1 + rnd_below(&R, KN_INPUTS));
            if (c->state == KN_JOINING && rnd_below(&R, 2)) m.type = KN_WELCOME;
            if (c->state == KN_PLAYING && rnd_below(&R, 2)) m.type = rnd_below(&R, 4) ? KN_INPUT : KN_INPUTS;
            m.slot = KN_SLOT_NONE;
            m.token = 5;
            uint32_t base = P[0].s.rb.frame;
            switch (m.type) {
            case KN_WELCOME: m.u.welcome.nonce = 7; m.u.welcome.slot = (uint8_t)(round & 3); m.u.welcome.max_players = 4; break;
            case KN_REFUSE: m.token = 0; m.u.refuse.nonce = rnd_below(&R, 50); m.u.refuse.reason = 1; break;
            case KN_LOBBY:
                m.u.lobby.seq = c->lobby.seq + 2 - rnd_below(&R, 3);
                m.u.lobby.state = (uint8_t)rnd_below(&R, 3);
                m.u.lobby.present_mask = 15;
                m.u.lobby.leader_slot = (uint8_t)rnd_below(&R, 4);
                for (int i = 0; i < 4; i++) { m.u.lobby.tags[i].len = 1; m.u.lobby.tags[i].text[0] = 'q'; }
                break;
            case KN_SAVE_CHUNK:
                if (!len || !rnd_below(&R, 30)) {
                    len = 1 + rnd_below(&R, 3000);
                    memset(data, (int)rnd_below(&R, 256), sizeof data);
                    memset(whole, data[0], len);
                    crc = kn_crc32(whole, len) + (rnd_below(&R, 5) == 0);
                }
                m.u.chunk.save_crc32 = crc; m.u.chunk.save_len = len;
                m.u.chunk.count = (uint16_t)kn_chunk_count(len);
                m.u.chunk.index = (uint16_t)rnd_below(&R, m.u.chunk.count);
                m.u.chunk.data_len = (uint16_t)kn_chunk_len(len, m.u.chunk.index);
                m.u.chunk.data = data;
                break;
            case KN_SAVE_ACK: m.u.save_ack.save_crc32 = c->save_crc; memset(m.u.save_ack.bitmap, (int)(rnd(&R) & 255), 16); break;
            case KN_START: m.u.start.game_id = game; m.u.start.player_mask = (uint8_t)(1 + rnd_below(&R, 15)); m.u.start.save_crc32 = crc;
                for (int i = 0; i < 4; i++) m.u.start.max_rollback[i] = m.u.start.player_mask >> i & 1 ? 12 : 0;
                break;
            case KN_INPUT:
                m.slot = (uint8_t)rnd_below(&R, 4);
                m.u.input.game_id = game;
                m.u.input.first_frame = rnd_below(&R, 10) ? P[0].s.rb.next[m.slot] : (uint32_t)rnd(&R) >> rnd_below(&R, 32);
                m.u.input.count = (uint8_t)(1 + rnd_below(&R, 64));
                if (m.u.input.first_frame > UINT32_MAX - 64) m.u.input.first_frame = 0;
                for (int i = 0; i < 4; i++) m.u.input.ack[i] = rnd_below(&R, 5) ? base : (uint32_t)rnd(&R);
                for (int i = 0; i < 64; i++) m.u.input.keys[i] = (uint16_t)(rnd(&R) & 0x3FF);
                break;
            case KN_INPUTS:
                m.u.inputs.count = (uint8_t)(1 + rnd_below(&R, 3));
                for (int j = 0, slot = (int)rnd_below(&R, 4); j < m.u.inputs.count; j++) {
                    kn_input_msg *in = &m.u.inputs.msg[j];
                    m.u.inputs.slot[j] = (uint8_t)((slot + j) % 4);
                    in->game_id = game;
                    in->first_frame = rnd_below(&R, 10) ? P[0].s.rb.next[m.u.inputs.slot[j]] : (uint32_t)rnd(&R) >> (1 + rnd_below(&R, 31));
                    in->count = (uint8_t)(1 + rnd_below(&R, 64));
                    for (int i = 0; i < 4; i++) in->ack[i] = rnd_below(&R, 5) ? base : (uint32_t)rnd(&R);
                    for (int i = 0; i < in->count; i++) in->keys[i] = (uint16_t)(rnd(&R) & 0x3FF);
                }
                break;
            case KN_DROP:
                m.u.drop.game_id = game; m.u.drop.slot = (uint8_t)rnd_below(&R, 4);
                m.u.drop.count = (uint8_t)rnd_below(&R, 65);
                m.u.drop.first_frame = base > 20 ? base - 20 : 0;
                m.u.drop.cpu_frame = m.u.drop.first_frame + m.u.drop.count;
                break;
            case KN_DESYNC: m.u.desync.game_id = game; break;
            case KN_START_REQ: m.slot = 0; m.u.start_req.save_len = 1; break;
            case KN_START_ACK: case KN_DROP_ACK: case KN_CHECKSUM: m.slot = 0; break;
            case KN_BYE: if (rnd_below(&R, 20)) continue; break;
            default: break;
            }
            uint8_t buf[KN_MAX_DATAGRAM];
            size_t n = kn_encode(&m, buf, sizeof buf);
            if (n && rnd_below(&R, 8) == 0) buf[rnd_below(&R, (uint32_t)n)] ^= (uint8_t)(1u << rnd_below(&R, 8));
            uint8_t *exact = malloc(n ? n : 1);
            memcpy(exact, buf, n);
            kn_session_recv(&P[0].s, exact, n, now);
            free(exact);
            now += rnd_below(&R, 20);
            if (rnd_below(&R, 200) == 0) kn_client_start(c, data, 1 + rnd_below(&R, 1000), now);
            uint16_t k = (uint16_t)rnd(&R);
            kn_session_frame(&P[0].s, now, rnd_below(&R, 8) ? &k : NULL);

            CHECK(c->state <= KN_FAILED);
            CHECK(c->chunk_done <= c->chunk_total && c->chunk_total <= KN_MAX_CHUNKS);
            if (c->state == KN_PLAYING) {
                const kn_rollback *rb = &P[0].s.rb;
                CHECK(P[0].live.frame == rb->frame && rb->confirmed <= rb->frame);
                CHECK(rb->frame - rb->confirmed <= 12 && rb->stats.max_depth <= 14);
                CHECK(rb->stats.worst_advances <= 15 && rb->stats.worst_saves <= 5);
                played++;
            }
            reached[c->state]++;
        }
    }
    printf("  fuzz: 1200000 packets into the client, %u while playing\n", played);
    CHECK(played > 50000 && reached[KN_UPLOADING] && reached[KN_DOWNLOADING] && reached[KN_FAILED] && reached[KN_REFUSED]);
}

int main(void)
{
    lobby_tests();
    cancel_tests();
    silence_tests();
    ping_tests(2);
    ping_tests(4);
    own_ping_test();
    overtaken_test();
    packet_tests();
    combined_test();
    server_tests();
    missed_desync_test();
    good_link_test();
    start_tests();
    transfer_tests();
    fuzz();
    printf("test_client: ok\n");
    return 0;
}

// Local wireless without a console: frames, the mailbox, every way through uds_link.c, and whole games of 2 to 4
// processes with the real netcode over the network of uds_fake.c. usage: uds_link_test [quick | games]
#include "../../net/host.h"
#include "../../net/session.h"
#include "../../net/tests/toy.h"
#include "../source/console/uds_link.h"
#include "uds_fake.h"
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static uint64_t R = 1;
static void nap(int ms) { usleep((useconds_t)ms * 1000); }

// --- Frames -----------------------------------------------------------------------

static void frames(void) {
    static uint8_t sent[UDS_FRAME_MAX * 2], got[UDS_PACKET_MAX + 1];
    static UdsFrame f;
    static UdsUnpack u;
    for (int round = 0; round < 20000; round++) { // what goes in comes out
        size_t len[1000], at = 0;
        int n = 0;
        f.len = 0;
        for (;;) {
            len[n] = 1 + rnd_below(&R, round % 3 ? 60 : UDS_PACKET_MAX);
            for (size_t i = 0; i < len[n]; i++) sent[at + i] = (uint8_t)rnd(&R);
            if (!uds_pack(&f, sent + at, len[n])) break;
            at += len[n++];
        }
        CHECK(n && f.len <= UDS_FRAME_MAX && f.len + 2 + len[n] > UDS_FRAME_MAX);
        memcpy(u.data, f.data, f.len);
        CHECK(uds_unpack_begin(&u, f.len));
        at = 0;
        for (int i = 0; i < n; i++) {
            CHECK(uds_unpack(&u, got, sizeof got) == len[i] && !memcmp(got, sent + at, len[i]));
            at += len[i];
        }
        CHECK(!uds_unpack(&u, got, sizeof got) && !uds_unpack(&u, got, sizeof got));
        if (f.len > 1) { // cut short: at a border it is a shorter frame, else nothing
            size_t cut = 1 + rnd_below(&R, (uint32_t)f.len - 1), sum = 0;
            bool border = false;
            for (int i = 0; i < n; i++) border |= (sum += 2 + len[i]) == cut;
            CHECK(uds_unpack_begin(&u, cut) == border);
            if (!border) CHECK(!uds_unpack(&u, got, sizeof got));
        }
    }
    f.len = 0;
    CHECK(!uds_pack(&f, sent, 0) && !uds_pack(&f, sent, UDS_PACKET_MAX + 1) && !f.len);
    int right = 0;
    for (int round = 0; round < 2000000; round++) { // anything at all
        size_t len = rnd_below(&R, 3) ? rnd_below(&R, 24) : rnd_below(&R, UDS_FRAME_MAX + 40), n, all = 0;
        size_t fill = len < UDS_FRAME_MAX ? len : UDS_FRAME_MAX;
        if (len < 24 || !(round & 63)) for (size_t i = 0; i < fill; i++) u.data[i] = rnd_below(&R, 2) ? 0 : (uint8_t)rnd_below(&R, 12);
        bool ok = uds_unpack_begin(&u, len);
        right += ok;
        while ((n = uds_unpack(&u, got, sizeof got)) > 0) {
            CHECK(n <= UDS_PACKET_MAX);
            all += n + 2;
        }
        CHECK(all == (ok ? len : 0));
    }
    CHECK(right > 1000);
}

static void beacons(void) {
    UdsInfo i = {.proto = 1, .rom = {1, 2, 3}, .build = {9, 8, 7}, .tag = "Twelve chars", .players = 4, .started = true}, o;
    uint8_t b[UDS_INFO_BYTES + 8], c[UDS_INFO_BYTES + 8];
    uds_info_write(&i, b);
    CHECK(uds_info_read(b, UDS_INFO_BYTES, &o) && !strcmp(o.tag, i.tag) && !memcmp(o.rom, i.rom, 8) && !memcmp(o.build, i.build, 8));
    CHECK(o.proto == 1 && o.players == 4 && o.started);
    CHECK(!uds_info_read(b, UDS_INFO_BYTES - 1, &o) && !uds_info_read(b, 0, &o));
    for (int k = 0; k < UDS_INFO_BYTES; k++) // one wrong byte is always found
        for (int v = 1; v < 256; v++) {
            memcpy(c, b, sizeof c);
            c[k] ^= (uint8_t)v;
            CHECK(!uds_info_read(c, UDS_INFO_BYTES, &o));
        }
    for (int k = 0; k < 300000; k++) {
        size_t n = rnd_below(&R, sizeof c);
        for (size_t j = 0; j < sizeof c; j++) c[j] = (uint8_t)rnd(&R);
        if (k & 1) memcpy(c, b, 4);
        if (uds_info_read(c, n, &o)) CHECK(strlen(o.tag) <= NAMETAG_MAX && o.players <= 4);
    }
    const char *const no[] = {"", " x", "a\nb", "a%sb"};
    for (int k = 0; k < 4; k++) {
        snprintf(i.tag, sizeof i.tag, "%s", no[k]);
        uds_info_write(&i, b);
        CHECK(!uds_info_read(b, UDS_INFO_BYTES, &o));
    }
}

enum { BOXED = 300000 };
static UdsBox box;
static void *putter(void *arg) {
    uint8_t p[UDS_PACKET_MAX];
    uint64_t r = 7;
    (void)arg;
    for (uint32_t i = 0; i < BOXED; i++) {
        size_t n = 4 + rnd_below(&r, i % 50 ? 60 : UDS_PACKET_MAX - 3);
        memset(p, (int)i, n);
        memcpy(p, &i, 4);
        while (!uds_box_put(&box, p, n)) sched_yield();
    }
    return NULL;
}
static void mailbox(void) {
    uint8_t p[UDS_BOX_ITEM + 1];
    uint64_t r = 7;
    pthread_t t;
    uds_box_clear(&box);
    CHECK(!uds_box_take(&box, p, sizeof p) && !uds_box_put(&box, p, 0) && !uds_box_put(&box, p, UDS_BOX_ITEM + 1));
    CHECK(!pthread_create(&t, NULL, putter, NULL));
    for (uint32_t i = 0; i < BOXED; i++) {
        size_t n = 4 + rnd_below(&r, i % 50 ? 60 : UDS_PACKET_MAX - 3), got;
        uint32_t is;
        while (!(got = uds_box_take(&box, p, sizeof p))) sched_yield();
        memcpy(&is, p, 4);
        CHECK(got == n && is == i && (n == 4 || (p[4] == (uint8_t)i && p[n - 1] == (uint8_t)i)), "packet %u", i);
    }
    pthread_join(t, NULL);
    int n = 0;
    while (uds_box_put(&box, p, 1000)) n++; // full: refused, and what is in it stays
    CHECK(n == 16);
    CHECK(uds_box_take(&box, p, 999) == 0); // none of them fits into this
    CHECK(!uds_box_take(&box, p, sizeof p));
}

// --- One console ------------------------------------------------------------------

static const UdsInfo info = {.proto = 1, .tag = "Host", .players = 1};

static UdsState wait_for(UdsState want, int ms) {
    UdsState is = uds_link_state();
    for (; ms > 0 && is != want; ms -= 2) {
        nap(2);
        uds_link_poll();
        is = uds_link_state();
        CHECK((is == UDS_ERROR) == (uds_link_error()[0] != 0));
    }
    return is;
}
static void free_again(void) {
    CHECK(uds_link_stop_within(5000));
    CHECK(uds_link_state() == UDS_OFF && !fake_on && calls.inits - calls.exits == 0, "inits %d exits %d", calls.inits, calls.exits);
    CHECK(uds_link_stop_within(0));
    memset(&trouble, 0, sizeof trouble);
    memset(&calls, 0, sizeof calls);
}
static void wrong(const char *part) {
    const char *e = uds_link_error();
    CHECK(strstr(e, part) && strlen(e) < 110, "\"%s\"", e);
}

static void alone(void) {
    UdsGame g[UDS_GAMES_MAX];
    UdsEvent e;
    uint8_t p[100] = {1};
    uint64_t addr;
    CHECK(uds_link_state() == UDS_OFF);
    uds_link_poll(), uds_link_stop(), uds_link_cut(true), uds_link_cut(false);
    CHECK(uds_link_state() == UDS_OFF && !calls.threads);
    CHECK(uds_client().recv(NULL, p, 100) == 0 && uds_relay_recv(&addr, p, 100) == 0);
    uds_client().send(NULL, p, 100), uds_relay_send(NULL, 2, p, 100), uds_relay_flush();

    // Each thing that can fail. calls.exits only counts what was started.
    trouble.prepare = true;
    CHECK(!uds_link_scan() && uds_link_state() == UDS_ERROR);
    wrong("Still disconnecting");
    free_again();
    trouble.no_thread = true;
    CHECK(!uds_link_host(&info));
    wrong("memory");
    free_again();
    trouble.no_radio = true; // the network is there already, and goes again
    CHECK(uds_link_host(&info) && wait_for(UDS_ERROR, 1000) == UDS_ERROR);
    CHECK(!strcmp(uds_link_error(), "Not enough memory. Restart the console."));
    CHECK(uds_link_stop_within(1000) && calls.creates == 1 && calls.closes == 1);
    free_again();
    trouble.init = -2;
    CHECK(uds_link_scan() && wait_for(UDS_ERROR, 1000) == UDS_ERROR);
    wrong("wireless switched on? (FFFFFFFE)");
    trouble.init = 0; // switched on, and once more without a stop in between
    CHECK(uds_link_scan() && wait_for(UDS_SCANNING, 1000) == UDS_SCANNING);
    calls.inits--;
    free_again();
    trouble.scan = -3;
    CHECK(uds_link_scan() && wait_for(UDS_ERROR, 5000) == UDS_ERROR && calls.scans == 3);
    CHECK(uds_link_games(g, 8) == -1);
    wrong("Can't look for games. (FFFFFFFD)");
    free_again();
    trouble.create = -4;
    CHECK(uds_link_host(&info) && wait_for(UDS_ERROR, 1000) == UDS_ERROR);
    wrong("Can't open the game. (FFFFFFFC)");
    free_again();
    CHECK(!uds_link_join(77));
    wrong("That game is gone");
    free_again();

    // The way it should be
    CHECK(uds_link_scan() && uds_link_games(g, 8) == -1);
    while (uds_link_games(g, 8) < 0) nap(1);
    CHECK(uds_link_games(g, 8) == 0 && uds_link_state() == UDS_SCANNING);
    CHECK(uds_link_host(&info) && wait_for(UDS_HOSTING, 2000) == UDS_HOSTING && calls.inits == 1);
    uds_link_poll();
    CHECK(!uds_link_event(&e));
    kn_transport own = uds_host();
    own.send(own.self, p, 100); // to the relay and back, without the radio
    CHECK(uds_relay_recv(&addr, p, 100) == 100 && addr == 1 && !uds_relay_recv(&addr, p, 100));
    uds_relay_send(NULL, 1, p, 50);
    CHECK(own.recv(own.self, p, 100) == 50 && !own.recv(own.self, p, 100));
    uds_relay_send(NULL, 3, p, 50), uds_relay_send(NULL, 0, p, 50), uds_relay_send(NULL, 1ull << 40, p, 50), uds_relay_flush(); // nobody there
    CHECK(!uds_link_stats().frames_out);
    UdsInfo now = info;
    now.players = 3;
    uds_link_info(&now), uds_link_block(true), uds_link_poll();
    CHECK(air->net[fake_me].appdata[21] == 3 && air->net[fake_me].blocked);
    __atomic_store_n(&trouble.pull, -9, __ATOMIC_RELAXED); // the hardware was taken away: not after the first error, but soon
    CHECK(wait_for(UDS_ERROR, 300) == UDS_HOSTING && !uds_relay_recv(&addr, p, 100));
    CHECK(wait_for(UDS_ERROR, 3000) == UDS_ERROR && !uds_relay_recv(&addr, p, 100));
    wrong("Lost the wireless connection");
    CHECK(uds_link_event(&e) && e.kind == UDS_ENDED && !uds_link_event(&e));
    free_again();

    // HOME and sleep, also in the middle of something, and not while it is held
    for (int at = 0; at < 60; at += 3) {
        trouble.slow_ms = 10;
        CHECK(at % 2 ? uds_link_scan() : uds_link_host(&info));
        nap(at);
        uds_link_cut(false);
        CHECK(uds_link_state() == UDS_OFF);
        free_again();
    }
    CHECK(uds_link_host(&info) && wait_for(UDS_HOSTING, 2000) == UDS_HOSTING);
    uds_link_hold(true), uds_link_cut(false);
    CHECK(uds_link_state() == UDS_HOSTING);
    uds_link_cut(true);
    CHECK(uds_link_state() == UDS_OFF);
    uds_link_hold(false);
    free_again();
    trouble.slow_ms = 200; // a call that takes long holds nobody up
    CHECK(uds_link_scan());
    nap(20);
    uint32_t t = usys_ms();
    uds_link_stop();
    CHECK(usys_ms() - t < 50 && uds_link_state() == UDS_ENDING && !uds_link_stop_within(20));
    CHECK(wait_for(UDS_OFF, 3000) == UDS_OFF);
    free_again();
    trouble.hang_join = 100; // the end of the thread too
    CHECK(uds_link_scan());
    wait_for(UDS_SCANNING, 1000);
    uds_link_stop();
    CHECK(wait_for(UDS_OFF, 3000) == UDS_OFF);
    free_again();

    // Changing one's mind at any moment: the last wish counts, and nothing is left behind
    for (int i = 0; i < 300; i++) {
        int k = (int)rnd_below(&R, 4);
        __atomic_store_n(&trouble.slow_ms, rnd_below(&R, 8), __ATOMIC_RELAXED);
        if (k == 0) CHECK(uds_link_scan());
        if (k == 1) CHECK(uds_link_host(&info));
        if (k == 2) uds_link_stop();
        if (k == 3) {
            CHECK(!uds_link_join(1000));
            uds_link_stop();
        }
        nap((int)rnd_below(&R, 30));
        uds_link_poll();
        if (i % 10) continue;
        CHECK(wait_for(k == 0 ? UDS_SCANNING : k == 1 ? UDS_HOSTING : UDS_OFF, 3000) == (k == 0 ? UDS_SCANNING : k == 1 ? UDS_HOSTING : UDS_OFF));
        CHECK((air->con[fake_me].node != 0) == (k == 1));
    }
    free_again();
}

// --- Whole games --------------------------------------------------------------------

typedef struct {
    int players, frames, quit, kill; // these two: a player's number, 0 = nobody
    int fast; // so many of them are New ones, the others Old ones. The host is the first
} Game;
static Game game;
static kn_session S;
static toy_state live, snaps[KN_RB_MAX_SLOTS];
static uint8_t save_buf[KN_SAVE_MAX], my_save[5000];
static int cpu_from; // frame of the first player who became the computer's

static void g_save(void *u, int s) { (void)u; snaps[s] = live; }
static void g_load(void *u, int s) { (void)u; live = snaps[s]; }
static uint64_t g_sum(void *u, int s) { (void)u; return toy_hash(&snaps[s]); }
static void g_advance(void *u, const uint16_t in[4], uint8_t cpu, int r) { (void)u, (void)r, toy_advance(&live, in, cpu); }
static int g_start(void *u, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask) {
    (void)u, (void)slot;
    CHECK(len == sizeof my_save && mask == (1 << game.players) - 1);
    toy_init(&live, save, len, seed);
    return 0;
}
static void on_trace(void *u, const kn_trace *ev) {
    (void)u;
    CHECK(ev->type != KN_TR_DESYNC, "console %d, frame %u", fake_me, ev->frame);
    if (ev->type == KN_TR_CPU_SWITCH && !cpu_from) cpu_from = (int)S.rb.frame + 1;
}

static kn_host rel;
static uint8_t rel_save[KN_SAVE_MAX];
static void turn_of_relay(uint32_t now) {
    static uint8_t buf[KN_MAX_DATAGRAM + 1];
    uint64_t from;
    size_t n;
    UdsEvent e;
    while (uds_link_event(&e))
        if (e.kind == UDS_NODE_LOST) kn_host_lost(&rel, e.node, now);
    for (int i = 0; i < 64 && (n = uds_relay_recv(&from, buf, sizeof buf)) > 0; i++) kn_host_recv(&rel, from, buf, n, now);
    kn_host_update(&rel, now);
    uds_relay_flush();
}

typedef struct {
    uint64_t hash;
    uint32_t stalls, depth, cpu;
    UdsStats u;
    uint32_t replayed; // in 1000 frames
    uint32_t waited, slow; // us the game stood still in a frame for the network; frames in which it was more than 1 ms, %
} Report;

// 0: played to the end; what is printed has to be the same everywhere
static int player(int me, int out) {
    static uint8_t buf[KN_MAX_DATAGRAM + 1];
    const bool host = me == 0;
    fake_me = me;
    R = (uint64_t)me + 99;
    kn_transport net = host ? uds_host() : uds_client();
    if (host) {
        CHECK(uds_link_host(&info) && wait_for(UDS_HOSTING, 3000) == UDS_HOSTING);
        kn_host_config c = {.send = uds_relay_send, .save_buf = rel_save, .seed = 5};
        kn_host_init(&rel, &c);
    } else {
        UdsGame g[UDS_GAMES_MAX];
        for (int tries = 0;; tries++) { // one after the other, but the order does not matter
            CHECK(tries < 20 && uds_link_scan());
            for (int i = 0; i < 2000 && uds_link_games(g, 8) < 1; i++) nap(2), uds_link_poll();
            CHECK(uds_link_games(g, 8) == 1 && !strcmp(g[0].info.tag, "Host") && g[0].id);
            CHECK(uds_link_join(g[0].id));
            UdsState st = UDS_CONNECTING;
            for (int i = 0; i < 2000 && st == UDS_CONNECTING; i++) nap(1), uds_link_poll(), st = uds_link_state();
            if (st == UDS_JOINED) break;
        }
    }
    kn_session_config sc = {.game = {g_save, g_load, g_advance, g_sum, NULL}, .start = g_start, .trace = on_trace};
    kn_client_config cc = {.save_buf = save_buf, .send = net.send, .send_user = net.self};
    snprintf(cc.tag, sizeof cc.tag, "P%d", me + 1);
    CHECK(kn_session_init(&S, &sc, &cc) == 0);
    for (size_t i = 0; i < sizeof my_save; i++) my_save[i] = (uint8_t)rnd(&R);
    uint64_t next = usys_ticks(), waited = 0;
    uint32_t looked = 0, slow = 0;
    uint16_t held = 0;
    cost = me < game.fast ? cost_new : cost_old;
    uint32_t begun = usys_ms(), over_since = 0;
    kn_client_join(&S.client, (uint32_t)me + 1, begun);
    for (;;) {
        size_t n;
        next += 16667;
        uint64_t t = usys_ticks();
        if (t < next) usleep((useconds_t)(next - t));
        uint32_t now = usys_ms();
        CHECK(now - begun < 60000u + (uint32_t)game.frames * 40, "console %d is stuck, client state %d, link %d", me, S.client.state, uds_link_state());
        uint64_t in_calls = usys_ticks();
        uds_link_poll();
        if (host) turn_of_relay(now);
        while ((n = net.recv(net.self, buf, sizeof buf)) > 0) kn_session_recv(&S, buf, n, now);
        kn_client_update(&S.client, now);
        in_calls = usys_ticks() - in_calls;
        kn_state st = kn_client_state(&S.client);
        CHECK(st <= KN_PLAYING, "console %d: %s; %s", me, kn_client_error_text(&S.client), uds_link_error());
        if (kn_client_can_start(&S.client) && __builtin_popcount(kn_client_present(&S.client)) == game.players)
            uds_link_block(true), kn_client_start(&S.client, my_save, sizeof my_save, now);
        uint32_t f = S.rb.frame;
        if (st == KN_PLAYING && (int)f >= game.frames / 2) {
            if (game.kill == me + 1) raise(SIGKILL);
            if (game.quit == me + 1) { uds_link_cut(false); CHECK(!fake_on); return 0; }
        }
        if (!rnd_below(&R, 8)) held ^= (uint16_t)(1u << rnd_below(&R, 10));
        uint64_t in_frame = usys_ticks();
        kn_session_frame(&S, now, st == KN_PLAYING && (int)f >= game.frames ? NULL : &held);
        in_calls += usys_ticks() - in_frame;
        if (st == KN_PLAYING && (int)f < game.frames) waited += in_calls, looked++, slow += in_calls > 1000;
        if (st == KN_PLAYING && (int)S.rb.frame >= game.frames && kn_rb_confirmed_frame(&S.rb) >= S.rb.frame) {
            if (!over_since) over_since = now;
            if (now - over_since > (host ? 4000 : 1500)) break; // the others may still need something
        }
    }
    Report r = {toy_hash(&live), S.rb.stats.stalls, S.rb.stats.max_depth, (uint32_t)cpu_from, uds_link_stats(), (uint32_t)(S.rb.stats.replayed_frames * 1000ull / S.rb.frame), (uint32_t)(waited / looked), 100 * slow / looked};
    CHECK(write(out, &r, sizeof r) == sizeof r);
    if (!host) { // the end of the network is noticed
        while (uds_link_state() == UDS_JOINED) nap(2), uds_link_poll();
        CHECK(strstr(uds_link_error(), "The host is gone"));
    } else {
        CHECK(rel.stats.desyncs == 0 && rel.stats.checks_compared > 0);
        kn_host_close(&rel, usys_ms());
        while (!kn_host_flushed(&rel)) nap(5), uds_link_poll(), turn_of_relay(usys_ms());
        nap(300);
    }
    CHECK(uds_link_stop_within(3000) && !fake_on);
    return 0;
}

// loss, twice and damage come on top of what was measured
static void play(const char *what, Game g, uint32_t loss, uint32_t twice, uint32_t damage) {
    int pipes[4][2];
    pid_t pid[4];
    Report r, first = {0};
    fake_air();
    fake_like_consoles();
    air->loss_ppm = loss, air->twice_ppm = twice, air->damage_ppm = damage;
    game = g;
    fflush(stdout);
    for (int i = 0; i < g.players; i++) {
        CHECK(!pipe(pipes[i]));
        if (!(pid[i] = fork())) {
            int code = player(i, pipes[i][1]);
            fflush(stdout);
            _exit(code);
        }
        close(pipes[i][1]);
    }
    if (g.kill) {
        int st;
        CHECK(waitpid(pid[g.kill - 1], &st, 0) > 0 && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
        nap(40); // the radio notices a little later
        fake_vanish(g.kill - 1);
    }
    for (int i = 0; i < g.players; i++) {
        int st;
        bool gone = g.kill == i + 1 || g.quit == i + 1;
        if (!gone) CHECK(read(pipes[i][0], &r, sizeof r) == sizeof r, "console %d of \"%s\" said nothing", i, what);
        close(pipes[i][0]);
        if (g.kill != i + 1) CHECK(waitpid(pid[i], &st, 0) > 0 && WIFEXITED(st) && !WEXITSTATUS(st), "console %d of \"%s\"", i, what);
        if (gone) continue;
        if (!i) first = r;
        CHECK(r.hash == first.hash, "\"%s\": console %d has another game", what, i);
        // A frame of the console that left can still arrive after its place was given up: foreign, and rightly dropped.
        CHECK(damage ? r.u.foreign == 0 : r.u.bad + (g.quit || g.kill ? 0 : r.u.foreign) + r.u.box_full + r.u.refused == 0, "bad %u foreign %u box %u refused %u", r.u.bad, r.u.foreign, r.u.box_full, r.u.refused);
        CHECK(!!r.cpu == (g.kill || g.quit), "\"%s\": console %d, player left at %u", what, i, r.cpu);
        CHECK(r.stalls < 60, "\"%s\": %u frames of waiting; a lost node has to be reported", what, r.stalls);
        if (damage) CHECK(r.u.bad > 0);
        printf("  %-34s console %d: stalls %u, deepest rollback %u, replayed %u in 1000, frames out %u in %u, bad %u; a frame waits %u us, over 1 ms in %u%%; calls %u us each\n", what, i, r.stalls, r.depth, r.replayed,
               r.u.frames_out, r.u.frames_in, r.u.bad, r.waited, r.slow, r.u.call_us / (r.u.calls ? r.u.calls : 1));
        // On an Old 3DS the calls of a frame take 2 ms and more. The game must not wait for them.
        CHECK(r.waited < 600 && r.slow < 10, "\"%s\": console %d waits %u us a frame for the network, over 1 ms in %u%%", what, i, r.waited, r.slow);
        if (g.players == 4 && !i) CHECK(r.u.frames_out < (uint32_t)(g.frames + 700) * 3 + 300, "collected into one frame per node"); // else 9 a tick
    }
}

int main(int argc, char **argv) {
    const bool only_games = argc > 1 && !strcmp(argv[1], "games");
    const int n = argc > 1 && !strcmp(argv[1], "quick") ? 300 : 1200;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!only_games) {
        frames();
        beacons();
        mailbox();
        puts("uds: frames, beacons and mailbox ok");
        fake_air();
        alone();
        puts("uds: every state and failure ok");
    }
    play("New hosts Old", (Game){2, n, 0, 0, 1}, 0, 0, 0);
    play("Old hosts Old", (Game){2, n, 0, 0, 0}, 0, 0, 0);
    play("New hosts New, 2 Old", (Game){4, n, 0, 0, 2}, 0, 0, 0);
    play("Old hosts 3, more lost, some twice", (Game){4, n, 0, 0, 0}, 10000, 5000, 0);
    play("4 players, broken frames among them", (Game){4, n, 0, 0, 2}, 0, 0, 50000);
    play("3 players, one goes to HOME", (Game){3, n, 2, 0, 1}, 5000, 0, 0);
    play("3 players, one vanishes", (Game){3, n, 0, 3, 1}, 5000, 0, 0);
    puts("uds: all tests passed");
    return 0;
}

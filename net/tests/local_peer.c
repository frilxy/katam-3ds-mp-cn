/* Games over local wireless as the app plays them: ctr/source/net_real.c with
 * the relay of host.c, on the made-up air of ctr/test/uds_fake.c. Each console
 * is a process of its own.
 *   local_peer [seconds of play per game]      default 10 */
#include "../../ctr/source/app.h"
#include "../../ctr/source/net_if.h"
#include "../../ctr/source/pacing.h"
#include "../../ctr/source/savelist.h"
#include "../../ctr/source/console/uds_link.h"
#include "../../ctr/test/uds_fake.h"
#include "../../port/diag/diag.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL local_peer.c:%d console %d: %s   ", __LINE__, fake_me, #c); printf(__VA_ARGS__); printf("\n"); fflush(stdout); exit(1); } } while (0)

enum { MOST = 60 * 60, HASHES = MOST / 60 + 20 };
typedef struct { const char *name; int players, limit[4], quit, kill, host_quits, host_dies; uint32_t loss, delay, jitter; } Game;
typedef struct {
    char error[160];
    int slot;
    uint32_t hashes, frame, confirmed, stalls, rollbacks, replayed;
    int deepest;
    double sent;                /* frames on the air per frame of the game */
    uint8_t cpu;
    uint64_t hash[HASHES];      /* of every 60th frame, while no player was lost */
} Report;

/* What the consoles of one game know of each other. Nobody waits for a time: whoever is done plays on until all have looked. */
typedef struct { int looked, left, late_ms[4]; } Shared;     /* atomic */
static Shared *shared;
static int has_looked, measured[APP_PLAYERS], timed;

static Report rep;
static const Game *G;
static int seconds = 10;
static const uint8_t ROM[20] = { 1 }, BUILD[16] = { 2 };

/* ---- what net_real.c reports to the log ---- */
void diag_frame_begin(uint32_t f) { (void)f; }
void diag_frame_end(void) {}
void diag_timer_start(enum diag_timer t) { (void)t; }
void diag_timer_stop(enum diag_timer t) { (void)t; }
void diag_count(enum diag_counter c, int32_t v) { (void)c, (void)v; }
void diag_input(uint32_t f, const uint16_t keys[4], uint8_t mask) { (void)f, (void)keys, (void)mask; }
void diag_remote_input(uint32_t l, uint8_t s, uint32_t f, uint16_t k) { (void)l, (void)s, (void)f, (void)k; }
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) { (void)e, (void)a, (void)b, (void)text; }
void diag_step(enum diag_step k, uint32_t l, uint32_t f, int32_t v) { (void)k, (void)l, (void)f, (void)v; }
void diag_report(const char *reason) { (void)reason; }
void diag_hash(uint32_t f, uint64_t total, const uint32_t *r, int n)
{
    (void)r, (void)n;
    if (has_looked) return;     /* the others may be leaving */
    CHECK(f == 60 * rep.hashes, "hash of frame %u", f);
    if (rep.hashes < HASHES) rep.hash[rep.hashes++] = total;
}

uint64_t KatamStateHash(uint32_t *regions);
uint64_t KatamStateHash(uint32_t *regions) { memset(regions, 0, 12 * sizeof *regions); return app_state_hash(); }

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}
static uint64_t ms(void) { return now_us() / 1000; }
static void nap(int t) { usleep((useconds_t)t * 1000); }

static void poll_for(int t) { for (uint64_t end = ms() + (uint64_t)t; ms() < end; nap(5)) nif_poll(ms()); }

/* As the app does it: an Old 3DS (8) says 4. */
static int told(int limit) { return limit == 8 ? 4 : limit; }

static NifConnect config(NifWay way, uint32_t id, int limit)
{
    NifConnect c = { .way = way, .near_id = id, .max_rollback = (uint8_t)limit, .told_rollback = (uint8_t)told(limit) };
    snprintf(c.tag, sizeof c.tag, "P%d", fake_me);
    memcpy(c.rom_sha1, ROM, sizeof ROM);
    memcpy(c.build_id, BUILD, sizeof BUILD);
    return c;
}

/* Everything is given back, and quickly. */
static void all_free(int most_ms)
{
    uint64_t begun = ms();
    while (nif_closing()) { CHECK(ms() - begun < (uint64_t)most_ms, "still closing"); nap(2); nif_poll(ms()); }
    CHECK(uds_link_state() == UDS_OFF && !fake_on && calls.inits == calls.exits && nif_state() == NIF_OFF, "%d inits, %d exits", calls.inits, calls.exits);
}

static void plain(const char *e) { CHECK(e[0] && !strstr(e, "server") && !strstr(e, "address") && !strstr(e, "nline"), "\"%s\"", e); }

static uint32_t look_for(NifNearFit fit, int players)    /* the one game there is */
{
    NifNear near[NIF_NEAR_MAX];
    const char *why = nif_scan_start(ROM, BUILD);
    CHECK(!why, "%s", why);
    for (int i = 0; i < 3000; i++, nap(5)) {
        nif_poll(ms());
        int count = nif_scan_list(near);
        if (count == 1 && near[0].fit == fit && (!players || near[0].players == players)) {
            CHECK(near[0].id && !strcmp(near[0].tag, "P0"), "%s", near[0].tag);
            return near[0].id;
        }
    }
    CHECK(0, "no game of kind %d", fit);
    return 0;
}

/* ---- playing ---- */

static uint32_t sent_before;
static uint32_t sent_at_60;
static int host, checked_sends;
static void run(const uint16_t keys[APP_PLAYERS], uint8_t cpu, uint32_t flags)
{
    if (!(flags & APP_NO_AUDIO)) {      /* the new frame: the buttons for it are on the air already */
        UdsStats u = uds_link_stats();
        NifStats st;
        nif_stats(&st);
        /* While everyone is there: at the end somebody may have left a moment ago. After several stalls the
         * session may send less often on purpose, see input_due() in session.c. */
        if (cpu == (uint8_t)(0xF & ~((1 << G->players) - 1)) && st.frame < (uint32_t)seconds * 30 && st.stalls < 3) {
            CHECK(u.frames_out + u.not_now + u.box_full > sent_before, "the input waits: frame %u, refused %u", st.frame, u.refused);
            checked_sends++;
        }
    }
    app_run_frame(keys, cpu, flags | APP_NO_VIDEO);
}

/* What the host's save has unlocked: colours 0 to 7. Everyone wants one, the third player an extra one, the last player
 * one that is not there. */
static uint8_t treasures[NIF_TREASURES] = { [0] = 1, [20] = 0xFF };
static int wanted(int i) { return i == 3 ? 9 : i == 2 ? 23 : 2 * i + 1; }
static int colour_for(int i) { return i >= G->players || i == 3 ? NIF_OWN_COLOUR : wanted(i); }

/* How late this computer was at worst, on the way between the host and that player. 0 if it had nothing else to do. */
static int late(int player)
{
    int ms = __atomic_load_n(&shared->late_ms[0], __ATOMIC_RELAXED);
    return player ? ms + __atomic_load_n(&shared->late_ms[player], __ATOMIC_RELAXED) : ms;
}

/* The computer had so much else to do that times say nothing. What happens in the game has to be right all the same. */
static int busy(void)
{
    for (int i = 0; i < 4; i++)
        if (__atomic_load_n(&shared->late_ms[i], __ATOMIC_RELAXED) > 50) return 1;
    return 0;
}

/* Those who are there until the end. */
static int stayers(void) { return G->players - !!G->quit - !!G->kill; }

/* At the end, while everyone else is still there. */
static void look(const NifStats *st)
{
    snprintf(rep.error, sizeof rep.error, "%s", nif_last_error());
    if (nif_state() == NIF_ERROR) plain(rep.error);
    rep.frame = st->frame, rep.confirmed = st->confirmed, rep.stalls = st->stalls, rep.rollbacks = st->rollbacks;
    rep.replayed = st->replayed, rep.deepest = st->rollback_max, rep.cpu = st->cpu_mask;
    CHECK(!st->desyncs, "desync");
    if (nif_state() == NIF_PLAYING) {
        NifLobby all;
        nif_lobby(&all);
        for (int i = 0; i < G->players; i++) {
            const NifPlayer *p = &all.player[i];
            NifGone gone = i == G->quit - 1 ? NIF_LEFT : i == G->kill - 1 ? NIF_LOST : NIF_HERE;
            CHECK(p->present && p->tag[0] && (fake_me == i || p->gone == gone), "player %d: %d, not %d", i + 1, p->gone, gone);
            CHECK((p->gone != NIF_HERE) == (st->cpu_mask >> i & 1) && (p->gone == NIF_HERE || p->ping_ms == -1), "player %d", i + 1);
            CHECK(measured[i] || p->gone != NIF_HERE || st->frame < (uint32_t)seconds * 60, "player %d: no latency in the whole game", i + 1);
        }
    }
    CHECK(st->stalls >= 3 || checked_sends > seconds * 25, "%d frames looked at", checked_sends);
    has_looked = 1;
    if (st->frame >= (uint32_t)seconds * 60) __atomic_fetch_add(&shared->looked, 1, __ATOMIC_RELAXED);
}

static void play(int out)
{
    static const NifGame game = { run, app_state_size, app_state_save, app_state_load, app_state_hash };
    size_t size = app_sram_size();
    uint8_t *save = malloc(size), *sram = malloc(size);
    NifState was = NIF_OFF;
    NifStats st = { 0 };
    Pacer pacer;
    uint64_t next = now_us(), begun = ms(), done = 0;
    uint32_t rnd = (uint32_t)fake_me * 77773 + 5, held = 0;
    memset(save, 0xFF, size);
    CHECK(katam_save_finish_tutorial(save), "no save");
    host = fake_me == 0;
    uint32_t id = host ? 0 : look_for(NIF_NEAR_FITS, fake_me);      /* one after the other */
    if (!host) nif_scan_stop();
    NifConnect c = config(host ? NIF_LOCAL_HOST : NIF_LOCAL_JOIN, id, G->limit[fake_me]);
    CHECK(nif_connect(&c, ms()), "%s", nif_last_error());
    nif_set_colour((uint8_t)wanted(fake_me));       /* before there is a connection */
    if (host) nif_set_treasures(treasures);
    next = now_us();                    /* looking for the game took its time */
    for (;;) {
        next += PACE_VBLANK_US;
        uint64_t t = now_us();
        if (t < next) usleep((useconds_t)(next - t));
        int behind = (int)((now_us() - next) / 1000);
        if (behind > shared->late_ms[fake_me]) __atomic_store_n(&shared->late_ms[fake_me], behind, __ATOMIC_RELAXED);
        if (has_looked) {
            CHECK(ms() - done < 20000, "the others do not get to the end: %d of %d", shared->looked, stayers());
            if (__atomic_load_n(&shared->looked, __ATOMIC_RELAXED) == stayers()) break;
        }
        nif_poll(ms());
        NifState s = nif_state();
        CHECK(s == NIF_PLAYING || ms() - begun < 60000, "stuck in state %d, link %d", s, uds_link_state());
        if (s == NIF_ERROR) break;
        NifLobby l;
        nif_lobby(&l);
        int present = 0;
        for (int i = 0; i < APP_PLAYERS; i++) present += l.player[i].present;
        if (s == NIF_LOBBY) CHECK(l.local_slot == fake_me && l.leader_slot <= 0, "slot %d, leader %d", l.local_slot, l.leader_slot);
        int known = l.has_treasures && !memcmp(l.treasures, treasures, sizeof treasures);
        for (int i = 0; i < G->players; i++) known &= l.player[i].colour == colour_for(i);
        if (l.can_start && present == G->players && known) CHECK(nif_request_start(save, size), "no start");
        if (s == NIF_PLAYING && was != NIF_PLAYING) {
            NifStart start;
            char err[100];
            CHECK(nif_start_info(&start), "no start");
            for (int i = 0; i < APP_PLAYERS; i++)
                CHECK(start.max_rollback[i] == (i >= G->players ? 0 : G->limit[i] ? told(G->limit[i]) : NIF_ROLLBACK_MAX), "limit of %d: %d", i, start.max_rollback[i]);
            for (int i = 0; i < APP_PLAYERS; i++) CHECK(start.colour[i] == colour_for(i), "colour of %d: %d", i, start.colour[i]);
            memcpy(sram, start.save, size);
            AppInit in = { .sram = sram, .sram_size = size, .seed = start.seed, .player_mask = start.player_mask,
                           .local_slot = (uint8_t)start.local_slot, .online = true };
            rep.slot = start.local_slot;
            CHECK(app_init(&in, err, sizeof err), "%s", err);
            pacer_reset(&pacer);
        }
        was = s;
        if (s != NIF_PLAYING) continue;
        for (int k = pacer_step(&pacer, 1); k > 0; k--) {
            rnd = rnd * 1664525 + 1013904223;
            if (rnd >> 28 == 0) held = rnd >> 12 & APP_KEYS_MASK;
            UdsStats u = uds_link_stats();
            sent_before = u.frames_out + u.not_now + u.box_full;
            nif_advance((uint16_t)held, 0, &game);
            nif_stats(&st);
            pacer_set_speed(&pacer, st.speed_ppm);
        }
        uint32_t half = (uint32_t)seconds * 30;
        if (st.frame > 120 && st.frame < half) {
            NifLobby all;
            nif_lobby(&all);
            for (int i = 0; i < APP_PLAYERS; i++) {
                int ping = all.player[i].ping_ms;
                /* -1 until the first answer, which may be lost more than once. Never again after that, unless the player leaves:
                 * the leaver may be a few frames ahead of us. */
                int none = !measured[i] || i == G->quit - 1 || i == G->kill - 1;
                CHECK(i >= G->players ? ping == -1 : (none && ping == -1) || (i == 0 ? ping == 0 : ping >= 6 && (ping < 90 || busy())),
                      "player %d: %d ms, computer late by %d", i + 1, ping, late(i));
                measured[i] |= ping >= 0;
            }
            NifStats new;                   /* st is from before the last nif_poll() */
            nif_stats(&new);
            CHECK(new.ping_ms == all.player[fake_me].ping_ms, "%d ms", new.ping_ms);
        }
        if (st.frame == 60) sent_at_60 = uds_link_stats().frames_out;
        if (st.frame == half - 1) rep.sent = (uds_link_stats().frames_out - sent_at_60) / (double)(half - 61);
        if (st.frame >= half) {
            if (G->kill == fake_me + 1 || (host && G->host_dies)) raise(SIGKILL);
            if (G->quit == fake_me + 1 || (host && G->host_quits)) break;
        }
        if (!has_looked && st.frame >= (uint32_t)seconds * 60 + 180) look(&st), done = ms();
    }
    if (!has_looked) look(&st);
    /* The host goes last: with it the game is over. */
    if (host && !G->host_quits && nif_state() == NIF_PLAYING)
        for (uint64_t end = ms() + 20000; __atomic_load_n(&shared->left, __ATOMIC_RELAXED) < stayers() - 1; nap(5)) {
            CHECK(ms() < end, "not everybody leaves");
            nif_poll(ms());
        }
    uint64_t t = ms();
    nif_leave();
    CHECK(ms() - t < 10 + (uint64_t)late(0) + (uint64_t)late(fake_me), "leaving took %d ms", (int)(ms() - t));
    all_free(400 + late(fake_me));
    if (st.frame >= (uint32_t)seconds * 60) __atomic_fetch_add(&shared->left, 1, __ATOMIC_RELAXED);
    free(save);
    free(sram);
    CHECK(write(out, &rep, sizeof rep) == sizeof rep, "pipe");
}

static void game(const Game *g)
{
    int pipes[4][2];
    pid_t pid[4];
    static Report r[4];
    G = g;
    if (!shared) shared = mmap(NULL, sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    CHECK(shared != MAP_FAILED, "no memory");
    memset(shared, 0, sizeof *shared);
    fake_air();
    air->loss_ppm = g->loss, air->delay_us = g->delay, air->jitter_us = g->jitter;
    fflush(stdout);
    for (int i = 0; i < g->players; i++) {
        CHECK(!pipe(pipes[i]), "pipe");
        if (!(pid[i] = fork())) {
            fake_me = i;
            play(pipes[i][1]);
            exit(0);
        }
        close(pipes[i][1]);
    }
    int dead = g->host_dies ? 1 : g->kill;
    if (dead) {
        int st;
        CHECK(waitpid(pid[dead - 1], &st, 0) > 0 && WIFSIGNALED(st), "not killed");
        nap(40);
        fake_vanish(dead - 1);
    }
    for (int i = 0; i < g->players; i++) {
        int st;
        if (dead == i + 1) { close(pipes[i][0]); continue; }
        size_t got = 0;
        for (ssize_t n; got < sizeof *r && (n = read(pipes[i][0], (char *)&r[i] + got, sizeof *r - got)) > 0;) got += (size_t)n;
        close(pipes[i][0]);
        CHECK(waitpid(pid[i], &st, 0) > 0 && WIFEXITED(st) && !WEXITSTATUS(st) && got == sizeof *r, "\"%s\": console %d", g->name, i);
    }
    printf("%-32s", g->name);
    int ended = g->host_quits || g->host_dies, first = -1;
    for (int i = 0; i < g->players; i++) {
        if (dead == i + 1 || g->quit == i + 1) continue;
        if (first < 0) first = i;
        printf(" | %u frames, %u stalls, %.1f avg, %d deepest", r[i].frame, r[i].stalls, r[i].rollbacks ? (double)r[i].replayed / r[i].rollbacks : 0, r[i].deepest);
        uint32_t both = r[i].hashes < r[first].hashes ? r[i].hashes : r[first].hashes;
        CHECK(busy() || r[i].stalls >= 3 || (r[i].sent > 0.98 && r[i].sent < 1.15 * (i ? 1 : g->players - 1)), "%.2f frames sent per frame", r[i].sent);
        CHECK(both >= (uint32_t)seconds / 2 - 1, "only %u hashes", both);
        for (uint32_t h = 0; h < both; h++) CHECK(r[i].hash[h] == r[first].hash[h], "\"%s\": console %d differs at frame %u", g->name, i, 60 * h);
        if (ended && i) CHECK(strstr(r[i].error, g->host_dies ? "The host is gone" : "The host ended the game"), "\"%s\"", r[i].error);
        if (ended) continue;
        CHECK(!r[i].error[0], "\"%s\"", r[i].error);
        CHECK(r[i].frame >= (uint32_t)seconds * 60 && (r[i].stalls < 60 || busy()), "%u stalls: a lost console has to be reported", r[i].stalls);
    }
    if (busy()) printf(" | computer too busy, times not checked");
    timed += !busy();
    printf("\n");
    fflush(stdout);
}

/* ---- without a game ---- */

static void in_child(int me, void (*what)(void), pid_t *pid)
{
    fflush(stdout);
    if ((*pid = fork())) return;
    fake_me = me;
    what();
    exit(0);
}
static void ends_well(pid_t pid)
{
    int st;
    CHECK(waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && !WEXITSTATUS(st), "a console failed");
}

static void hosts_for_a_while(void)
{
    NifConnect c = config(NIF_LOCAL_HOST, 0, 4);
    CHECK(nif_connect(&c, ms()), "%s", nif_last_error());
    poll_for(6000);
    CHECK(nif_state() == NIF_LOBBY, "state %d", nif_state());
    nif_leave();
    all_free(400);
}
static void joins(void)
{
    uint32_t id = look_for(NIF_NEAR_FITS, fake_me);
    nif_scan_stop();
    NifConnect c = config(NIF_LOCAL_JOIN, id, 0);
    CHECK(nif_connect(&c, ms()), "%s", nif_last_error());
    while (nif_state() != NIF_ERROR) poll_for(10);
    CHECK(strstr(nif_last_error(), "The host ended the game"), "\"%s\"", nif_last_error());
    nif_leave();
    all_free(400);
}
static void looks(void)      /* also at a game that is full, and with another ROM or build */
{
    static const uint8_t other[20] = { 9 };
    NifNear near[NIF_NEAR_MAX];
    look_for(NIF_NEAR_FULL, 4);
    for (int k = 0; k < 2; k++) {
        nif_scan_stop();
        CHECK(!nif_scan_start(k ? ROM : other, k ? other : BUILD), "no scan");
        int count;
        while ((count = nif_scan_list(near)) < 1) poll_for(5);
        CHECK(near[0].fit == (k ? NIF_NEAR_BUILD : NIF_NEAR_ROM), "fit %d", near[0].fit);
    }
    nif_scan_stop();
    all_free(3000);
}

static void changes_its_mind(void)
{
    NifNear near[NIF_NEAR_MAX];
    CHECK(!nif_local_missing(), "missing");
    /* A game that is gone, wireless switched off, and what comes after that. */
    NifConnect c = config(NIF_LOCAL_JOIN, 12345, 0);
    CHECK(!nif_connect(&c, ms()) && nif_state() == NIF_ERROR, "joined nothing");
    plain(nif_last_error());
    nif_leave();
    all_free(400);
    trouble.init = -5;
    c = config(NIF_LOCAL_HOST, 0, 0);
    CHECK(nif_connect(&c, ms()), "%s", nif_last_error());
    poll_for(300);
    CHECK(nif_state() == NIF_ERROR && strstr(nif_last_error(), "switched on"), "\"%s\"", nif_last_error());
    nif_leave();
    trouble.init = 0;
    calls.inits = calls.exits = 0;
    all_free(400);
    trouble.scan = -5;
    CHECK(!nif_scan_start(ROM, BUILD), "no scan");
    const char *news = NULL;
    for (int i = 0; i < 1000 && !news; i++) poll_for(5), news = nif_notice();
    CHECK(news && strstr(news, "look for games"), "nobody is told");
    trouble.scan = 0;
    poll_for(4000);     /* tries again by itself */
    CHECK(uds_link_state() == UDS_SCANNING && nif_scan_list(near) == 0 && !nif_notice(), "state %d", uds_link_state());
    nif_scan_stop();
    all_free(3000);
    uint32_t r = 5;
    for (int i = 0; i < 120; i++) {
        r = r * 1664525 + 1013904223;
        int k = r >> 28 & 3;
        if (k < 2) { nif_leave(); CHECK(!nif_scan_start(ROM, BUILD), "no scan"); }
        if (k == 2) {
            nif_scan_stop();
            c = config(NIF_LOCAL_HOST, 0, 0);
            CHECK(nif_connect(&c, ms()), "%s", nif_last_error());
        }
        if (k == 3) nif_leave(), nif_scan_stop();
        poll_for((int)(r >> 20 & 63));
        if (i % 8) continue;
        nif_scan_stop();
        nif_leave();
        nif_leave();    /* this one waits */
        all_free(1);
    }
}

int main(int argc, char **argv)
{
    pid_t pid[5];
    if (argc > 1) seconds = atoi(argv[1]);
    CHECK(seconds >= 4 && seconds * 60 <= MOST, "seconds");
    fake_air();
    in_child(0, changes_its_mind, &pid[0]);
    ends_well(pid[0]);
    fake_air();
    in_child(0, hosts_for_a_while, &pid[0]);
    for (int i = 1; i < 4; i++) in_child(i, joins, &pid[i]);
    in_child(4, looks, &pid[4]);
    for (int i = 0; i < 5; i++) ends_well(pid[i]);
    printf("looking, joining, a full game, another ROM and build, changing one's mind: ok\n");
    static const Game games[] = {
        { .name = "New hosts New", .players = 2, .loss = 10000, .delay = 3000, .jitter = 2000 },
        { .name = "Old hosts New", .players = 2, .limit = { 8 }, .loss = 10000, .delay = 3000, .jitter = 2000 },
        { .name = "New hosts New, 2 Old", .players = 4, .limit = { 0, 0, 8, 8 }, .loss = 10000, .delay = 3000, .jitter = 2000 },
        { .name = "Old hosts 3 Old, 5% loss", .players = 4, .limit = { 8, 8, 8, 8 }, .loss = 50000, .delay = 3000, .jitter = 2000 },
        { .name = "a player leaves", .players = 3, .limit = { 0, 8, 0 }, .quit = 2, .loss = 10000, .delay = 3000, .jitter = 2000 },
        { .name = "a player vanishes", .players = 3, .kill = 3, .loss = 10000, .delay = 3000, .jitter = 2000 },
        { .name = "the host leaves", .players = 3, .host_quits = 1, .loss = 10000, .delay = 3000, .jitter = 2000 },
        { .name = "the host vanishes", .players = 2, .host_dies = 1, .loss = 10000, .delay = 3000, .jitter = 2000 },
    };
    for (unsigned i = 0; i < sizeof games / sizeof *games; i++) game(&games[i]);
    printf("local_peer: ok, times checked in %d of %d games\n", timed, (int)(sizeof games / sizeof *games));
    return 0;
}

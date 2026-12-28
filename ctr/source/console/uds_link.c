#include "uds_link.h"
#include "uds_sys.h"
#include <stdio.h>
#include <string.h>

enum { KIND_GAME = 1, KIND_MEASURE = 2 };
enum { NODES = 4, SCAN_PAUSE_MS = 700, SCANS_FAILED = 3, MISSED = 3, CONNECT_TRIES = 3, FETCH_ERRORS = 60, FRAMES_AT_ONCE = 32 };

typedef enum { WANT_STOP, WANT_SCAN, WANT_HOST, WANT_JOIN } Want;
typedef struct {
    uint32_t id;
    UsysNet net;
    UdsInfo info;
    int missed;
} Known;

// Shared with the thread, under the lock.
static struct {
    Want want;
    uint32_t turn;   // counts what was asked for. The thread tells nothing about an earlier turn
    bool running;    // the thread will still see a new wish
    UdsState state;
    char error[160];
    uint8_t info[UDS_INFO_BYTES];
    UsysNet join;
    bool open;       // the network is there, for the main thread
    bool looked;
    int known_count;
    Known known[UDS_GAMES_MAX];
    uint32_t took_us, scans;
    bool held; // main thread only
} s;

static bool thread_there; // not joined yet
static uint8_t kind = KIND_GAME;

// Of the thread that sends and receives.
static struct {
    bool host, status_due, seen_host, lost;
    uint16_t mask;
    uint8_t info[UDS_INFO_BYTES] __attribute__((aligned(4))), info_sent[UDS_INFO_BYTES]; // the system copies whole words
    bool block, blocked;
    unsigned errors;
    UdsUnpack in;
    uint16_t in_from;
    struct { uint16_t to; UdsFrame f; } out[NODES - 1];
    UdsEvent event[8];
    unsigned event_w, event_r;
    UdsStats stats;
} l;
static UdsBox to_relay, to_client;

static void say(char *out, size_t size, const char *text, UsysResult rc) { snprintf(out, size, "%s (%08lX)", text, (unsigned long)(uint32_t)rc); }

// --- The thread -----------------------------------------------------------------

typedef struct {
    Want want;
    uint32_t turn;
} Turn;

static Turn turn_now(void) {
    usys_lock();
    Turn t = {s.want, s.turn};
    usys_unlock();
    return t;
}

static bool tell(uint32_t turn, UdsState state, const char *text, UsysResult rc) { // false: something else is wanted by now
    usys_lock();
    bool same = turn == s.turn;
    if (same) {
        s.state = state;
        if (state == UDS_ERROR) say(s.error, sizeof s.error, text, rc);
        s.open = state == UDS_HOSTING || state == UDS_JOINED;
    }
    usys_unlock();
    return same;
}

static void wait_turn(uint32_t turn, uint32_t ms) { // until something else is wanted, or so long
    uint32_t begun = usys_ms(), gone;
    while (turn_now().turn == turn && (gone = usys_ms() - begun) < ms) usys_wait(ms - gone);
}

static void took(uint64_t since) {
    uint32_t us = (uint32_t)((double)(usys_ticks() - since) / usys_ticks_per_us);
    usys_lock();
    s.took_us = us;
    usys_unlock();
}

static UsysNet found[UDS_GAMES_MAX]; // of the thread

static void merge(uint32_t turn, int n) {
    usys_lock();
    if (turn != s.turn) {
        usys_unlock();
        return;
    }
    for (int i = 0; i < s.known_count; i++) s.known[i].missed++;
    for (int k = 0; k < n; k++) {
        UdsInfo info;
        int i = 0;
        if (!uds_info_read(found[k].appdata, found[k].appdata_len, &info)) continue;
        while (i < s.known_count && s.known[i].id != found[k].id) i++;
        if (i == UDS_GAMES_MAX) continue;
        if (i == s.known_count) s.known_count++;
        s.known[i] = (Known){found[k].id, found[k], info, 0};
    }
    int kept = 0; // a beacon may be missed now and then
    for (int i = 0; i < s.known_count; i++)
        if (s.known[i].missed < MISSED) {
            if (kept != i) s.known[kept] = s.known[i];
            kept++;
        }
    s.known_count = kept;
    s.looked = true;
    s.scans++;
    usys_unlock();
}

static void work(void) {
    enum { NONE, HOST, CLIENT } net = NONE;
    bool on = false;
    int failed = 0;
    for (;;) {
        Turn t = turn_now();
        UsysResult rc = 0;
        if (net != NONE) usys_close(net == HOST), net = NONE; // each wish begins without a network
        if (t.want == WANT_STOP) {
            if (on) usys_exit(), on = false;
            usys_lock();
            bool over = s.turn == t.turn;
            if (over) s.running = false;
            usys_unlock();
            if (over) return;
            continue;
        }
        if (!on) {
            uint64_t begun = usys_ticks();
            rc = usys_init();
            took(begun);
            on = rc >= 0;
            failed = 0;
            if (!on) {
                tell(t.turn, UDS_ERROR, "Can't use local wireless. Is wireless switched on?", rc);
                wait_turn(t.turn, UINT32_MAX);
                continue;
            }
        }
        if (t.want == WANT_SCAN) {
            int n = 0;
            if (!tell(t.turn, UDS_SCANNING, NULL, 0)) continue;
            uint64_t begun = usys_ticks();
            rc = usys_scan(kind, found, UDS_GAMES_MAX, &n);
            took(begun);
            failed = rc < 0 ? failed + 1 : 0;
            if (failed >= SCANS_FAILED) {
                failed = 0;
                tell(t.turn, UDS_ERROR, "Can't look for games. Try again.", rc);
                wait_turn(t.turn, UINT32_MAX);
                continue;
            }
            if (rc >= 0) merge(t.turn, n);
            wait_turn(t.turn, SCAN_PAUSE_MS);
            continue;
        }
        if (t.want == WANT_HOST) {
            uint8_t info[UDS_INFO_BYTES] __attribute__((aligned(4)));
            usys_lock();
            memcpy(info, s.info, sizeof info);
            usys_unlock();
            uint64_t begun = usys_ticks();
            rc = usys_create(kind, NODES, info, sizeof info);
            took(begun);
            if (rc >= 0) net = HOST;
            if (rc >= 0) tell(t.turn, UDS_HOSTING, NULL, 0);
            else tell(t.turn, UDS_ERROR, "Can't open the game. Try again.", rc);
        } else {
            static UsysNet to;
            usys_lock();
            to = s.join;
            usys_unlock();
            if (!tell(t.turn, UDS_CONNECTING, NULL, 0)) continue;
            rc = -1;
            for (int i = 0; i < CONNECT_TRIES && rc < 0 && turn_now().turn == t.turn; i++) {
                if (i) wait_turn(t.turn, 300);
                uint64_t begun = usys_ticks();
                rc = usys_connect(&to);
                took(begun);
            }
            if (rc >= 0) net = CLIENT;
            if (rc >= 0) tell(t.turn, UDS_JOINED, NULL, 0);
            else tell(t.turn, UDS_ERROR, "Can't reach the host. Move closer and try again.", rc);
        }
        wait_turn(t.turn, UINT32_MAX);
    }
}

// --- What is wanted --------------------------------------------------------------

static void fail(const char *why) {
    usys_lock();
    s.state = UDS_ERROR;
    snprintf(s.error, sizeof s.error, "%s", why);
    usys_unlock();
}

static bool ask(Want want, UdsState state) {
    memset(&l, 0, sizeof l); // the network of before is over for this thread
    l.status_due = true;
    l.host = want == WANT_HOST;
    uds_box_clear(&to_relay), uds_box_clear(&to_client);
    usys_lock();
    s.open = false;
    s.want = want;
    s.turn++;
    s.state = state;
    if (want == WANT_SCAN) s.looked = false, s.known_count = 0;
    bool running = s.running;
    usys_unlock();
    if (running) {
        usys_wake();
        return true;
    }
    if (thread_there && usys_join(0, 1000)) thread_there = false; // it has nothing left to do but return
    const char *why = thread_there ? "Still disconnecting. Try again." : usys_prepare();
    if (!why) {
        s.running = thread_there = true;
        if (usys_thread(0, work, false)) return true;
        s.running = thread_there = false;
        why = "Not enough memory. Restart the console.";
    }
    fail(why);
    return false;
}

bool uds_link_scan(void) { return ask(WANT_SCAN, UDS_STARTING); }

bool uds_link_host(const UdsInfo *info) {
    usys_lock();
    uds_info_write(info, s.info);
    usys_unlock();
    bool ok = ask(WANT_HOST, UDS_STARTING);
    uds_info_write(info, l.info);
    memcpy(l.info_sent, l.info, sizeof l.info);
    return ok;
}

bool uds_link_join(uint32_t id) {
    bool there = false;
    usys_lock();
    for (int i = 0; i < s.known_count; i++)
        if (s.known[i].id == id) s.join = s.known[i].net, there = true;
    usys_unlock();
    if (there) return ask(WANT_JOIN, UDS_CONNECTING);
    fail("That game is gone.");
    return false;
}

// The thread ends as soon as it has seen that nothing is wanted. True: the hardware is free.
static bool ended(uint32_t ms) {
    usys_lock();
    bool over = s.want == WANT_STOP && !s.running;
    usys_unlock();
    if (thread_there && (over || ms) && usys_join(0, ms)) thread_there = false;
    if (thread_there) return false;
    usys_lock();
    over = s.want == WANT_STOP && !s.running;
    if (over) s.state = UDS_OFF;
    usys_unlock();
    return over;
}

void uds_link_stop(void) {
    usys_lock();
    if (s.want != WANT_STOP) s.turn++;
    s.want = WANT_STOP;
    s.open = false;
    if (s.running) s.state = UDS_ENDING;
    usys_unlock();
    if (thread_there) usys_wake();
    ended(0);
}

bool uds_link_stop_within(uint32_t ms) {
    uds_link_stop();
    return ended(ms);
}

void uds_link_cut(bool closing) {
    if (closing || !s.held) uds_link_stop_within(3000);
}
void uds_link_hold(bool on) { s.held = on; }

// --- State ------------------------------------------------------------------------

UdsState uds_link_state(void) {
    usys_lock();
    UdsState now = s.state;
    usys_unlock();
    return now;
}

const char *uds_link_error(void) { return uds_link_state() == UDS_ERROR ? s.error : ""; }

int uds_link_games(UdsGame *out, int max) {
    usys_lock();
    int n = s.looked ? 0 : -1;
    for (int i = 0; s.looked && i < s.known_count && n < max; i++) out[n++] = (UdsGame){s.known[i].id, s.known[i].info};
    usys_unlock();
    return n;
}

UdsStats uds_link_stats(void) { return l.stats; }
uint32_t uds_link_took_us(void) {
    usys_lock();
    uint32_t us = s.took_us;
    usys_unlock();
    return us;
}
uint32_t uds_link_scans(void) {
    usys_lock();
    uint32_t n = s.scans;
    usys_unlock();
    return n;
}
void uds_link_measuring(bool on) { kind = on ? KIND_MEASURE : KIND_GAME; }

static void event(UdsEventKind k, uint16_t node) {
    enum { N = sizeof l.event / sizeof l.event[0] };
    if (l.event_w - l.event_r == N) l.event_r++; // nobody asks for them
    l.event[l.event_w++ % N] = (UdsEvent){k, node};
}

bool uds_link_event(UdsEvent *out) {
    if (l.event_w == l.event_r) return false;
    *out = l.event[l.event_r++ % (sizeof l.event / sizeof l.event[0])];
    return true;
}

// Only the thread that polls changes this, and it is the one that sends, so no lock is held during the calls.
static bool is_open(void) {
    usys_lock();
    bool open = s.open;
    usys_unlock();
    return open;
}

static void lost(const char *why) {
    if (l.lost) return;
    l.lost = true; // what has arrived already can still be fetched
    fail(why);
    event(UDS_ENDED, 1);
}

static void look_at_status(void) {
    UsysStatus now;
    l.status_due = false;
    if (usys_status(&now) < 0) {
        l.status_due = true;
        return;
    }
    if (l.host) {
        uint16_t others = now.mask & 0xFFFE, gone = l.mask & ~others, come = others & ~l.mask;
        for (int i = 1; i < 16; i++) {
            if (gone >> i & 1) event(UDS_NODE_LOST, (uint16_t)(i + 1));
            if (come >> i & 1) event(UDS_NODE_JOINED, (uint16_t)(i + 1));
        }
        for (int i = 0; i < NODES - 1; i++)
            if (l.out[i].to && !(others >> (l.out[i].to - 1) & 1)) l.out[i].to = 0, l.out[i].f.len = 0;
        l.mask = others;
        if (now.status == USYS_ST_NONE) lost("Lost the wireless connection.");
    } else {
        bool there = now.status != USYS_ST_NONE && (now.mask & 1);
        if (there) l.seen_host = true;
        else if (l.seen_host) lost("The host is gone or too far away.");
        else l.status_due = true; // the first news may come a little later
    }
}

void uds_link_poll(void) {
    ended(0);
    if (!is_open() || l.lost) return;
    if (usys_status_changed() || l.status_due) look_at_status();
    if (!l.host || l.lost) return;
    if (memcmp(l.info, l.info_sent, sizeof l.info)) {
        if (usys_appdata(l.info, sizeof l.info) >= 0) memcpy(l.info_sent, l.info, sizeof l.info);
    }
    if (l.block != l.blocked && usys_block(l.block) >= 0) l.blocked = l.block;
    uds_relay_flush();
}

void uds_link_info(const UdsInfo *info) { uds_info_write(info, l.info); }
void uds_link_block(bool block) { l.block = block; }

// --- Packets ------------------------------------------------------------------------

static void send_frame(uint16_t to, const UdsFrame *f) {
    UsysResult rc = usys_send(to, f->data, f->len);
    if (rc < 0) l.stats.refused++;
    else if (rc == USYS_NOT_NOW) l.stats.not_now++;
    else l.stats.frames_out++;
}

static size_t radio(uint16_t *from, uint8_t *buf, size_t cap) {
    size_t n;
    for (int i = 0; i < FRAMES_AT_ONCE; i++) {
        if ((n = uds_unpack(&l.in, buf, cap)) > 0) {
            *from = l.in_from;
            return n;
        }
        if (usys_pull(l.in.data, sizeof l.in.data, &n, from) < 0) {
            l.stats.refused++;
            l.in.len = l.in.at = 0;
            if (++l.errors == FETCH_ERRORS) lost("Lost the wireless connection.");
            return 0;
        }
        l.errors = 0;
        if (!n) {
            l.in.len = l.in.at = 0;
            return 0;
        }
        l.stats.frames_in++;
        l.in_from = *from;
        bool known;
        if (l.host) {
            known = *from >= 2 && *from <= 16;
            if (known && !(l.mask >> (*from - 1) & 1)) { // new, and quicker than the news about it? Or gone already
                look_at_status();
                known = l.mask >> (*from - 1) & 1;
            }
        } else known = *from == UDS_HOST_NODE;
        if (!known) l.stats.foreign++, l.in.len = l.in.at = 0;
        else if (!uds_unpack_begin(&l.in, n)) l.stats.bad++;
    }
    return 0;
}

static void client_send(void *self, const uint8_t *data, size_t len) {
    static UdsFrame f;
    (void)self;
    f.len = 0;
    if (!l.host && !l.lost && is_open() && uds_pack(&f, data, len)) send_frame(UDS_HOST_NODE, &f);
}

static size_t client_recv(void *self, uint8_t *buf, size_t cap) {
    uint16_t from;
    (void)self;
    return !l.host && is_open() ? radio(&from, buf, cap) : 0;
}

static void own_send(void *self, const uint8_t *data, size_t len) {
    (void)self;
    if (!uds_box_put(&to_relay, data, len)) __atomic_fetch_add(&l.stats.box_full, 1, __ATOMIC_RELAXED);
}

static size_t own_recv(void *self, uint8_t *buf, size_t cap) {
    (void)self;
    return uds_box_take(&to_client, buf, cap);
}

static void no_close(void *self) { (void)self; }

kn_transport uds_client(void) { return (kn_transport){client_send, client_recv, no_close, NULL}; }
kn_transport uds_host(void) { return (kn_transport){own_send, own_recv, no_close, NULL}; }

size_t uds_relay_recv(uint64_t *addr, uint8_t *buf, size_t cap) {
    uint16_t from = UDS_HOST_NODE;
    if (!l.host) return 0;
    size_t n = uds_box_take(&to_relay, buf, cap);
    if (!n && is_open()) n = radio(&from, buf, cap);
    *addr = from;
    return n;
}

static void flush(int i) {
    if (l.out[i].f.len) send_frame(l.out[i].to, &l.out[i].f);
    l.out[i].f.len = 0;
}

void uds_relay_send(void *user, uint64_t addr, const uint8_t *data, size_t len) {
    (void)user;
    if (!l.host) return;
    if (addr == UDS_HOST_NODE) {
        if (!uds_box_put(&to_client, data, len)) __atomic_fetch_add(&l.stats.box_full, 1, __ATOMIC_RELAXED);
        return;
    }
    if (addr < 2 || addr > 16 || !(l.mask >> (addr - 1) & 1) || l.lost || !is_open()) return;
    int i = 0;
    while (i < NODES - 1 && l.out[i].to != addr) i++;
    if (i == NODES - 1) {
        for (i = 0; i < NODES - 1 && l.out[i].to; i++) {}
        if (i == NODES - 1) return; // cannot be: the network holds no more
        l.out[i].to = (uint16_t)addr;
    }
    if (uds_pack(&l.out[i].f, data, len)) return;
    flush(i); // full
    uds_pack(&l.out[i].f, data, len);
}

void uds_relay_flush(void) {
    if (!l.host || l.lost || !is_open()) return;
    for (int i = 0; i < NODES - 1; i++) flush(i);
}

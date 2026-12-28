#include "uds_measure.h"
#include "uds_link.h"
#include "uds_sys.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MEASURE_SHORT
#define MEASURE_SHORT 1 // tests run it this many times faster
#endif
enum { MAGIC = 0xA5, SEQ_MAX = 8192, FIND_MS = 90000 / MEASURE_SHORT, SILENT_MS = 12000 / MEASURE_SHORT, AGAIN_MS = 40000 / MEASURE_SHORT, DRAIN = 20, DEED_MS = 25000 / MEASURE_SHORT };
enum { K_SYNC, K_DATA, K_ECHO };
enum { CALL = 50, AIR = 100 }; // steps of the tables: 5 us for calls, up to 10 ms; 100 us for what is on the way, up to 200 ms
enum { WORK_US = 5000, ALONE = 60 }; // the work beside the thread, and how many refreshes of it alone

// --- Numbers ----------------------------------------------------------------------

typedef struct { // equal steps, and everything above them
    uint32_t n, worst;
    double sum;
    uint16_t bin[2048];
} Hist;
typedef struct { uint32_t n; float avg, p50, p99, worst; } Sum; // microseconds

static void add(Hist *h, uint32_t v, uint32_t step) {
    uint32_t b = v / step;
    if (b > 2047) b = 2047;
    if (h->bin[b] < 65535) h->bin[b]++;
    h->n++, h->sum += v;
    if (v > h->worst) h->worst = v;
}

static float part(const Hist *h, uint32_t step, double p) {
    uint32_t want = (uint32_t)(h->n * p), seen = 0;
    for (int b = 0; b < 2047; b++)
        if ((seen += h->bin[b]) > want) {
            float top = (float)((uint32_t)(b + 1) * step);
            return top < (float)h->worst ? top : (float)h->worst;
        }
    return (float)h->worst;
}

static Sum sum_of(const Hist *h, uint32_t step, float scale) {
    if (!h->n) return (Sum){0};
    return (Sum){h->n, (float)(h->sum / h->n) * scale, part(h, step, 0.5) * scale, part(h, step, 0.99) * scale, (float)h->worst * scale};
}

typedef struct {
    uint32_t sent, not_now, refused;
    uint32_t got, twice, late;
    Sum gap, trip;                 // between two arrivals; there and back
    Sum send, empty, full, frame;  // calls into the system, and all of them in one refresh
    Sum begin;                     // from asking the thread to send until it begins the call
    Sum alone, beside;             // the same work without and with a thread that sends and fetches beside it
    uint32_t note[4];
} Result;

typedef struct {
    uint8_t magic, kind, step, answer;
    uint32_t seq, sent_us, echo_us;
} Head;
typedef struct {
    Head head;
    Result last; // of the step before
} Sync;

static struct Measure {
    const MeasureHost *h;
    bool host, over;
    const char *why;
    uint16_t peer;     // 0: not there
    bool lost;         // the system said that the other one is gone
    uint32_t lost_ms;  // from the last thing that arrived
    // the step
    int at, peer_at;
    bool running, threaded, quit; // quit: atomic
    bool apart;        // the thread sends too, as in a game (uds_link.c), and answers nothing
    int to_send;       // atomic
    uint64_t asked;    // atomic: when
    Result mine, theirs, kept, coming;
    uint32_t seq, highest;
    bool any;
    uint8_t seen[SEQ_MAX / 8];
    uint32_t arrived_us, arrived_ms, echo_us;
    double used;       // us in calls during this refresh
    Hist gap, trip, send, empty, full, frame, alone, beside, begin; // calls and work in tenths of a microsecond
    uint8_t in[UDS_FRAME_MAX + 2] __attribute__((aligned(4))), out[UDS_FRAME_MAX + 2] __attribute__((aligned(4))); // the system copies whole words
    int percent;
    char text[200];
    uint32_t look_n, look_worst;
    double look_sum;
    uint32_t looks;
} *m;

static char lines[MEASURE_LINES][150], verdict[256];
static int line_count;
int uds_measure_line_count(void) { return line_count; }
const char *uds_measure_line(int i) { return i >= 0 && i < line_count ? lines[i] : ""; }
const char *uds_measure_verdict(void) { return verdict; }

static void __attribute__((format(printf, 1, 2))) say(const char *fmt, ...) {
    char s[sizeof lines[0]];
    va_list a;
    va_start(a, fmt);
    vsnprintf(s, sizeof s, fmt, a);
    va_end(a);
    m->h->write(s);
    if (line_count < MEASURE_LINES) memcpy(lines[line_count++], s, sizeof s);
}

static void __attribute__((format(printf, 1, 2))) show(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(m->text, sizeof m->text, fmt, a);
    va_end(a);
}

// --- One refresh --------------------------------------------------------------------

static bool stop(const char *why) {
    m->over = true;
    if (!m->why) m->why = why;
    return false;
}

static uint32_t now_us(void) { return (uint32_t)(uint64_t)((double)usys_ticks() / usys_ticks_per_us); }
static bool on_air(void) {
    UdsState s = uds_link_state();
    return s == UDS_HOSTING || s == UDS_JOINED;
}

static bool tick(void) {
    UdsEvent e;
    if (m->over) return false;
    if (!m->h->frame(m->text, m->percent)) return stop("Cancelled.");
    uds_link_poll();
    while (uds_link_event(&e)) {
        if (e.kind == UDS_NODE_JOINED && !m->peer) m->peer = e.node, m->lost = false;
        else if (e.kind == UDS_ENDED || (e.kind == UDS_NODE_LOST && e.node == m->peer)) {
            m->peer = 0, m->lost = true;
            m->lost_ms = usys_ms() - m->arrived_ms;
        }
    }
    uint32_t scans = uds_link_scans();
    if (scans != m->looks && uds_link_state() == UDS_SCANNING) {
        uint32_t us = uds_link_took_us();
        m->looks = scans, m->look_n++, m->look_sum += us;
        if (us > m->look_worst) m->look_worst = us;
    }
    return true;
}

static uint32_t tenths(uint64_t from) { return (uint32_t)((double)(usys_ticks() - from) * 10 / usys_ticks_per_us); }

static void transmit(const void *data, size_t len, bool count) {
    if (!m->peer) return;
    uint64_t t = usys_ticks();
    UsysResult rc = usys_send(m->peer, data, len);
    uint32_t took = tenths(t);
    if (!count) return;
    add(&m->send, took, CALL);
    m->used += took;
    m->mine.sent++;
    if (rc == USYS_NOT_NOW) m->mine.not_now++;
    else if (rc < 0) m->mine.refused++;
}

static void sync_out(bool answer) {
    Sync s = {{MAGIC, K_SYNC, (uint8_t)m->at, answer, 0, 0, 0}, m->kept};
    transmit(&s, sizeof s, false);
}

static void data_in(const Head *d, uint32_t now) {
    if (d->seq >= SEQ_MAX) return;
    if (m->any) add(&m->gap, now - m->arrived_us, AIR);
    m->arrived_us = now;
    if (m->seen[d->seq / 8] >> (d->seq % 8) & 1) {
        m->mine.twice++;
        return;
    }
    m->seen[d->seq / 8] |= (uint8_t)(1 << (d->seq % 8));
    m->mine.got++;
    if (m->any && d->seq < m->highest) m->mine.late++;
    else m->highest = d->seq, m->echo_us = d->sent_us;
    m->any = true;
}

// Everything that waits. In the step with the thread only the thread calls it.
static void fetch(void) {
    for (int i = 0; i < 128 && on_air(); i++) {
        size_t len;
        uint16_t from;
        Head d;
        uint64_t t = usys_ticks();
        UsysResult rc = usys_pull(m->in, UDS_FRAME_MAX, &len, &from);
        uint32_t took = tenths(t), now = now_us();
        if (rc < 0) return;
        add(len ? &m->full : &m->empty, took, CALL);
        if (!m->threaded) m->used += took;
        if (!len) return;
        if (len < sizeof d || !m->peer || from != m->peer) continue;
        memcpy(&d, m->in, sizeof d);
        if (d.magic != MAGIC) continue;
        m->arrived_ms = usys_ms();
        if (d.kind == K_SYNC && len == sizeof(Sync)) {
            if (d.step > m->peer_at && d.step <= m->at + 1) {
                m->peer_at = d.step;
                memcpy(&m->coming, m->in + offsetof(Sync, last), sizeof m->coming);
            }
            if (m->running && d.step == m->at && !d.answer) sync_out(true); // it has not heard that we are here
        }
        if (d.step != m->at) continue;
        if (d.kind == K_DATA) {
            data_in(&d, now);
            if (m->threaded && !m->apart) {
                Head e = {MAGIC, K_ECHO, d.step, 0, 0, 0, d.sent_us};
                transmit(&e, sizeof e, false);
            }
        }
        if (d.echo_us && (d.kind == K_ECHO || (d.kind == K_DATA && (!m->threaded || m->apart)))) add(&m->trip, now - d.echo_us, AIR);
    }
}

static void data_out(size_t size, int times) {
    for (int i = 0; i < times && on_air() && m->peer && m->seq < SEQ_MAX; i++) {
        Head d = {MAGIC, K_DATA, (uint8_t)m->at, 0, m->seq++, now_us() | 1, 0};
        if (!i && (!m->threaded || m->apart)) d.echo_us = m->echo_us, m->echo_us = 0; // else each one is answered by itself
        memcpy(m->out, &d, sizeof d);
        transmit(m->out, size, true);
    }
}

// --- Finding each other ----------------------------------------------------------------

static uint32_t seed;
static uint32_t some(uint32_t n) { return (seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5) % n; }

static UdsInfo about(void) {
    UdsInfo i = {.proto = 1, .tag = "Measuring", .players = 1};
    memcpy(i.build, m->h->build, sizeof i.build);
    return i;
}

static bool join_seen(bool *other) { // one that can be joined is in the list, and now being joined
    UdsGame g[UDS_GAMES_MAX];
    int n = uds_link_games(g, UDS_GAMES_MAX);
    for (int i = 0; i < n; i++) {
        if (!memcmp(g[i].info.build, m->h->build, sizeof g[i].info.build)) return uds_link_join(g[i].id);
        *other = true;
    }
    return false;
}

// Looks and hosts in turn, for lengths of time that differ, until one of the two sees the other. If that one has another
// version, this console hosts once more, for longer than the other one does without looking, so that both can say why.
static bool find(void) {
    uint32_t begun = usys_ms();
    bool other = false;
    show("Looking for the other console...\n\nStart the test there too.");
    while (usys_ms() - begun < FIND_MS) {
        uint32_t from = uds_link_scans(), looks = 2 + some(3) + (m->h->fast ? 0 : 3);
        if (!uds_link_scan()) return stop(uds_link_error());
        while (uds_link_scans() - from < looks && !other) {
            if (!tick()) return false;
            if (uds_link_state() == UDS_ERROR) return stop(uds_link_error());
            if (!join_seen(&other)) continue;
            while (uds_link_state() == UDS_CONNECTING || uds_link_state() == UDS_STARTING)
                if (!tick()) return false;
            if (uds_link_state() == UDS_JOINED) {
                m->peer = UDS_HOST_NODE;
                say("Found after %.1f s, connected in %.0f ms. The other console hosts, channel %d", (usys_ms() - begun) / 1000.0, uds_link_took_us() / 1e3, usys_channel());
                return true;
            }
            break;
        }
        UdsInfo info = about();
        uint32_t wait = (other ? 15000 : 6000 + some(4000)) / MEASURE_SHORT, since = usys_ms();
        if (!uds_link_host(&info)) return stop(uds_link_error());
        while (usys_ms() - since < wait || m->peer) {
            if (!tick()) return false;
            if (uds_link_state() == UDS_ERROR) return stop(uds_link_error());
            if (!m->peer) continue;
            m->host = true;
            uds_link_block(true);
            say("Found after %.1f s. This console hosts, network open in %.0f ms, channel %d", (usys_ms() - begun) / 1000.0, uds_link_took_us() / 1e3, usys_channel());
            return true;
        }
        if (other) break;
    }
    return stop(other ? "You have different versions. Both need the same one."
                      : "No other console found. Start the test on both.");
}

// After the connection was given up or lost. note: how long until it was seen, and until it was back.
static bool back_again(uint32_t note[2]) {
    uint32_t begun = usys_ms(), opened = begun;
    bool other = false;
    while (usys_ms() - begun < AGAIN_MS) {
        if (m->host) {
            if (uds_link_state() == UDS_ERROR || uds_link_state() == UDS_OFF) {
                UdsInfo info = about();
                uds_link_block(false);
                if (!uds_link_host(&info)) return stop(uds_link_error());
            }
            uds_link_block(false);
            if (m->peer && uds_link_state() == UDS_HOSTING) {
                if (note) note[1] = usys_ms() - begun;
                return true;
            }
        } else {
            UdsState s = uds_link_state();
            if (s == UDS_JOINED && m->peer) {
                if (note) note[1] = usys_ms() - begun;
                return true;
            }
            if (s != UDS_SCANNING && s != UDS_STARTING && s != UDS_CONNECTING) {
                m->peer = 0;
                if (!uds_link_scan()) return stop(uds_link_error());
            } else if (s == UDS_SCANNING && join_seen(&other)) {
                opened = usys_ms();
                if (note) note[0] = opened - begun;
                m->peer = UDS_HOST_NODE;
            }
        }
        if (!tick()) return false;
    }
    return stop("The consoles couldn't reconnect.");
}

// --- Steps --------------------------------------------------------------------------------

static void finish(void) { // the numbers of the step
    Result *r = &m->mine;
    r->gap = sum_of(&m->gap, AIR, 1), r->trip = sum_of(&m->trip, AIR, 1);
    r->send = sum_of(&m->send, CALL, 0.1f), r->empty = sum_of(&m->empty, CALL, 0.1f);
    r->full = sum_of(&m->full, CALL, 0.1f), r->frame = sum_of(&m->frame, CALL, 0.1f);
    r->alone = sum_of(&m->alone, CALL, 0.1f), r->beside = sum_of(&m->beside, CALL, 0.1f), r->begin = sum_of(&m->begin, CALL, 0.1f);
}

// Both have finished the last step and begin the next one. Afterwards m->kept is what this console measured in it,
// m->theirs what the other one did.
static bool together(void) {
    uint32_t begun = usys_ms();
    bool forced = false;
    m->kept = m->mine;
    memset(&m->mine, 0, sizeof m->mine);
    memset(m->seen, 0, sizeof m->seen);
    memset(&m->gap, 0, sizeof m->gap), memset(&m->trip, 0, sizeof m->trip), memset(&m->send, 0, sizeof m->send);
    memset(&m->empty, 0, sizeof m->empty), memset(&m->full, 0, sizeof m->full), memset(&m->frame, 0, sizeof m->frame);
    memset(&m->alone, 0, sizeof m->alone), memset(&m->beside, 0, sizeof m->beside), memset(&m->begin, 0, sizeof m->begin);
    m->seq = m->highest = m->echo_us = 0;
    m->any = m->running = false;
    m->at++;
    for (;;) {
        if (!m->peer || !on_air()) {
            if (!back_again(NULL)) return false;
            begun = usys_ms();
        }
        fetch();
        if (m->peer_at >= m->at) break;
        sync_out(false);
        if (!tick()) return false;
        if (usys_ms() - begun > SILENT_MS) {
            if (forced || (m->host && usys_ms() - begun > SILENT_MS + AGAIN_MS)) return stop("The other console stopped answering.");
            if (!m->host) { // connected, says the system, but nothing arrives
                forced = true;
                say("  nothing arrives any more: connecting again");
                m->peer = 0;
                if (!uds_link_scan()) return stop(uds_link_error());
            }
        }
    }
    m->theirs = m->coming;
    m->running = true;
    for (int i = 0; i < 3; i++) sync_out(true);
    return true;
}

static void thread(void) {
    while (!__atomic_load_n(&m->quit, __ATOMIC_ACQUIRE))
        if (usys_wait_data(20000)) fetch();
}

static void thread_apart(void) { // like air() in uds_link.c
    while (!__atomic_load_n(&m->quit, __ATOMIC_ACQUIRE)) {
        int times = __atomic_exchange_n(&m->to_send, 0, __ATOMIC_ACQ_REL);
        if (times) add(&m->begin, tenths(__atomic_load_n(&m->asked, __ATOMIC_RELAXED)), CALL);
        data_out(50, times);
        fetch();
        usys_radio_wait(20);
    }
}

// Something to do, in the processor and in memory, like a game.
static uint32_t work(uint32_t rounds) {
    static uint32_t field[2048];
    uint32_t x = rounds;
    while (rounds--) x = x * 1664525u + field[x >> 21], field[rounds & 2047] = x;
    return x;
}
static volatile uint32_t worked; // so that the work is really done
static uint32_t work_rounds(void) { // for WORK_US, by the fastest of a few times
    uint32_t best = UINT32_MAX;
    for (int i = 0; i < 8; i++) {
        uint64_t t = usys_ticks();
        worked = work(20000);
        uint32_t took = tenths(t);
        if (took < best) best = took;
    }
    return best ? (uint32_t)(20000ull * WORK_US * 10 / best) : 20000;
}
static void timed_work(uint32_t rounds, Hist *h) {
    uint64_t t = usys_ticks();
    worked = work(rounds);
    add(h, tenths(t), CALL);
}

typedef struct {
    const char *name;
    int seconds;
    int down, up; // frames per refresh, from the host and to it
    int size;
    bool threaded, apart;
} Step;
static const Step steps[] = {
    {"60 a second each way, 50 bytes", 15, 1, 1, 50, false, false},
    {"180 a second from the host, 50 bytes", 5, 3, 1, 50, false, false},
    {"360 a second from the host, 50 bytes", 5, 6, 1, 50, false, false},
    {"60 a second each way, 600 bytes", 5, 1, 1, 600, false, false},
    {"180 a second from the host, 600 bytes", 5, 3, 1, 600, false, false},
    {"60 a second each way, 1200 bytes", 5, 1, 1, 1200, false, false},
    {"60 a second each way, a thread answers at once", 8, 1, 1, 50, true, false},
    {"60 a second each way, by a thread beside the game", 10, 1, 1, 50, true, true},
};
enum { STEPS = sizeof steps / sizeof steps[0], ECHOES = STEPS - 2, BESIDE = STEPS - 1 };

static void drain(void) {
    for (int i = 0; i < DRAIN && tick(); i++) fetch();
    finish();
}

static bool run(const Step *s) {
    uint32_t begun = usys_ms();
    int times = m->host ? s->down : s->up;
    show("Measuring. Don't move the consoles.\n\n%s", s->name);
    uint32_t rounds = 0;
    if (s->apart) { // first the work alone. What arrives meanwhile waits
        rounds = work_rounds();
        for (int i = 0; i < ALONE && tick(); i++) timed_work(rounds, &m->alone);
        begun = usys_ms();
    }
    if (s->threaded) {
        m->threaded = true, m->apart = s->apart;
        m->quit = false, m->to_send = 0;
        if (!usys_thread(USYS_MEASURE, s->apart ? thread_apart : thread, true)) m->threaded = m->apart = false, say("  no memory for the thread");
    }
    while (usys_ms() - begun < (uint32_t)s->seconds * 1000 / MEASURE_SHORT) {
        if (!tick()) break;
        m->used = 0;
        if (m->apart) {
            __atomic_store_n(&m->asked, usys_ticks(), __ATOMIC_RELAXED);
            __atomic_store_n(&m->to_send, times, __ATOMIC_RELEASE);
            usys_radio_wake();
            timed_work(rounds, &m->beside);
            continue;
        }
        if (!m->threaded) fetch();
        data_out((size_t)s->size, times);
        add(&m->frame, (uint32_t)m->used, CALL);
    }
    if (m->threaded) {
        for (int i = 0; i < DRAIN && tick(); i++) {}
        __atomic_store_n(&m->quit, true, __ATOMIC_RELEASE);
        if (!usys_join(USYS_MEASURE, 3000)) { // it hangs in a call. Its memory has to stay
            say("  the thread did not end");
            m->threaded = m->apart = false;
            return stop("The wireless stopped answering. Restart the console.");
        }
        m->threaded = m->apart = false;
        if (m->over) return false;
        finish();
        return true;
    }
    if (m->over) return false;
    drain();
    return !m->over;
}

static double percent(uint32_t part_of, uint32_t all) { return all ? 100.0 * part_of / all : 0; }
static double lost_of(const Result *from, const Result *to) {
    uint32_t went = from->sent - from->refused;
    return went > to->got ? percent(went - to->got, went) : 0;
}

static void way(const char *name, const Result *from, const Result *to) {
    say("  %s: %lu sent, %.2f%% lost, of these %lu not sent, %lu refused; %lu twice, %lu late; gap 99%% %.1f ms, longest %.1f", name, (unsigned long)from->sent,
        lost_of(from, to), (unsigned long)from->not_now, (unsigned long)from->refused, (unsigned long)to->twice, (unsigned long)to->late, to->gap.p99 / 1e3, to->gap.worst / 1e3);
}
static void costs(const char *name, const Result *r) {
    say("  %s: send %.0f us (99%% %.0f, worst %.0f), fetch %.0f (%.0f, %.0f), nothing there %.0f (%.0f, %.0f), a refresh %.0f (%.0f, %.0f)", name, r->send.avg, r->send.p99,
        r->send.worst, r->full.avg, r->full.p99, r->full.worst, r->empty.avg, r->empty.p99, r->empty.worst, r->frame.avg, r->frame.p99, r->frame.worst);
}
static void beside(const char *name, const Result *r) {
    say("  %s: work of %.2f ms takes %.0f us longer beside the thread; 99%% %.2f -> %.2f ms, worst %.2f -> %.2f", name, r->alone.avg / 1e3, r->beside.avg - r->alone.avg,
        r->alone.p99 / 1e3, r->beside.p99 / 1e3, r->alone.worst / 1e3, r->beside.worst / 1e3);
    say("  %s: the call begins %.0f us after the game asks for it, 99%% %.0f, worst %.0f", name, r->begin.avg, r->begin.p99, r->begin.worst);
}
static void tell(const char *name) {
    const Result *host = m->host ? &m->kept : &m->theirs, *guest = m->host ? &m->theirs : &m->kept;
    say("%s", name);
    say("  there and back, host: half %.1f ms, 99%% %.1f, worst %.1f; guest: %.1f, %.1f, %.1f", host->trip.p50 / 1e3, host->trip.p99 / 1e3, host->trip.worst / 1e3,
        guest->trip.p50 / 1e3, guest->trip.p99 / 1e3, guest->trip.worst / 1e3);
    way("from the host", host, guest);
    way("to the host", guest, host);
    costs("calls on the host", host);
    costs("calls on the guest", guest);
    if (host->beside.n && guest->beside.n) beside("host", host), beside("guest", guest);
}

// The guest leaves without a word to the host's program, and comes back.
static bool leave(void) {
    show("Reconnecting...");
    uint32_t begun = usys_ms();
    while (usys_ms() - begun < 1000) {
        if (!tick()) return false;
        fetch(), data_out(50, 1);
    }
    if (m->host) {
        uds_link_block(false);
        begun = usys_ms();
        while (!m->lost && usys_ms() - begun < 10000) {
            if (!tick()) return false;
            fetch();
        }
        m->mine.note[0] = m->lost ? m->lost_ms : 0;
        if (!back_again(m->mine.note)) return false;
        m->mine.note[0] = m->lost_ms;
    } else {
        m->peer = 0;
        if (!uds_link_scan() || !back_again(m->mine.note)) return false;
        m->mine.note[2] = uds_link_took_us();
    }
    m->lost = false;
    return true;
}

// The host ends the network, and opens another one.
static bool end(void) {
    show("Reconnecting...");
    m->lost = false;
    uint32_t begun = usys_ms();
    while (usys_ms() - begun < 1000) {
        if (!tick()) return false;
        fetch(), data_out(50, 1);
    }
    begun = usys_ms();
    if (m->host) {
        m->peer = 0;
        uds_link_stop();
        while (uds_link_state() != UDS_OFF && usys_ms() - begun < 5000)
            if (!tick()) return false;
        m->mine.note[2] = usys_ms() - begun;
        while (usys_ms() - begun < 2500)
            if (!tick()) return false;
        if (!back_again(m->mine.note)) return false;
    } else {
        while (!m->lost && usys_ms() - begun < 10000) {
            if (!tick()) return false;
            fetch();
        }
        m->mine.note[3] = m->lost, m->mine.note[2] = m->lost_ms;
        m->peer = 0;
        if (!uds_link_scan() || !back_again(m->mine.note)) return false;
    }
    m->lost = false;
    return true;
}

static const struct { const char *ask, *name; } deeds[] = {
    [DEED_LID] = {"1 of 3\n\nClose this lid for 3 seconds.", "Lid closed, sleep refused"},
    [DEED_HOME] = {"2 of 3\n\nPress HOME, wait 3 seconds and come back.", "HOME Menu"},
    [DEED_SLEEP] = {"3 of 3\n\nClose this lid again for 5 seconds.", "Lid closed, asleep"},
};

static bool deed(Deed d) {
    uint32_t begun = usys_ms();
    m->lost = false;
    if (m->host) {
        show("Now look at the other console.");
        while (m->peer_at <= m->at && !m->lost && usys_ms() - begun < DEED_MS + 15000) {
            if (!tick()) return false;
            fetch(), data_out(50, 1);
        }
    } else {
        int before = m->h->done(d);
        uint32_t after = 0;
        show("%s", deeds[d].ask);
        uds_link_hold(true); // the connection is what is measured
        m->h->allow(d == DEED_HOME, d == DEED_SLEEP);
        while (usys_ms() - begun < DEED_MS || after) {
            if (!tick()) break;
            fetch(), data_out(50, 1);
            if (!after && m->h->done(d) > before) after = usys_ms() | 1;
            if (after && usys_ms() - after > 1500) break;
        }
        m->h->allow(false, false);
        uds_link_hold(false);
        m->mine.note[0] = after != 0;
        m->mine.note[3] = before < 0;
        if (m->over) return false;
    }
    m->mine.note[1] = m->lost, m->mine.note[2] = m->lost_ms;
    finish();
    return true;
}

// Returns the word for the screen.
static const char *deed_text(char *out, size_t size, const char *name, const Result *host, const Result *guest) {
    if (!guest->note[0]) snprintf(out, size, "%s: not done%s", name, guest->note[3] ? ", the lid cannot be read" : "");
    else if (host->note[1]) snprintf(out, size, "%s: lost, told after %.1f s", name, host->note[2] / 1e3);
    else if (guest->note[1]) snprintf(out, size, "%s: lost", name);
    else snprintf(out, size, "%s: kept", name);
    return !guest->note[0] ? "not done" : host->note[1] || guest->note[1] ? "lost" : "kept";
}

enum { MUCH_LOST = 5 }; // percent. 1 to 2.4 from the host are usual, and no matter: each input is sent several times
static double slower(const Result *r) { return (r->beside.avg - r->alone.avg) / 1e3; }

static bool all(void) {
    Result host[STEPS], guest[STEPS];
    const char *word[3];
    if (!find()) return false;
    say("  looking around takes %.0f ms, longest %.0f, %lu times", m->look_n ? m->look_sum / m->look_n / 1e3 : 0, m->look_worst / 1e3, (unsigned long)m->look_n);
    if (!together()) return false;
    for (int i = 0; i < STEPS; i++) {
        m->percent = 10 + 70 * i / STEPS;
        bool ok = run(&steps[i]);
        if (!ok || !together()) return false;
        host[i] = m->host ? m->kept : m->theirs, guest[i] = m->host ? m->theirs : m->kept;
        tell(steps[i].name);
    }
    m->percent = 82;
    if (!leave() || !together()) return false;
    const Result *h = m->host ? &m->kept : &m->theirs, *g = m->host ? &m->theirs : &m->kept;
    say("The guest leaves: told to the host after %lu ms; the guest sees the game after %lu ms and is back after %lu, connecting took %lu",
        (unsigned long)h->note[0], (unsigned long)g->note[0], (unsigned long)g->note[1], (unsigned long)g->note[2] / 1000);
    m->percent = 88;
    if (!end() || !together()) return false;
    say("The host ends the game: free after %lu ms; %s after %lu ms; the guest is back %lu ms later, 2500 of them on purpose", (unsigned long)h->note[2],
        g->note[3] ? "told to the guest" : "NOT told to the guest", (unsigned long)g->note[2], (unsigned long)g->note[1]);

    // The numbers first: what follows may go wrong.
    const Result *a = &host[0], *b = &guest[0], *echo = &host[ECHOES];
    int bad = -1;
    for (int i = 0; i < 3 && bad < 0; i++)
        if (lost_of(&host[i], &guest[i]) >= MUCH_LOST || lost_of(&guest[i], &host[i]) >= MUCH_LOST) bad = i;
    size_t n = (size_t)snprintf(verdict, sizeof verdict, "There and back: %.0f ms, 99%% %.0f ms\nBy a thread: %.1f ms, 99%% %.1f ms\nLost: %.1f%% from the host, %.1f%% to it\n",
                                a->trip.p50 / 1e3, a->trip.p99 / 1e3, echo->trip.p50 / 1e3, echo->trip.p99 / 1e3, lost_of(a, b), lost_of(b, a));
    n += (size_t)snprintf(verdict + n, sizeof verdict - n, "Game slower: host %.2f ms, guest %.2f\n", slower(&host[BESIDE]), slower(&guest[BESIDE]));
    n += (size_t)snprintf(verdict + n, sizeof verdict - n, bad < 0 ? "Up to 360 frames a second: good\n" : "Losses from %d frames a second on\n", 60 * steps[bad < 0 ? 0 : bad].down);
    for (int i = 0; i < 2; i++) {
        const Result *r = i ? b : a;
        say("The %s as host of four, calculated: %.2f ms of calls a refresh, by the thread", i ? "guest" : "host", (3 * r->send.avg + 3 * r->full.avg + r->empty.avg) / 1e3);
    }
    if (bad < 0) say("Less than %d%% lost with 60, 180 and 360 frames a second", MUCH_LOST);
    else say("%d%% lost or more, first with:", MUCH_LOST);
    if (bad >= 0) say("  %s", steps[bad].name);

    for (int d = 0; d < 3; d++) {
        m->percent = 91 + 3 * d;
        if (!deed((Deed)d) || !together()) return false;
        char did[64];
        word[d] = deed_text(did, sizeof did, deeds[d].name, h, g);
        say("%s; longest silence %.1f s at the host, %.1f at the guest", did, h->gap.worst / 1e6, g->gap.worst / 1e6);
    }
    snprintf(verdict + n, sizeof verdict - n, "Lid %s, HOME %s, asleep %s", word[0], word[1], word[2]);
    show("Done.");
    for (int i = 0; i < 40 && tick(); i++) fetch(); // the other one may not have heard yet that this one is through
    m->over = false, m->why = NULL;
    return true;
}

const char *uds_measure(const MeasureHost *h) {
    static char why[160];
    line_count = 0, verdict[0] = 0;
    m = calloc(1, sizeof *m);
    if (!m) return "Not enough memory. Restart the console.";
    m->h = h;
    seed = (uint32_t)usys_ticks() ^ (uint32_t)(usys_ticks() >> 20) ^ (h->fast ? 0x5A5A : 0) ^ 0x9E3779B9u;
    if (!seed) seed = 1;
    h->allow(false, false);
    uds_link_measuring(true);
    all();
    h->allow(true, true);
    if (m->why) {
        snprintf(why, sizeof why, "%s", m->why);
        say("Ended early: %s", why);
    } else say("END");
    const bool failed = m->why != NULL;
    show("Finishing...");
    uds_link_stop();
    for (uint32_t begun = usys_ms(); uds_link_state() != UDS_OFF && usys_ms() - begun < 5000;) {
        if (!h->frame(m->text, 100)) break;
        uds_link_poll();
    }
    bool freed = uds_link_stop_within(3000);
    if (freed) uds_link_measuring(false);
    else say("The wireless service could not be released");
    if (freed) free(m); // else a thread may still use it
    m = NULL;
    return failed ? why : NULL;
}

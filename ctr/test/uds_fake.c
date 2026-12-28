#include "uds_fake.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

Air *air;
int fake_me, fake_on;
bool fake_beside;
struct FakeTrouble trouble;
struct FakeCalls calls;
FakeCost cost;
const FakeCost cost_new = {.send = 290, .pull = 70, .empty = 30, .rare_ppm = 10000, .rare = 900}, cost_old = {.send = 1280, .pull = 520, .empty = 180, .rare_ppm = 10000, .rare = 4000};
static int in_slow, in_quick; // atomic: calls that must never meet
static __thread uint32_t seed;

#define MUST(c) do { if (!(c)) { printf("FAIL %s:%d console %d: %s\n", __FILE__, __LINE__, fake_me, #c); fflush(stdout); abort(); } } while (0)

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}
static uint32_t rnd(void) {
    if (!seed) seed = ((uint32_t)now_us() ^ (uint32_t)getpid() << 8) | 1;
    return seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
}
static bool chance(uint32_t ppm) { return rnd() % 1000000 < ppm; }

static UsysResult broken(void) { return __atomic_load_n(&trouble.pull, __ATOMIC_RELAXED); }

static void take(void) {
    for (int none = 0; !__atomic_compare_exchange_n(&air->lock, &none, fake_me + 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED); none = 0) usleep(1);
}
static void give(void) { __atomic_store_n(&air->lock, 0, __ATOMIC_RELEASE); }

void fake_air(void) {
    air = mmap(NULL, sizeof *air, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    MUST(air != MAP_FAILED);
    for (int i = 0; i < AIR_CONSOLES; i++) air->con[i].in = -1;
}

// There and back 3.3 ms with the calls, so 0.3 to 1.1 one way; one frame in a hundred comes a refresh later. From the host 1 to 2.4 % are lost, however many there are
// and however long they are, and none on the way to it.
void fake_like_consoles(void) {
    air->delay_us = 300, air->jitter_us = 800;
    air->down_ppm = 20000;
    air->late_ppm = 10000, air->late_us = 16000;
}

static __thread uint64_t too_long; // of the last call, us: the busier this computer is, the longer it sleeps. usys_ticks() leaves it out once

static uint32_t takes(uint32_t us, uint32_t *n) { // n: the calls of this kind, atomic
    if (!us) return 0;
    if (cost.exact) {
        const uint32_t i = __atomic_add_fetch(n, 1, __ATOMIC_RELAXED);
        us = i % cost.worst_each == 0 ? cost.worst : i % cost.rare_each == 0 ? cost.rare : us;
    } else if (chance(cost.rare_ppm)) us = cost.rare;
    usleep(us);
    return us;
}
static void took(uint64_t since, uint32_t us) {
    uint64_t all = now_us() - since;
    if (cost.exact) too_long = all > us ? all - us : 0;
}

static struct { pthread_t t; bool there; int done; void (*run)(void); } th[USYS_THREADS];
static __thread bool in_thread;
static void right_thread(void) {
    MUST(in_thread || !(th[USYS_RADIO].there || (fake_beside && th[USYS_MEASURE].there)));
}

static void tell_all(int net) {
    for (int i = 0; i < AIR_CONSOLES; i++)
        if (air->con[i].in == net) __atomic_store_n(&air->con[i].changed, 1, __ATOMIC_RELEASE);
}
static void out_of(int c) {
    int net = air->con[c].in;
    if (net < 0) return;
    if (net == c) air->net[net].up = false, air->net[net].mask = 0;
    else air->net[net].mask &= (uint16_t)~(1 << (air->con[c].node - 1));
    air->con[c].in = -1;
    if (net == c)
        for (int i = 0; i < AIR_CONSOLES; i++)
            if (air->con[i].in == net) air->con[i].in = -1, __atomic_store_n(&air->con[i].changed, 1, __ATOMIC_RELEASE);
    tell_all(net);
}
void fake_vanish(int c) {
    int its = c + 1;
    if (c != fake_me) __atomic_compare_exchange_n(&air->lock, &its, 0, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED); // it died with it
    take();
    out_of(c);
    give();
}

static void slow_begin(void) {
    MUST(__atomic_add_fetch(&in_slow, 1, __ATOMIC_SEQ_CST) == 1);
    MUST(!__atomic_load_n(&in_quick, __ATOMIC_SEQ_CST));
    usleep(__atomic_load_n(&trouble.slow_ms, __ATOMIC_RELAXED) * 1000);
}
static void slow_end(void) { __atomic_sub_fetch(&in_slow, 1, __ATOMIC_SEQ_CST); }
static void quick_begin(void) {
    __atomic_add_fetch(&in_quick, 1, __ATOMIC_SEQ_CST);
    MUST(!__atomic_load_n(&in_slow, __ATOMIC_SEQ_CST));
    MUST(fake_on && air->con[fake_me].node); // only while there is, or just was, a network
}
static void quick_end(void) { __atomic_sub_fetch(&in_quick, 1, __ATOMIC_SEQ_CST); }

const char *usys_prepare(void) {
    MUST(!fake_on);
    return trouble.prepare ? "Still disconnecting. Try again." : NULL;
}

UsysResult usys_init(void) {
    slow_begin();
    MUST(!fake_on);
    calls.inits++;
    fake_on = !trouble.init;
    slow_end();
    return trouble.init;
}
void usys_exit(void) {
    slow_begin();
    MUST(fake_on && !air->con[fake_me].node);
    calls.exits++;
    fake_on = 0;
    slow_end();
}

UsysResult usys_scan(uint8_t kind, UsysNet *out, int max, int *found) {
    slow_begin();
    MUST(fake_on && !air->con[fake_me].node);
    calls.scans++;
    *found = 0;
    usleep(30000);
    take();
    for (int i = 0; i < AIR_CONSOLES && *found < max && !trouble.scan; i++) {
        if (!air->net[i].up || air->net[i].kind != kind) continue;
        UsysNet *o = &out[(*found)++];
        memset(o, 0, sizeof *o);
        o->net[0] = (uint8_t)i, o->id = air->net[i].number;
        memcpy(o->net + 4, &air->net[i].number, 4);
        o->nodes_max = air->net[i].max, o->nodes = (uint8_t)__builtin_popcount(air->net[i].mask);
        memcpy(o->appdata, air->net[i].appdata, o->appdata_len = air->net[i].len);
    }
    give();
    slow_end();
    return trouble.scan;
}

UsysResult usys_create(uint8_t kind, int max, const void *appdata, size_t len) {
    slow_begin();
    MUST(fake_on && !air->con[fake_me].node && len <= USYS_APPDATA_MAX);
    calls.creates++;
    if (!trouble.create) {
        take();
        memset(&air->net[fake_me], 0, sizeof air->net[0]);
        air->net[fake_me].kind = kind, air->net[fake_me].max = (uint8_t)max;
        memcpy(air->net[fake_me].appdata, appdata, air->net[fake_me].len = len);
        air->net[fake_me].mask = 1, air->net[fake_me].number = ++air->networks, air->net[fake_me].up = true;
        memset(&air->con[fake_me], 0, sizeof air->con[0]);
        air->con[fake_me].in = fake_me, air->con[fake_me].node = 1;
        give();
    }
    slow_end();
    return trouble.create;
}

UsysResult usys_connect(const UsysNet *net) {
    slow_begin();
    MUST(fake_on && !air->con[fake_me].node);
    calls.connects++;
    UsysResult rc = trouble.connect ? trouble.connect : -5;
    uint32_t number;
    int n = net->net[0];
    memcpy(&number, net->net + 4, 4);
    usleep(20000);
    take();
    if (!trouble.connect && air->net[n].up && air->net[n].number == number && !air->net[n].blocked && __builtin_popcount(air->net[n].mask) < air->net[n].max) {
        int node = 1;
        while (air->net[n].mask >> (node - 1) & 1) node++;
        air->net[n].mask |= (uint16_t)(1 << (node - 1));
        memset(&air->con[fake_me], 0, sizeof air->con[0]);
        air->con[fake_me].in = n, air->con[fake_me].node = (uint16_t)node;
        tell_all(n);
        rc = 0;
    }
    give();
    slow_end();
    return rc;
}

void usys_close(bool host) {
    slow_begin();
    MUST(air->con[fake_me].node && (air->con[fake_me].node == 1) == host);
    calls.closes++;
    take();
    out_of(fake_me);
    air->con[fake_me].node = 0;
    give();
    slow_end();
}

UsysResult usys_appdata(const void *data, size_t len) {
    quick_begin();
    take();
    memcpy(air->net[fake_me].appdata, data, air->net[fake_me].len = len);
    give();
    quick_end();
    return 0;
}
UsysResult usys_block(bool block) {
    quick_begin();
    air->net[fake_me].blocked = block;
    quick_end();
    return 0;
}

UsysResult usys_send(uint16_t to, const void *data, size_t len) {
    const uint64_t begun = now_us();
    quick_begin();
    MUST(len && len <= 1478 && !((uintptr_t)data & 3));
    static uint32_t sends;
    right_thread();
    uint32_t us = takes(cost.send, &sends);
    UsysResult rc = trouble.send;
    take();
    int net = air->con[fake_me].in;
    for (int i = 0; i < AIR_CONSOLES && net >= 0 && !rc; i++) {
        if (i == fake_me || air->con[i].in != net || (to != USYS_ALL && air->con[i].node != to)) continue;
        const bool rubbish = chance(air->damage_ppm); // one more that is broken: the radio's own checksum drops the damaged ones
        for (int times = 1 + chance(air->twice_ppm) + rubbish; times--;) {
            if (chance(air->loss_ppm) || (air->con[fake_me].node == 1 && chance(air->down_ppm))) continue;
            if (air->con[i].w - air->con[i].r == AIR_FRAMES || air->con[i].bytes + len + 32 > AIR_BUFFER) { air->overflowed++; continue; }
            AirFrame *f = &air->con[i].q[air->con[i].w++ % AIR_FRAMES];
            memcpy(f->data, data, f->len = (uint32_t)len);
            f->from = air->con[fake_me].node;
            f->due = now_us() + air->delay_us + (air->jitter_us ? rnd() % air->jitter_us : 0) + (chance(air->late_ppm) ? air->late_us : 0);
            if (rubbish && !times) f->data[rnd() % 2] ^= (uint8_t)(1 + rnd() % 255), f->len = 1 + rnd() % (uint32_t)len;
            air->con[i].bytes += (uint32_t)len + 32;
        }
    }
    give();
    quick_end();
    took(begun, us);
    return rc;
}

// The buffer does not say how much was freed, so a frame that waits also holds up those behind it.
static bool waiting(void) { return air->con[fake_me].w != air->con[fake_me].r && air->con[fake_me].q[air->con[fake_me].r % AIR_FRAMES].due <= now_us(); }

UsysResult usys_pull(void *buf, size_t cap, size_t *len, uint16_t *from) {
    const uint64_t begun = now_us();
    quick_begin();
    static uint32_t pulls, empties;
    *len = 0, *from = 0;
    right_thread();
    MUST(!((uintptr_t)buf & 3));
    take();
    if (!broken() && waiting()) {
        AirFrame *f = &air->con[fake_me].q[air->con[fake_me].r++ % AIR_FRAMES];
        if (air->con[fake_me].w == air->con[fake_me].r) air->con[fake_me].bytes = 0;
        else air->con[fake_me].bytes -= air->con[fake_me].bytes < f->len + 32 ? air->con[fake_me].bytes : f->len + 32;
        if (f->len <= cap) memcpy(buf, f->data, *len = f->len);
        *from = f->from;
    }
    give();
    uint32_t us = *from ? takes(cost.pull, &pulls) : takes(cost.empty, &empties);
    quick_end();
    took(begun, us);
    return broken();
}
// Each frame is news once, as on the console: one that is left lying there does not end a second wait.
static bool news(void) {
    static uint32_t told; // up to this one
    const uint32_t r = air->con[fake_me].r, w = air->con[fake_me].w;
    if (told - r > w - r) told = r;
    bool yes = false;
    for (; told != w && air->con[fake_me].q[told % AIR_FRAMES].due <= now_us(); told++) yes = true;
    return yes;
}
bool usys_wait_data(uint32_t us) {
    for (uint64_t end = now_us() + us;;) {
        take();
        bool yes = news();
        give();
        if (yes) return true;
        if (now_us() > end) return false;
        usleep(100);
    }
}
static int poked; // atomic
bool usys_radio_wait(uint32_t ms) {
    for (uint64_t end = now_us() + ms * 1000ull;;) {
        if (__atomic_exchange_n(&poked, 0, __ATOMIC_ACQ_REL)) return true;
        take();
        bool yes = !broken() && news();
        give();
        if (yes) return true;
        if (now_us() > end) return false;
        usleep(50);
    }
}
void usys_radio_wake(void) { __atomic_store_n(&poked, 1, __ATOMIC_RELEASE); }
bool usys_status_changed(void) { return __atomic_exchange_n(&air->con[fake_me].changed, 0, __ATOMIC_ACQ_REL); }
UsysResult usys_status(UsysStatus *out) {
    quick_begin();
    take();
    int net = air->con[fake_me].in;
    *out = (UsysStatus){net < 0 ? USYS_ST_NONE : net == fake_me ? USYS_ST_HOST : USYS_ST_CLIENT, air->con[fake_me].node, net < 0 ? 0 : air->net[net].mask};
    give();
    quick_end();
    return 0;
}
int usys_channel(void) { return 6; }

// --- Clock and threads ------------------------------------------------------------

const double usys_ticks_per_us = 1;
uint64_t usys_ticks(void) {
    uint64_t t = now_us() - too_long;
    too_long = 0;
    return t;
}
uint32_t usys_ms(void) { return (uint32_t)(now_us() / 1000); }
void usys_sleep_us(uint32_t us) { usleep(us); }

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, sig = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
void usys_lock(void) { pthread_mutex_lock(&lock); }
void usys_unlock(void) { pthread_mutex_unlock(&lock); }

static bool signalled;
static void *start(void *arg) {
    int i = (int)(intptr_t)arg;
    in_thread = true;
    th[i].run();
    if (trouble.hang_join) usleep((useconds_t)trouble.hang_join * 1000);
    __atomic_store_n(&th[i].done, 1, __ATOMIC_RELEASE);
    return NULL;
}
bool usys_thread(int which, void (*run)(void), bool urgent) {
    (void)urgent;
    MUST(!th[which].there);
    if (trouble.no_thread || (trouble.no_radio && which == USYS_RADIO)) return false;
    calls.threads++;
    th[which].run = run, th[which].done = 0, th[which].there = true;
    return !pthread_create(&th[which].t, NULL, start, (void *)(intptr_t)which);
}
bool usys_join(int which, uint32_t ms) {
    if (!th[which].there) return true;
    for (uint64_t end = now_us() + ms * 1000ull; !__atomic_load_n(&th[which].done, __ATOMIC_ACQUIRE); usleep(200))
        if (now_us() >= end) return false;
    pthread_join(th[which].t, NULL);
    th[which].there = false;
    return true;
}
void usys_wait(uint32_t ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    if (ms > 100000) ms = 100000;
    t.tv_sec += ms / 1000, t.tv_nsec += ms % 1000 * 1000000L;
    if (t.tv_nsec >= 1000000000L) t.tv_sec++, t.tv_nsec -= 1000000000L;
    pthread_mutex_lock(&sig);
    while (!signalled && !pthread_cond_timedwait(&cond, &sig, &t)) {}
    signalled = false;
    pthread_mutex_unlock(&sig);
}
void usys_wake(void) {
    pthread_mutex_lock(&sig);
    signalled = true;
    pthread_cond_signal(&cond);
    pthread_mutex_unlock(&sig);
}

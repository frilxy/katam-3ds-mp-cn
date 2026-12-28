// The thread of uds_link.c that sends and fetches, and the boxes between it and the game. One console hosts here; the
// other one, node 2, is only a place in the memory of uds_fake.c, so each frame of it arrives exactly when it should.
#include "../../net/tests/toy.h"
#include "../source/console/uds_link.h"
#include "uds_fake.h"
#include <unistd.h>

static const UdsInfo info = {.proto = 1, .tag = "Host", .players = 1};
static void nap(int ms) { usleep((useconds_t)ms * 1000); }

static void lock(void) {
    for (int none = 0; !__atomic_compare_exchange_n(&air->lock, &none, 99, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED); none = 0) usleep(1);
}
static void unlock(void) { __atomic_store_n(&air->lock, 0, __ATOMIC_RELEASE); }

static void host(void) {
    CHECK(uds_link_host(&info));
    for (int i = 0; i < 2000 && uds_link_state() != UDS_HOSTING; i++) nap(1), uds_link_poll();
    CHECK(uds_link_state() == UDS_HOSTING);
    lock();
    memset(&air->con[1], 0, sizeof air->con[1]);
    air->con[1].node = 2, air->net[0].mask |= 2; // in network 0
    unlock();
    __atomic_store_n(&air->con[0].changed, 1, __ATOMIC_RELEASE);
    uds_link_poll();
    UdsEvent e;
    CHECK(uds_link_event(&e) && e.kind == UDS_NODE_JOINED && e.node == 2);
}
static void stop(void) {
    CHECK(uds_link_stop_within(3000));
    lock();
    air->con[1].in = -1;
    unlock();
}

static uint16_t sender = 2;
static bool arrive(int number, size_t len) { // a frame with one packet, which begins with the number
    lock();
    bool room = air->con[0].w - air->con[0].r < AIR_FRAMES;
    if (room) {
        AirFrame *f = &air->con[0].q[air->con[0].w++ % AIR_FRAMES];
        memset(f->data, number, len + 2);
        f->data[0] = (uint8_t)len, f->data[1] = (uint8_t)(len >> 8);
        memcpy(f->data + 2, &number, 4);
        f->len = (uint32_t)len + 2, f->from = sender, f->due = 0;
        air->con[0].bytes += f->len + 32;
    }
    unlock();
    return room;
}
static unsigned waiting(int console) { // frames that this console has not fetched
    lock();
    unsigned n = air->con[console].w - air->con[console].r;
    unlock();
    return n;
}
static bool fetch(int *number) {
    static uint8_t p[UDS_PACKET_MAX];
    uint64_t from;
    if (!uds_relay_recv(&from, p, sizeof p)) return false;
    CHECK(from == 2);
    memcpy(number, p, 4);
    return true;
}
static void send(size_t len) {
    static uint8_t p[UDS_PACKET_MAX];
    uds_relay_send(NULL, 2, p, len), uds_relay_flush();
}

// Nothing of one session gets into the next one, wherever it was when that ended.
static void sessions(void) {
    uint8_t p[UDS_PACKET_MAX] = {0};
    kn_transport own = uds_host();
    uint64_t from;
    int k = 0;
    for (int round = 0; round < 20; round++) {
        host();
        for (int i = 0; i < 20; i++) arrive(1000 + i, 500);
        send(100);
        own.send(own.self, p, 50), uds_relay_send(NULL, 1, p, 60);
        nap(round % 4);
        stop();
        host();
        CHECK(!uds_link_stats().frames_out && !uds_link_stats().frames_in);
        nap(20);
        CHECK(!uds_relay_recv(&from, p, sizeof p), "round %d: an old packet from %d", round, (int)from);
        CHECK(!fetch(&k) && !own.recv(own.self, p, sizeof p), "round %d", round);
        CHECK(!waiting(1), "round %d: the guest gets %u old frames", round, waiting(1));
        stop();
    }
}

// The game stands still while more arrives than the box holds: all of it comes, in order, and goes on at once.
static void full(void) {
    int put = 0, got = 0, k = 0, slow = 0, fulls = 0;
    host();
    for (int round = 0; round < 60; round++) {
        while (put - got < 40 && arrive(put, 1000 + (size_t)(put % 190))) put++; // the box holds about 15
        nap(10);
        fulls += waiting(0) > 0;
        uint32_t begun = usys_ms();
        while (got < put && usys_ms() - begun < 3000) {
            if (fetch(&k)) CHECK(k == got++, "%d instead of %d", k, got - 1);
            else usleep(200);
        }
        CHECK(got == put, "%d of %d", got, put);
        slow += usys_ms() - begun > 60; // 100 for each time that nobody tells the thread about the room
    }
    CHECK(fulls > 50 && slow < 10, "full %d times, slow %d times", fulls, slow);
    stop();
}

// Only who is in the network is heard. 0, 1 and what is above 16 cannot be a guest at all.
static void strangers(void) {
    static const uint16_t nodes[] = {0, 1, 3, 16, 17, 33, 34, 65535};
    int k = 0;
    host();
    for (int i = 0; i < 8; i++) sender = nodes[i], arrive(i, 100);
    sender = 2, arrive(99, 100);
    for (int i = 0; i < 1000 && !fetch(&k); i++) nap(1);
    CHECK(k == 99 && !fetch(&k), "%d", k);
    CHECK(uds_link_stats().foreign == 8, "%u", uds_link_stats().foreign);
    stop();
}

// Only errors in a row end the game, and those of the session before do not count.
static void errors(void) {
    host();
    for (int i = 0; i < 90; i++) {
        __atomic_store_n(&trouble.pull, -9, __ATOMIC_RELAXED);
        send(10), nap(3);
        __atomic_store_n(&trouble.pull, 0, __ATOMIC_RELAXED);
        send(10), nap(5);
        uds_link_poll();
    }
    CHECK(uds_link_state() == UDS_HOSTING, "%s", uds_link_error());
    CHECK(uds_link_stats().refused > 70, "%u", uds_link_stats().refused);
    for (int round = 0; round < 3; round++) { // about 30 in each session
        __atomic_store_n(&trouble.pull, -9, __ATOMIC_RELAXED);
        for (int i = 0; i < 30; i++) send(10), nap(2), uds_link_poll();
        CHECK(uds_link_state() == UDS_HOSTING, "round %d: %s", round, uds_link_error());
        stop();
        host();
    }
    uint32_t begun = usys_ms(), before = uds_link_stats().calls;
    while (uds_link_state() == UDS_HOSTING && usys_ms() - begun < 5000) nap(5), uds_link_poll();
    CHECK(uds_link_state() == UDS_ERROR && usys_ms() - begun < 3000, "after %u ms", usys_ms() - begun);
    CHECK(uds_link_stats().calls - before < 200, "%u calls: it must not try without a pause", uds_link_stats().calls - before);
    stop();
    trouble.pull = 0;
}

// What the game sends is on its way at once, also while much arrives. This is the player's own input.
static void at_once(void) {
    for (int busy = 0; busy < 2; busy++) {
        int slow = 0, k = 0;
        cost = busy ? (FakeCost){.pull = 3000} : (FakeCost){0};
        host();
        for (int i = 0; i < 60; i++) {
            for (int n = 0; busy && n < 12; n++) arrive(n, 100);
            nap(3);
            unsigned before = waiting(1);
            uint32_t begun = usys_ms();
            send(20);
            while (waiting(1) == before && usys_ms() - begun < 500) usleep(100);
            CHECK(waiting(1) == before + 1);
            slow += usys_ms() - begun > 15; // 12 frames take 36 to fetch, and without a word the thread looks after 100
            while (waiting(0)) nap(1);
            while (fetch(&k)) {}
        }
        CHECK(slow < 12, "%s: %d of 60 frames had to wait", busy ? "while much arrives" : "alone", slow);
        stop();
    }
    cost = (FakeCost){0};
}

// What is sent right before the end still goes out: it is the goodbye.
static void goodbye(void) {
    for (int round = 0; round < 200; round++) {
        cost = round & 1 ? cost_old : cost_new;
        host();
        for (int i = 0; i < 4; i++) send(1100);
        CHECK(uds_link_stop_within(3000));
        CHECK(waiting(1) == 4, "round %d: only %u", round, waiting(1));
        stop();
    }
    cost = (FakeCost){0};
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    fake_air();
    sessions();
    full();
    strangers();
    errors();
    at_once();
    goodbye();
    puts("uds air: passed");
    return 0;
}

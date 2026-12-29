// uds_sys.h on the console, with libctru's uds.
#include "uds_sys.h"
#include "../link_if.h"
#include "platform.h"
#include "update_ctr.h"
#include <stdlib.h>
#include <string.h>

#define COMM_ID 0x0FB5E310 // the title's unique ID, 0xFB5E3, and a number of its own: no other game uses it
#define CHANNEL 1          // of the data, not of the radio
#define SHARED 0x3000      // the receive buffer rounded up to pages
#define SCAN_BYTES 0x4000
static const char passphrase[] = "amirror3ds local wireless 1";

_Static_assert(sizeof(udsNetworkStruct) == USYS_NET_BYTES, "kept as bytes");
_Static_assert(SHARED > UDS_DEFAULT_RECVBUFSIZE, "one bind fits");

static udsBindContext bound;
static Handle poke; // wakes the thread that sends and fetches
static void *scan_buf;

const char *usys_prepare(void) {
    if (network_used(NET_FOR_SESSION) || !update_out_of_the_way(3000)) return "Still disconnecting. Try again.";
    if (network_used(NET_FOR_LINK)) {
        if (!link_stop_within(3000)) return "Still disconnecting. Try again.";
        network_down(NET_FOR_LINK);
    }
    return NULL;
}

UsysResult usys_init(void) {
    Result rc = poke ? 0 : svcCreateEvent(&poke, RESET_ONESHOT); // stays for the next time
    return R_FAILED(rc) ? rc : udsInit(SHARED, NULL);
}

void usys_exit(void) {
    udsExit();
    free(scan_buf);
    scan_buf = NULL;
}

// The same network has the same number in every scan, another one of the same host another number.
static uint32_t name_of(const udsNetworkStruct *n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ n->host_macaddress[i]) * 16777619u;
    for (int i = 0; i < 4; i++) h = (h ^ (n->networkID >> 8 * i & 255)) * 16777619u;
    return h ? h : 1;
}

UsysResult usys_scan(uint8_t kind, UsysNet *out, int max, int *found) {
    udsNetworkScanInfo *list = NULL;
    size_t n = 0;
    *found = 0;
    if (!scan_buf) scan_buf = malloc(SCAN_BYTES);
    if (!scan_buf) return -1;
    memset(scan_buf, 0, SCAN_BYTES);
    Result rc = udsScanBeacons(scan_buf, SCAN_BYTES, &list, &n, COMM_ID, kind, NULL, false);
    for (size_t i = 0; R_SUCCEEDED(rc) && list && i < n && *found < max; i++) {
        UsysNet *o = &out[*found];
        const udsNetworkStruct *s = &list[i].network;
        memset(o, 0, sizeof *o);
        size_t size = s->appdata_size < sizeof o->appdata ? s->appdata_size : sizeof o->appdata;
        if (!s->initialized_flag && !s->max_nodes) continue; // a beacon that could not be read
        memcpy(o->net, s, sizeof o->net);
        o->id = name_of(s);
        o->nodes = s->total_nodes, o->nodes_max = s->max_nodes;
        memcpy(o->appdata, s->appdata, size);
        o->appdata_len = size;
        ++*found;
    }
    free(list);
    return rc;
}

UsysResult usys_create(uint8_t kind, int nodes_max, const void *appdata, size_t len) {
    udsNetworkStruct n;
    udsGenerateDefaultNetworkStruct(&n, COMM_ID, kind, (u8)nodes_max);
    Result rc = udsCreateNetwork(&n, passphrase, sizeof passphrase, &bound, CHANNEL, UDS_DEFAULT_RECVBUFSIZE);
    if (R_FAILED(rc)) return rc;
    udsEjectSpectator(); // nobody listens in
    rc = udsSetApplicationData(appdata, len);
    if (R_FAILED(rc)) usys_close(true);
    return rc;
}

UsysResult usys_connect(const UsysNet *net) {
    udsNetworkStruct n;
    memcpy(&n, net->net, sizeof n);
    return udsConnectNetwork(&n, passphrase, sizeof passphrase, &bound, UDS_BROADCAST_NETWORKNODEID, UDSCONTYPE_Client, CHANNEL,
                             UDS_DEFAULT_RECVBUFSIZE);
}

void usys_close(bool host) {
    if (host) udsDestroyNetwork();
    else udsDisconnectNetwork();
    udsUnbind(&bound);
}

UsysResult usys_appdata(const void *data, size_t len) { return udsSetApplicationData(data, len); }
UsysResult usys_block(bool block) { return udsSetNewConnectionsBlocked(block, true, false); }

UsysResult usys_send(uint16_t to, const void *data, size_t len) {
    Result rc = udsSendTo(to, CHANNEL, UDS_SENDFLAG_Default, data, len);
    return R_SUCCEEDED(rc) ? 0 : UDS_CHECK_SENDTO_FATALERROR(rc) ? rc : USYS_NOT_NOW;
}

UsysResult usys_pull(void *buf, size_t cap, size_t *len, uint16_t *from) {
    *len = 0, *from = 0;
    Result rc = udsPullPacket(&bound, buf, cap, len, from);
    if (R_FAILED(rc) || *len > cap) *len = 0;
    return rc;
}

// Cleared before the caller fetches, until nothing is left: so nothing that comes meanwhile is overlooked.
bool usys_wait_data(uint32_t us) {
    if (svcWaitSynchronization(bound.event, (s64)us * 1000) != 0) return false;
    svcClearEvent(bound.event);
    return true;
}
bool usys_radio_wait(uint32_t ms) {
    const Handle on[] = {poke, bound.event};
    s32 which = -1;
    if (svcWaitSynchronizationN(&which, on, 2, false, (s64)ms * 1000000) != 0) return false; // a timeout is a positive result code
    if (which == 1) svcClearEvent(bound.event); // as above. The other one clears itself
    return true;
}
void usys_radio_wake(void) { svcSignalEvent(poke); }
bool usys_status_changed(void) { return udsWaitConnectionStatusEvent(false, false); }

UsysResult usys_status(UsysStatus *out) {
    udsConnectionStatus s = {0};
    Result rc = udsGetConnectionStatus(&s);
    *out = (UsysStatus){s.status, s.cur_NetworkNodeID, s.node_bitmask};
    return rc;
}

int usys_channel(void) {
    u8 c = 0;
    return R_SUCCEEDED(udsGetChannel(&c)) ? c : 0;
}

// --- Clock and threads ----------------------------------------------------------

const double usys_ticks_per_us = SYSCLOCK_ARM11 / 1e6;
uint64_t usys_ticks(void) { return svcGetSystemTick(); }
uint32_t usys_ms(void) { return (uint32_t)platform_ms(); }
void usys_sleep_us(uint32_t us) { svcSleepThread((s64)us * 1000); }

static LightLock lock = 1; // free; as LightLock_Init() leaves it
void usys_lock(void) { LightLock_Lock(&lock); }
void usys_unlock(void) { LightLock_Unlock(&lock); }

static Thread thread[USYS_THREADS];
static s32 main_prio = 0x30;
static LightEvent wake;
static void start(void *run) { ((void (*)(void))run)(); }

bool usys_thread(int which, void (*run)(void), bool urgent) {
    if (which == USYS_WORK) {
        svcGetThreadPriority(&main_prio, CUR_THREAD_HANDLE);
        LightEvent_Init(&wake, RESET_ONESHOT);
    }
    const s32 prio = main_prio;
    thread[which] = NULL;
    if (urgent) thread[which] = threadCreate(start, (void *)run, 0x4000, prio - 1, -2, false);
    else {
        if (platform_is_new3ds()) thread[which] = threadCreate(start, (void *)run, 0x4000, prio, 2, false); // New 3DS extra core, if allowed
        if (!thread[which]) thread[which] = threadCreate(start, (void *)run, 0x4000, prio + 1, -2, false); // else while the game sleeps
    }
    return thread[which] != NULL;
}

bool usys_join(int which, uint32_t ms) {
    if (!thread[which]) return true;
    if (threadJoin(thread[which], (u64)ms * 1000000) != 0) return false; // a timeout is a positive result code
    threadFree(thread[which]);
    thread[which] = NULL;
    return true;
}

void usys_wait(uint32_t ms) { LightEvent_WaitTimeout(&wake, (s64)ms * 1000000); }
void usys_wake(void) { LightEvent_Signal(&wake); }

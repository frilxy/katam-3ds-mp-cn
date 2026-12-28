// What uds_link.c and uds_measure.c need from the console: the service itself, a thread and a clock.
// uds_sys_ctr.c is the real one, test/uds_fake.c the one for tests on the computer.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define USYS_NET_BYTES 0x108 // udsNetworkStruct
#define USYS_APPDATA_MAX 200
#define USYS_ALL 0xFFFF      // as an address: everybody

typedef struct {
    uint8_t net[USYS_NET_BYTES] __attribute__((aligned(8))); // as the service gave it, for usys_connect()
    uint32_t id;                 // of this network, never 0
    uint8_t nodes, nodes_max;
    uint8_t appdata[USYS_APPDATA_MAX];
    size_t appdata_len;
} UsysNet;

typedef struct {
    uint32_t status;
    uint16_t node, mask; // our id; bit 0 = node 1 is there ...
} UsysStatus;
enum { USYS_ST_NONE = 3, USYS_ST_HOST = 6, USYS_ST_CLIENT = 9 };

typedef int32_t UsysResult; // below 0: failed, a result code of the console
enum { USYS_NOT_NOW = 1 };  // usys_send(): could not go out at this moment. Counts as lost

// Main thread only, before the service starts: ends the debug link and closes its sockets. NULL or a reason.
const char *usys_prepare(void);

// These may take long and are called by one thread at a time.
UsysResult usys_init(void);
void usys_exit(void);
UsysResult usys_scan(uint8_t kind, UsysNet *out, int max, int *found);
UsysResult usys_create(uint8_t kind, int nodes_max, const void *appdata, size_t len);
UsysResult usys_connect(const UsysNet *net);
void usys_close(bool host); // ends or leaves the network

// Quick, and only while there is a network.
UsysResult usys_appdata(const void *data, size_t len);
UsysResult usys_block(bool block);
UsysResult usys_send(uint16_t to, const void *data, size_t len);
UsysResult usys_pull(void *buf, size_t cap, size_t *len, uint16_t *from); // len 0: nothing there
bool usys_wait_data(uint32_t us);  // until something has arrived; false: not within this time. Then fetch until nothing is left
bool usys_radio_wait(uint32_t ms); // until something has arrived or usys_radio_wake(), at most so long. False: neither
void usys_radio_wake(void);
bool usys_status_changed(void);    // since the last call
UsysResult usys_status(UsysStatus *out);
int usys_channel(void);

uint64_t usys_ticks(void);
extern const double usys_ticks_per_us;
uint32_t usys_ms(void);

// urgent: before the main thread, on its core. Otherwise behind it, or on a core with nothing to do.
enum { USYS_WORK, USYS_MEASURE, USYS_RADIO, USYS_THREADS }; // the first one is made by the main thread
bool usys_thread(int which, void (*run)(void), bool urgent); // false: no memory
bool usys_join(int which, uint32_t ms); // false: still running
void usys_wait(uint32_t ms);  // USYS_WORK: until usys_wake(), at most so long
void usys_wake(void);
void usys_sleep_us(uint32_t us);
void usys_lock(void); // for a few instructions only
void usys_unlock(void);

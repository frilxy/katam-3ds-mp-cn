// Local wireless, the part without a console: what is inside a frame and inside the beacon of a game,
// and the mailbox between the host's own client and the relay beside it. No 3DS header, tested on the computer.
#pragma once
#include "../nametag.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UDS_FRAME_MAX 1478  // the largest the service takes
#define UDS_PACKET_MAX 1200 // KN_MAX_DATAGRAM

// A frame is one or more times: length (2 bytes, low byte first), packet.
typedef struct {
    uint8_t data[UDS_FRAME_MAX];
    size_t len;
} UdsFrame;
bool uds_pack(UdsFrame *f, const uint8_t *packet, size_t len); // false: no more room, or not a packet

// Takes a received frame apart. All of it is checked first: one wrong length and nothing of it counts.
typedef struct {
    uint8_t data[UDS_FRAME_MAX];
    size_t len, at;
} UdsUnpack;
bool uds_unpack_begin(UdsUnpack *u, size_t len); // data holds len received bytes. False: not one of our frames
size_t uds_unpack(UdsUnpack *u, uint8_t *buf, size_t cap); // the next packet; 0 = that was all

// What a game says about itself to consoles that look for one. At most 200 bytes fit into a beacon.
typedef struct {
    uint8_t proto; // KN_VERSION
    uint8_t rom[8], build[8]; // the first bytes of both hashes
    char tag[NAMETAG_MAX + 1]; // the host's
    uint8_t players;
    bool started;
} UdsInfo;
#define UDS_INFO_BYTES 40
void uds_info_write(const UdsInfo *i, uint8_t out[UDS_INFO_BYTES]);
bool uds_info_read(const uint8_t *data, size_t len, UdsInfo *out); // false: not a game of this app, or damaged

// Packets or whole frames in memory. One thread puts, one thread takes, neither waits.
#define UDS_BOX_BYTES 16384u // a power of two
#define UDS_BOX_ITEM (2 + UDS_FRAME_MAX) // the largest: a node and its frame
typedef struct {
    uint8_t data[UDS_BOX_BYTES];
    uint32_t w, r; // free running; atomic
} UdsBox;
void uds_box_clear(UdsBox *b); // neither thread may be using it
bool uds_box_put(UdsBox *b, const uint8_t *packet, size_t len); // false: full, or too large
size_t uds_box_take(UdsBox *b, uint8_t *buf, size_t cap); // 0 = empty

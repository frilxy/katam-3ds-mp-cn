/* Test stand-in for the Python server, written from docs/PROTOCOL.md.
 * Socket-free. Not shipped. */
#ifndef RELAY_H
#define RELAY_H

#include "../proto.h"

enum { RELAY_HISTORY = 256, RELAY_CHECKS = 64 };

typedef struct {
    int present, dead;          /* dead: dropped during the game */
    uint64_t addr, token;
    uint32_t nonce, last_rx;
    kn_tag tag;
    uint8_t bitmap[KN_BITMAP_SIZE];
    uint32_t sent_at[KN_MAX_CHUNKS];
    int loaded, start_acked;
    uint32_t next, cpu_frame;
    uint16_t keys[RELAY_HISTORY];
    uint8_t drop_acked;         /* bit per dropped slot this client has acked */
} relay_client;

typedef struct {
    void (*send)(void *user, uint64_t addr, const uint8_t *data, size_t len);
    void *user;
    uint64_t rng;
    relay_client c[KN_SLOTS];
    uint8_t state, player_mask;
    uint8_t rom[20], build[16];
    uint32_t seq, game_id, seed;
    uint32_t last_lobby, last_ping, last_repeat;
    uint8_t save[KN_SAVE_MAX];
    uint32_t save_len, save_crc;
    int save_complete, uploader, upload_ack_due;
    uint8_t save_bitmap[KN_BITMAP_SIZE];
    struct { uint32_t frame; uint8_t mask; uint64_t hash[KN_SLOTS]; } checks[RELAY_CHECKS];
    int desync_left;            /* repeats still to send */
    kn_msg desync_msg;
    /* for assertions */
    uint32_t bad_packets, gaps, contradictions, overruns, checks_compared, desyncs;
} relay;

void relay_init(relay *r, uint64_t rng_seed,
                void (*send)(void *, uint64_t, const uint8_t *, size_t), void *user);
void relay_recv(relay *r, uint64_t addr, const uint8_t *data, size_t len, uint32_t now_ms);
void relay_update(relay *r, uint32_t now_ms);

#endif

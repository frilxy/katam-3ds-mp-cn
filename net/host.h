/* The server's part of docs/PROTOCOL.md, for a console that hosts a game over
 * local wireless (LOCAL_WIRELESS.md). It does what server/katam_server.py does and
 * passes the same tests. No sockets, clocks, threads or allocation.
 *
 * An address is any number that stays the same for one console, here its node.
 * Differences from the server: an address cannot be forged and never changes, so a
 * packet counts only from the address that joined, and there is no log.
 *
 * Each turn:  kn_host_recv() for every packet that waits, from the host's own
 *             client too, then kn_host_update().
 * Inputs are passed on from inside kn_host_recv(). The sooner it gets them, the
 * less the others have to correct. */
#ifndef KN_HOST_H
#define KN_HOST_H

#include "proto.h"

enum {
    KN_HOST_HISTORY = 256,      /* inputs kept per player, to check repeats against */
    KN_HOST_CHECKS = 32,        /* frames with checksums that still miss a player */
    KN_HOST_BYES = 8,
    KN_HOST_PINGS = 5,          /* unanswered PINGs remembered per player, one a second */
    KN_HOST_MAX_AHEAD = 32      /* frames ahead of the slowest other player */
};

typedef struct {
    /* May collect packets for one address, but not hold them back for longer than this turn. */
    void (*send)(void *send_user, uint64_t addr, const uint8_t *data, size_t len);
    void *send_user;
    uint8_t *save_buf;          /* KN_SAVE_MAX bytes, must outlive the host */
    uint64_t seed;              /* different every time: tokens, game number and the game's seed */
    uint64_t own_addr;          /* the host's own client: its latency is 0. 0 = there is none */
} kn_host_config;

typedef struct {
    enum { KN_HOST_FREE, KN_HOST_JOINING, KN_HOST_PRESENT, KN_HOST_GONE } is;   /* GONE: left the running game */
    uint64_t addr, token;
    uint32_t nonce, joined_at, last_rx, last_ping;
    uint32_t progress_at;       /* when it last brought the transfer or game along */
    kn_tag tag;
    uint8_t rom[20], build[16], max_rollback;
    struct { uint32_t stamp, at; int open; } pings[KN_HOST_PINGS];
    unsigned ping_next;
    int have_rtt;
    uint32_t rtt_ms;            /* for display only */
    /* choices as sent, not checked */
    uint8_t colour, has_treasures, treasures[KN_TREASURES_SIZE];
    uint16_t colour_seq, treasures_seq;
    uint32_t told_at;           /* when a choice of this player last made us send LOBBY */
    int choice_waits;           /* a newer one has not gone out yet */
    /* save */
    int loaded;
    uint8_t held[KN_BITMAP_SIZE], ever[KN_BITMAP_SIZE], sent[KN_BITMAP_SIZE];
    uint32_t sent_at[KN_MAX_CHUNKS], last_chunk;
    /* game */
    int started;
    uint32_t last_start;
    uint32_t next;              /* one past the newest input held; for GONE its first CPU frame */
    uint16_t keys[KN_HOST_HISTORY];
    uint8_t why;                /* GONE: kn_gone_reason */
    uint8_t drop_waits;         /* GONE: who has not acknowledged that yet */
    uint32_t last_drop;
} kn_host_client;

typedef struct {
    uint32_t bad_packets;                   /* malformed */
    uint32_t gaps, contradictions, overruns;    /* inputs refused */
    uint32_t checks_compared, desyncs;
} kn_host_stats;

typedef struct {
    kn_host_config cfg;
    kn_host_stats stats;
    uint64_t rng;
    kn_host_client c[KN_SLOTS];
    uint8_t state;                          /* kn_lobby_state */
    int closed;
    uint32_t seq, last_lobby, lobby_left;
    uint8_t uploader;
    uint32_t save_len, save_crc;
    unsigned chunks, missing;
    int save_ready;
    uint8_t arrived[KN_BITMAP_SIZE];
    uint32_t game_id, seed, game_crc;
    uint8_t player_mask, limits[KN_SLOTS], colours[KN_SLOTS];
    uint8_t has_treasures, treasures[KN_TREASURES_SIZE];    /* of whoever leads or sends the save */
    struct { uint32_t frame; uint8_t mask; uint64_t hash[KN_SLOTS]; } checks[KN_HOST_CHECKS];
    int desync_sent, desync_left;
    uint32_t next_desync;
    kn_desync_msg desync;
    struct { uint64_t addr, token; uint8_t reason, left; uint32_t next; } byes[KN_HOST_BYES];  /* the last ones stay: see remind() in host.c */
} kn_host;

int kn_host_init(kn_host *h, const kn_host_config *cfg);    /* 0, or -1 if something is missing */
void kn_host_recv(kn_host *h, uint64_t addr, const uint8_t *data, size_t len, uint32_t now_ms);
void kn_host_update(kn_host *h, uint32_t now_ms);

/* The console at addr is out of reach: the others need not wait for the timeout. */
void kn_host_lost(kn_host *h, uint64_t addr, uint32_t now_ms);

/* Ends it for everyone. The BYE goes out 3 times, 20 ms apart: keep calling
 * kn_host_update() until kn_host_flushed() returns 1. */
void kn_host_close(kn_host *h, uint32_t now_ms);
int kn_host_flushed(const kn_host *h);

uint8_t kn_host_present(const kn_host *h);  /* bit per player who is in it now */

#endif

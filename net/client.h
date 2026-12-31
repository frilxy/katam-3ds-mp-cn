/* Connection state machine for docs/PROTOCOL.md. Socket-free: feed it incoming
 * datagrams and the time, it sends through a callback. No allocation.
 *
 * now_ms is any monotonic millisecond clock; wrap-around is fine. Call
 * kn_client_update() about once per frame, also in the lobby. */
#ifndef KN_CLIENT_H
#define KN_CLIENT_H

#include "proto.h"

typedef enum {
    KN_IDLE,
    KN_JOINING,         /* HELLO sent, waiting for an answer */
    KN_LOBBY_JOINED,    /* in the lobby */
    KN_REQUESTING,      /* leader pressed Start, server has not reacted yet */
    KN_UPLOADING,       /* leader: sending the save, then waiting for START */
    KN_DOWNLOADING,     /* others: receiving the save, then waiting for START */
    KN_PLAYING,
    /* final states; call kn_client_join() to try again */
    KN_REFUSED,         /* see kn_client_error_text() */
    KN_TIMED_OUT,
    KN_LEFT,
    KN_SERVER_ENDED,    /* the server said BYE */
    KN_FAILED           /* the game or the rollback session rejected something */
} kn_state;

typedef enum {
    /* Load the save, seed the game, be ready to run frame 0. Return nonzero if
     * that is impossible. */
    KN_EV_START,
    KN_EV_INPUT,        /* a peer's INPUT */
    KN_EV_DROP,         /* a player became CPU; may repeat. Nonzero = contradiction */
    KN_EV_DESYNC        /* the server saw different checksums; informational */
} kn_event_type;

typedef struct {
    kn_event_type type;
    union {
        struct {
            uint32_t seed;
            uint8_t my_slot, player_mask;
            const uint8_t *max_rollback;    /* everybody's, KN_SLOTS of them */
            const uint8_t *save;
            uint32_t save_len;
        } start;
        struct { uint8_t slot; const kn_input_msg *msg; } input;
        const kn_drop_msg *drop;
        const kn_desync_msg *desync;
    } u;
} kn_event;

typedef struct {
    uint8_t rom_sha1[20], build_hash[16];
    char tag[KN_TAG_MAX + 1];
    uint8_t max_rollback;           /* what we tell the others we can do, 1..KN_MAX_ROLLBACK */
    uint8_t *save_buf;              /* KN_SAVE_MAX bytes, must outlive the client */
    void (*send)(void *send_user, const uint8_t *data, size_t len);
    void *send_user;
    int (*event)(void *event_user, const kn_event *ev);
    void *event_user;
} kn_client_config;

/* Running totals since kn_client_join. INPUT packets carry no sequence number,
 * so lost is an estimate: frames skipped by a peer's newest input, less the
 * packets that turned up late. */
typedef struct {
    uint32_t packets_in, packets_out, bytes_in, bytes_out;
    uint32_t rejected;                      /* malformed, wrong token or wrong sender */
    uint32_t input_late, input_lost;    /* lost is an estimate, low with strong jitter */
} kn_client_stats;

typedef struct {
    kn_client_config cfg;
    kn_client_stats stats;
    uint32_t input_end[KN_SLOTS], input_skipped;
    kn_state state;
    uint32_t nonce;
    uint64_t token;
    uint8_t slot;                   /* KN_SLOT_NONE until welcomed */
    uint32_t last_rx, last_hello, last_ping, last_request, asked_at;    /* asked_at: the first PING since the last PONG */
    unsigned hellos, answers;       /* HELLOs sent, WELCOMEs and REFUSEs received */
    int ping_sent, unanswered, request_sent;

    int have_lobby;
    kn_lobby_msg lobby;

    int byes_left;
    uint32_t last_bye;
    uint8_t bye_reason, server_bye_reason;
    int cancelling;                 /* left with a HELLO unanswered: it may still get us a slot */
    uint32_t cancelled_at;

    uint8_t refuse_reason;
    char refuse_text[KN_TEXT_MAX + 1];

    int have_rtt;
    uint32_t rtt_ms, last_rtt;      /* smoothed; the last one as measured */
    uint32_t pongs;                 /* how often last_rtt was measured */

    uint32_t save_len, save_crc;
    unsigned chunk_total, chunk_done, chunk_next;
    uint8_t bitmap[KN_BITMAP_SIZE]; /* upload: acked by server; download: held */
    uint32_t chunk_sent_at[KN_MAX_CHUNKS];
    uint8_t chunk_sent[KN_BITMAP_SIZE];
    uint32_t upload_clock;
    uint32_t chunk_good_at;         /* download: last chunk of the current save */
    unsigned chunk_strange;         /* download: chunks of another save since then */
    int save_ready, ack_due;

    uint32_t game_id;
    uint8_t player_mask, dropped_mask, gone_reason[KN_SLOTS];
    /* This player's own choices, and when each was sent last. seq 0 = none yet. */
    uint8_t colour, has_treasures, treasures[KN_TREASURES_SIZE];
    uint16_t colour_seq, treasures_seq;
    int colour_sent, treasures_sent;
    uint32_t colour_at, treasures_at;
    uint8_t colour_picks[KN_SLOTS], start_colour[KN_SLOTS];     /* the second: from START, for the game */
    int desync;                     /* 1 once the server reported one */
    kn_desync_msg desync_info;
} kn_client;

/* Returns 0, or -1 for an invalid nametag or rollback limit, or a missing callback/buffer. */
int kn_client_init(kn_client *c, const kn_client_config *cfg);

/* Starts joining. nonce must be different for every attempt (use a random value). */
int kn_client_join(kn_client *c, uint32_t nonce, uint32_t now_ms);

/* Leader only, with 2+ players present. Copies the save. Returns 0 if accepted. */
int kn_client_start(kn_client *c, const uint8_t *save, uint32_t len, uint32_t now_ms);

/* Sends BYE and stops. BYE goes out 3 times, 20 ms apart. Without an answer to
 * a HELLO the server may still give us a slot: then BYE follows a WELCOME that
 * comes within 600 ms. So before closing the socket, keep calling kn_client_recv()
 * and kn_client_update() until kn_client_flushed() returns 1. Closing at once only
 * makes the others wait for the server's timeout. */
void kn_client_leave(kn_client *c, kn_client_bye reason, uint32_t now_ms);
int kn_client_flushed(const kn_client *c);

/* What the Collection Room shows and this player's own spray paint. From kn_client_join()
 * until START; calling again with the same value does nothing. Sent at once and repeated until
 * the server has the latest one. treasures: KN_TREASURES_SIZE bytes, NULL = no save chosen;
 * they count while this client is the leader. */
void kn_client_set_treasures(kn_client *c, const uint8_t *treasures, uint32_t now_ms);
void kn_client_set_colour(kn_client *c, uint8_t colour, uint32_t now_ms);

void kn_client_recv(kn_client *c, const uint8_t *data, size_t len, uint32_t now_ms);
void kn_client_update(kn_client *c, uint32_t now_ms);

/* While playing. game_id is filled in here. */
void kn_client_send_input(kn_client *c, kn_input_msg *in);
void kn_client_send_checksum(kn_client *c, uint32_t frame, uint64_t hash);

/* ---- for the UI ---- */
kn_state kn_client_state(const kn_client *c);
int kn_client_slot(const kn_client *c);             /* 0..3, or -1 */
int kn_client_leader(const kn_client *c);           /* 0..3, or -1 */
int kn_client_can_start(const kn_client *c);
uint8_t kn_client_present(const kn_client *c);      /* bit per occupied slot */
const char *kn_client_tag(const kn_client *c, int slot);    /* "" if empty */
const kn_client_stats *kn_client_get_stats(const kn_client *c);
int kn_client_rtt_ms(const kn_client *c);           /* to the server; -1 if unknown */
/* The last round trip as measured, -1 if unknown. */
int kn_client_delay_ms(const kn_client *c);
/* How long the way to the server or back has been dead: 0 to a few hundred on a good link, over
 * 1000 = trouble of this console's own connection. Counts from the last packet heard and from
 * the last answered PING, so it also shows if only our packets get lost. */
uint32_t kn_client_silent_ms(const kn_client *c, uint32_t now_ms);
void kn_client_ping_soon(kn_client *c);     /* the next kn_client_update() sends a PING */
int kn_client_ping_ms(const kn_client *c, int slot);    /* the same for any player; -1 if unknown or empty */
/* The leader's treasures, NULL while it has chosen no save. Own choices count at once, here and
 * in the colours. */
const uint8_t *kn_client_treasures(const kn_client *c);
/* 0..KN_PAINTS - 1 or KN_COLOUR_OWN. In the lobby what the treasures allow now, in the game what START said. */
uint8_t kn_client_colour(const kn_client *c, int slot);
/* Goes up by one whenever the player in that slot chooses another colour, not if the treasures
 * change it or somebody else takes the slot. */
uint8_t kn_client_colour_picks(const kn_client *c, int slot);
void kn_client_save_progress(const kn_client *c, unsigned *done, unsigned *total);
int kn_client_gone(const kn_client *c, int slot);       /* why it left the running game: kn_gone_reason, or -1 */
/* Plain text for the final states; "" otherwise. */
const char *kn_client_error_text(const kn_client *c);

#endif

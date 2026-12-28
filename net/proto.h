/* Wire codec for docs/PROTOCOL.md version 3. No I/O, no allocation, no
 * alignment or endianness assumptions. */
#ifndef KN_PROTO_H
#define KN_PROTO_H

#include <stddef.h>
#include <stdint.h>

enum {
    KN_VERSION = 3,
    KN_DEFAULT_PORT = 27885,
    KN_MAX_DATAGRAM = 1200,
    KN_HEADER_SIZE = 16,
    KN_HELLO_MIN = 128,
    KN_SLOTS = 4,
    KN_SLOT_NONE = 0xFF,
    KN_TAG_MAX = 12,
    KN_TEXT_MAX = 64,
    KN_CHUNK_SIZE = 1024,
    KN_SAVE_MAX = 131072,
    KN_MAX_CHUNKS = 128,
    KN_BITMAP_SIZE = 16,
    KN_MAX_KEYS = 64,
    KN_MAX_ROLLBACK = 24,       /* highest limit a client may announce */
    KN_KEYS_VALID = 0x03FF,
    KN_PING_UNKNOWN = 0xFFFF,   /* in LOBBY: not measured yet, or nobody there */
    KN_TREASURES_SIZE = 36,     /* the game's gTreasures */
    KN_SAVE_PAINTS = 14,        /* colours 0..13: the game's spray paints, found in the save */
    KN_PAINTS = 24,             /* all colours; 14..23 are there from the start, for everybody */
    KN_COLOUR_OWN = 0xFF        /* the slot's own colour */
};

typedef enum {
    KN_HELLO = 1, KN_WELCOME, KN_REFUSE, KN_LOBBY, KN_PING, KN_PONG,
    KN_START_REQ, KN_SAVE_CHUNK, KN_SAVE_ACK, KN_START, KN_START_ACK,
    KN_INPUT, KN_DROP, KN_DROP_ACK, KN_CHECKSUM, KN_DESYNC, KN_BYE,
    KN_INPUTS, KN_COLOUR, KN_TREASURES
} kn_type;

typedef enum {
    KN_REFUSE_VERSION = 1, KN_REFUSE_ROM, KN_REFUSE_BUILD, KN_REFUSE_FULL,
    KN_REFUSE_STARTED, KN_REFUSE_TAG
} kn_refuse_reason;

typedef enum { KN_BYE_LEFT, KN_BYE_APP_CLOSED, KN_BYE_ERROR } kn_client_bye;
typedef enum {
    KN_BYE_SERVER_CLOSED,
    KN_BYE_TIMED_OUT,           /* nothing heard for 12 s, in the lobby 5 s */
    KN_BYE_BEHIND,              /* no new inputs for 25 s while the others waited */
    KN_BYE_SAVE_STALLED,        /* its part of the save transfer stood still for 25 s */
    KN_BYE_TOO_LATE,            /* its first packet came after its slot was gone */
    KN_BYE_UNKNOWN              /* the server knows no such client: it was restarted */
} kn_server_bye;

/* Why a player became computer-controlled. The first three are the client's own BYE reasons. */
typedef enum {
    KN_GONE_LEFT, KN_GONE_APP_CLOSED, KN_GONE_ERROR,
    KN_GONE_TIMED_OUT, KN_GONE_BEHIND,
    KN_GONE_UNREACHABLE         /* local wireless: the node is gone */
} kn_gone_reason;

typedef enum { KN_LOBBY_WAITING, KN_LOBBY_SENDING, KN_LOBBY_IN_GAME } kn_lobby_state;

typedef struct {
    uint8_t len;                  /* 0 = no player in this slot */
    char text[KN_TAG_MAX + 1];    /* NUL-terminated */
} kn_tag;

typedef struct {
    uint32_t game_id, first_frame, ack[KN_SLOTS];
    int8_t advantage;
    uint8_t count;
    uint16_t keys[KN_MAX_KEYS];
} kn_input_msg;

/* The latest INPUT of several players in one packet, for a player whose connection is jammed. */
typedef struct {
    uint8_t count;                  /* 1 .. KN_SLOTS - 1, every slot at most once */
    uint8_t slot[KN_SLOTS - 1];
    kn_input_msg msg[KN_SLOTS - 1]; /* all with the same game_id */
} kn_inputs_msg;

typedef struct {
    uint32_t game_id, cpu_frame, first_frame;
    uint8_t slot, reason, count;    /* reason: kn_gone_reason, or a newer one */
    uint16_t keys[KN_MAX_KEYS];
} kn_drop_msg;

typedef struct {
    uint32_t seq;
    uint8_t state, present_mask, leader_slot, loaded_mask;
    kn_tag tags[KN_SLOTS];
    uint16_t ping_ms[KN_SLOTS];     /* round trip between each player and the server, for display only */
    uint32_t desync_frame;          /* 0, or the frame of this game's DESYNC, for who missed it */
    uint8_t colour[KN_SLOTS];       /* what the treasures allow: 0..KN_PAINTS - 1 or KN_COLOUR_OWN */
    uint16_t colour_seq[KN_SLOTS], treasures_seq[KN_SLOTS];     /* the last choice of each player that arrived */
    uint8_t has_treasures;          /* 0: the leader has not chosen a save */
    uint8_t treasures[KN_TREASURES_SIZE];
} kn_lobby_msg;

typedef struct {
    uint32_t game_id, frame;
    uint8_t present_mask;
    uint64_t hash[KN_SLOTS];
} kn_desync_msg;

typedef struct {
    uint8_t version, type, slot;
    uint64_t token;
    union {
        struct { uint32_t nonce; uint8_t rom_sha1[20], build_hash[16]; kn_tag tag; uint8_t max_rollback; } hello;
        struct { uint32_t nonce; uint8_t slot, max_players; } welcome;
        struct { uint32_t nonce; uint8_t reason, text_len; char text[KN_TEXT_MAX + 1]; } refuse;
        kn_lobby_msg lobby;
        struct { uint32_t stamp; } ping;           /* PING and PONG */
        struct { uint32_t save_len, save_crc32; } start_req;
        struct {
            uint32_t save_crc32, save_len;
            uint16_t index, count, data_len;
            const uint8_t *data;                   /* decode: points into the datagram */
        } chunk;
        struct { uint32_t save_crc32; uint8_t bitmap[KN_BITMAP_SIZE]; } save_ack;
        struct { uint32_t game_id, seed, save_crc32; uint8_t player_mask, max_rollback[KN_SLOTS], colour[KN_SLOTS]; } start;
        struct { uint32_t game_id; } start_ack;
        kn_input_msg input;
        kn_inputs_msg inputs;
        kn_drop_msg drop;
        struct { uint32_t game_id; uint8_t slot; } drop_ack;
        struct { uint32_t game_id, frame; uint64_t hash; } checksum;
        kn_desync_msg desync;
        struct { uint8_t reason; } bye;
        struct { uint16_t seq; uint8_t colour; } colour;    /* any value: the server checks it */
        struct { uint16_t seq; uint8_t present, data[KN_TREASURES_SIZE]; } treasures;
    } u;
} kn_msg;

typedef enum {
    KN_OK = 0,
    KN_ERR_LENGTH,
    KN_ERR_MAGIC,
    KN_ERR_TYPE,
    KN_ERR_FIELD,
    /* Wrong version. For HELLO and REFUSE the message is still filled in, so a
     * server can refuse an old client and an old client can show the refusal. */
    KN_ERR_VERSION
} kn_err;

/* Fills *m. Accepts only exact lengths and in-range fields. */
kn_err kn_decode(kn_msg *m, const uint8_t *data, size_t len);

/* Returns the datagram length, or 0 if the message is invalid (anything
 * kn_decode would reject) or does not fit. m->version is ignored. */
size_t kn_encode(const kn_msg *m, uint8_t *out, size_t cap);

/* 1 if the nametag is 1..12 allowed characters with no outer spaces. */
int kn_tag_valid(const char *text, size_t len);

/* 1 if colour is a spray paint that everybody has, or one that these treasures hold. NULL: no save chosen. */
int kn_has_paint(const uint8_t *treasures, uint8_t colour);

/* CRC-32 as in zlib (Python: zlib.crc32). */
uint32_t kn_crc32(const uint8_t *data, size_t len);

unsigned kn_chunk_count(uint32_t save_len);
unsigned kn_chunk_len(uint32_t save_len, unsigned index);

#endif

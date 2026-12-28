#include "proto.h"

#include <string.h>

static const uint8_t MAGIC[4] = { 'K', 'A', 'M', 'P' };

/* ---- little-endian cursors ---- */

static void put(uint8_t **p, uint64_t v, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; i++) {
        *(*p)++ = (uint8_t)(v & 0xFF);
        v >>= 8;
    }
}

static void put_bytes(uint8_t **p, const void *src, size_t n)
{
    memcpy(*p, src, n);
    *p += n;
}

static void put_zero(uint8_t **p, size_t n)
{
    memset(*p, 0, n);
    *p += n;
}

static uint64_t get(const uint8_t **p, unsigned bytes)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < bytes; i++)
        v |= (uint64_t)(*(*p)++) << (8 * i);
    return v;
}

#define GET8(p)  ((uint8_t)get(p, 1))
#define GET16(p) ((uint16_t)get(p, 2))
#define GET32(p) ((uint32_t)get(p, 4))

static void get_bytes(const uint8_t **p, void *dst, size_t n)
{
    memcpy(dst, *p, n);
    *p += n;
}

/* ---- helpers ---- */

int kn_tag_valid(const char *t, size_t len)
{
    if (len < 1 || len > KN_TAG_MAX || t[0] == ' ' || t[len - 1] == ' ')
        return 0;
    for (size_t i = 0; i < len; i++) {
        char c = t[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.';
        if (!ok)
            return 0;
    }
    return 1;
}

int kn_has_paint(const uint8_t *treasures, uint8_t colour)
{
    if (colour >= KN_SAVE_PAINTS)
        return colour < KN_PAINTS;
    return treasures && (treasures[20 + colour / 8] >> (colour % 8) & 1);
}

uint32_t kn_crc32(const uint8_t *data, size_t len)
{
    static const uint32_t nibble[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
        0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
    };
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c ^= data[i];
        c = (c >> 4) ^ nibble[c & 15];
        c = (c >> 4) ^ nibble[c & 15];
    }
    return ~c;
}

unsigned kn_chunk_count(uint32_t save_len)
{
    return (unsigned)((save_len + KN_CHUNK_SIZE - 1) / KN_CHUNK_SIZE);
}

unsigned kn_chunk_len(uint32_t save_len, unsigned index)
{
    uint32_t off = (uint32_t)index * KN_CHUNK_SIZE;
    if (off >= save_len)
        return 0;
    return save_len - off < KN_CHUNK_SIZE ? (unsigned)(save_len - off) : (unsigned)KN_CHUNK_SIZE;
}

/* Body length for a type: exact, or the fixed part for the variable ones. */
static size_t body_size(unsigned type)
{
    switch (type) {
    case KN_HELLO:      return KN_HELLO_MIN - KN_HEADER_SIZE;
    case KN_WELCOME:    return 6;
    case KN_REFUSE:     return 6 + KN_TEXT_MAX;
    case KN_LOBBY:      return 8 + KN_SLOTS * (1 + KN_TAG_MAX + 2) + 4 + KN_SLOTS * 5 + 1 + KN_TREASURES_SIZE;
    case KN_PING:
    case KN_PONG:       return 4;
    case KN_START_REQ:  return 8;
    case KN_SAVE_CHUNK: return 14;
    case KN_SAVE_ACK:   return 4 + KN_BITMAP_SIZE;
    case KN_START:      return 16 + 2 * KN_SLOTS;
    case KN_START_ACK:  return 4;
    case KN_INPUT:      return 26;
    case KN_DROP:       return 15;
    case KN_DROP_ACK:   return 5;
    case KN_CHECKSUM:   return 16;
    case KN_DESYNC:     return 12 + 8 * KN_SLOTS;
    case KN_BYE:        return 1;
    case KN_INPUTS:     return 5;
    case KN_COLOUR:     return 3;
    case KN_TREASURES:  return 3 + KN_TREASURES_SIZE;
    default:            return 0;
    }
}

/* ---- decode ---- */

static int slot_ok(const kn_msg *m)
{
    int player = m->slot < KN_SLOTS, none = m->slot == KN_SLOT_NONE;
    switch (m->type) {
    case KN_HELLO: case KN_WELCOME: case KN_REFUSE: case KN_LOBBY:
    case KN_START: case KN_DROP: case KN_DESYNC: case KN_INPUTS:
        return none;
    case KN_PING: case KN_PONG: case KN_SAVE_CHUNK: case KN_SAVE_ACK: case KN_BYE:
        return none || player;
    default:                        /* client messages, and forwarded INPUT */
        return player;
    }
}

static int token_ok(const kn_msg *m)
{
    int zero = m->token == 0;
    return (m->type == KN_HELLO || m->type == KN_REFUSE) ? zero : !zero;
}

static int get_keys(const uint8_t **p, uint16_t *keys, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        keys[i] = GET16(p);
        if (keys[i] & ~(unsigned)KN_KEYS_VALID)
            return 0;
    }
    return 1;
}

/* An INPUT body after its game_id. INPUT_FIXED: its length without the keys. */
enum { INPUT_FIXED = 4 + 4 * KN_SLOTS + 2 };

static kn_err get_input(const uint8_t **p, const uint8_t *end, kn_input_msg *in)
{
    if (end - *p < INPUT_FIXED)
        return KN_ERR_LENGTH;
    in->first_frame = GET32(p);
    for (int i = 0; i < KN_SLOTS; i++)
        in->ack[i] = GET32(p);
    unsigned adv = GET8(p);
    in->advantage = (int8_t)(adv < 128 ? (int)adv : (int)adv - 256);
    in->count = GET8(p);
    if (end - *p < 2 * in->count)
        return KN_ERR_LENGTH;
    if (in->count < 1 || in->count > KN_MAX_KEYS || in->first_frame > UINT32_MAX - in->count ||
        !get_keys(p, in->keys, in->count))
        return KN_ERR_FIELD;
    return KN_OK;
}

static int get_tag(const uint8_t **p, kn_tag *t, int may_be_empty)
{
    t->len = GET8(p);
    if (t->len > KN_TAG_MAX)
        return 0;
    get_bytes(p, t->text, KN_TAG_MAX);
    memset(t->text + t->len, 0, sizeof t->text - t->len);
    return t->len ? kn_tag_valid(t->text, t->len) : may_be_empty;
}

static int colour_ok(uint8_t colour) { return colour < KN_PAINTS || colour == KN_COLOUR_OWN; }
static int limit_ok(uint8_t frames) { return frames >= 1 && frames <= KN_MAX_ROLLBACK; }

kn_err kn_decode(kn_msg *m, const uint8_t *data, size_t len)
{
    memset(m, 0, sizeof *m);
    if (len < KN_HEADER_SIZE || len > KN_MAX_DATAGRAM)
        return KN_ERR_LENGTH;
    if (memcmp(data, MAGIC, 4) != 0)
        return KN_ERR_MAGIC;

    const uint8_t *p = data + 4;
    m->version = GET8(&p);
    m->type = GET8(&p);
    m->slot = GET8(&p);
    p++;                            /* flags: ignored by receivers */
    m->token = get(&p, 8);

    int readable = m->type == KN_HELLO || m->type == KN_REFUSE;
    if (m->version != KN_VERSION && !readable)
        return KN_ERR_VERSION;
    size_t need = body_size(m->type), body = len - KN_HEADER_SIZE;
    if (need == 0)
        return KN_ERR_TYPE;
    int variable = m->type == KN_HELLO || m->type == KN_SAVE_CHUNK ||
                   m->type == KN_INPUT || m->type == KN_INPUTS || m->type == KN_DROP;
    if (body < need || (!variable && body != need))
        return KN_ERR_LENGTH;
    if (!slot_ok(m) || !token_ok(m))
        return KN_ERR_FIELD;

    switch (m->type) {
    case KN_HELLO:
        m->u.hello.nonce = GET32(&p);
        get_bytes(&p, m->u.hello.rom_sha1, 20);
        get_bytes(&p, m->u.hello.build_hash, 16);
        if (!get_tag(&p, &m->u.hello.tag, 0))
            return KN_ERR_FIELD;
        m->u.hello.max_rollback = GET8(&p);
        if (m->version == KN_VERSION && !limit_ok(m->u.hello.max_rollback))
            return KN_ERR_FIELD;
        break;
    case KN_WELCOME:
        m->u.welcome.nonce = GET32(&p);
        m->u.welcome.slot = GET8(&p);
        m->u.welcome.max_players = GET8(&p);
        if (m->u.welcome.slot >= KN_SLOTS || m->u.welcome.max_players != KN_SLOTS)
            return KN_ERR_FIELD;
        break;
    case KN_REFUSE:
        m->u.refuse.nonce = GET32(&p);
        m->u.refuse.reason = GET8(&p);
        m->u.refuse.text_len = GET8(&p);
        if (m->u.refuse.reason == 0 || m->u.refuse.text_len > KN_TEXT_MAX)
            return KN_ERR_FIELD;
        get_bytes(&p, m->u.refuse.text, m->u.refuse.text_len);
        break;
    case KN_LOBBY:
        m->u.lobby.seq = GET32(&p);
        m->u.lobby.state = GET8(&p);
        m->u.lobby.present_mask = GET8(&p);
        m->u.lobby.leader_slot = GET8(&p);
        m->u.lobby.loaded_mask = GET8(&p);
        if (m->u.lobby.state > KN_LOBBY_IN_GAME || m->u.lobby.present_mask > 15 ||
            m->u.lobby.leader_slot >= KN_SLOTS || m->u.lobby.loaded_mask > 15)
            return KN_ERR_FIELD;
        for (int i = 0; i < KN_SLOTS; i++)
            if (!get_tag(&p, &m->u.lobby.tags[i], !(m->u.lobby.present_mask >> i & 1)))
                return KN_ERR_FIELD;
        for (int i = 0; i < KN_SLOTS; i++)
            m->u.lobby.ping_ms[i] = GET16(&p);
        m->u.lobby.desync_frame = GET32(&p);
        for (int i = 0; i < KN_SLOTS; i++) {
            m->u.lobby.colour[i] = GET8(&p);
            if (!colour_ok(m->u.lobby.colour[i]))
                return KN_ERR_FIELD;
        }
        for (int i = 0; i < KN_SLOTS; i++)
            m->u.lobby.colour_seq[i] = GET16(&p);
        for (int i = 0; i < KN_SLOTS; i++)
            m->u.lobby.treasures_seq[i] = GET16(&p);
        m->u.lobby.has_treasures = GET8(&p);
        if (m->u.lobby.has_treasures > 1)
            return KN_ERR_FIELD;
        get_bytes(&p, m->u.lobby.treasures, KN_TREASURES_SIZE);
        break;
    case KN_PING:
    case KN_PONG:
        m->u.ping.stamp = GET32(&p);
        break;
    case KN_START_REQ:
        m->u.start_req.save_len = GET32(&p);
        m->u.start_req.save_crc32 = GET32(&p);
        if (m->u.start_req.save_len < 1 || m->u.start_req.save_len > KN_SAVE_MAX)
            return KN_ERR_FIELD;
        break;
    case KN_SAVE_CHUNK:
        m->u.chunk.save_crc32 = GET32(&p);
        m->u.chunk.save_len = GET32(&p);
        m->u.chunk.index = GET16(&p);
        m->u.chunk.count = GET16(&p);
        m->u.chunk.data_len = GET16(&p);
        m->u.chunk.data = p;
        if (body != need + m->u.chunk.data_len)
            return KN_ERR_LENGTH;
        if (m->u.chunk.save_len < 1 || m->u.chunk.save_len > KN_SAVE_MAX ||
            m->u.chunk.count != kn_chunk_count(m->u.chunk.save_len) ||
            m->u.chunk.index >= m->u.chunk.count ||
            m->u.chunk.data_len != kn_chunk_len(m->u.chunk.save_len, m->u.chunk.index))
            return KN_ERR_FIELD;
        break;
    case KN_SAVE_ACK:
        m->u.save_ack.save_crc32 = GET32(&p);
        get_bytes(&p, m->u.save_ack.bitmap, KN_BITMAP_SIZE);
        break;
    case KN_START:
        m->u.start.game_id = GET32(&p);
        m->u.start.seed = GET32(&p);
        m->u.start.player_mask = GET8(&p);
        p += 3;
        m->u.start.save_crc32 = GET32(&p);
        if (m->u.start.player_mask == 0 || m->u.start.player_mask > 15)
            return KN_ERR_FIELD;
        get_bytes(&p, m->u.start.max_rollback, KN_SLOTS);
        for (int i = 0; i < KN_SLOTS; i++)
            if (m->u.start.player_mask >> i & 1 ? !limit_ok(m->u.start.max_rollback[i]) : m->u.start.max_rollback[i] != 0)
                return KN_ERR_FIELD;
        get_bytes(&p, m->u.start.colour, KN_SLOTS);
        for (int i = 0; i < KN_SLOTS; i++)
            if (m->u.start.player_mask >> i & 1 ? !colour_ok(m->u.start.colour[i]) : m->u.start.colour[i] != KN_COLOUR_OWN)
                return KN_ERR_FIELD;
        break;
    case KN_START_ACK:
        m->u.start_ack.game_id = GET32(&p);
        break;
    case KN_INPUT: {
        if (body != need + 2u * data[KN_HEADER_SIZE + 4 + INPUT_FIXED - 1])
            return KN_ERR_LENGTH;
        m->u.input.game_id = GET32(&p);
        kn_err err = get_input(&p, data + len, &m->u.input);
        if (err != KN_OK)
            return err;
        break;
    }
    case KN_INPUTS: {
        kn_inputs_msg *all = &m->u.inputs;
        uint32_t game_id = GET32(&p);
        unsigned seen = 0;
        all->count = GET8(&p);
        if (all->count < 1 || all->count > KN_SLOTS - 1)
            return KN_ERR_FIELD;
        for (int i = 0; i < all->count; i++) {
            if (p == data + len)
                return KN_ERR_LENGTH;
            unsigned slot = GET8(&p);
            if (slot >= KN_SLOTS || (seen >> slot & 1))
                return KN_ERR_FIELD;
            seen |= 1u << slot;
            all->slot[i] = (uint8_t)slot;
            all->msg[i].game_id = game_id;
            kn_err err = get_input(&p, data + len, &all->msg[i]);
            if (err != KN_OK)
                return err;
        }
        if (p != data + len)
            return KN_ERR_LENGTH;
        break;
    }
    case KN_DROP: {
        kn_drop_msg *d = &m->u.drop;
        d->game_id = GET32(&p);
        d->cpu_frame = GET32(&p);
        d->first_frame = GET32(&p);
        d->slot = GET8(&p);
        d->reason = GET8(&p);
        d->count = GET8(&p);
        if (body != need + 2u * d->count)
            return KN_ERR_LENGTH;
        if (d->slot >= KN_SLOTS || d->count > KN_MAX_KEYS || d->first_frame > d->cpu_frame ||
            d->cpu_frame - d->first_frame != d->count || !get_keys(&p, d->keys, d->count))
            return KN_ERR_FIELD;
        break;
    }
    case KN_DROP_ACK:
        m->u.drop_ack.game_id = GET32(&p);
        m->u.drop_ack.slot = GET8(&p);
        if (m->u.drop_ack.slot >= KN_SLOTS)
            return KN_ERR_FIELD;
        break;
    case KN_CHECKSUM:
        m->u.checksum.game_id = GET32(&p);
        m->u.checksum.frame = GET32(&p);
        m->u.checksum.hash = get(&p, 8);
        break;
    case KN_DESYNC:
        m->u.desync.game_id = GET32(&p);
        m->u.desync.frame = GET32(&p);
        m->u.desync.present_mask = GET8(&p);
        p += 3;
        for (int i = 0; i < KN_SLOTS; i++)
            m->u.desync.hash[i] = get(&p, 8);
        if (m->u.desync.present_mask > 15)
            return KN_ERR_FIELD;
        break;
    case KN_BYE:
        m->u.bye.reason = GET8(&p);
        break;
    case KN_COLOUR:
        m->u.colour.seq = GET16(&p);
        m->u.colour.colour = GET8(&p);
        break;
    case KN_TREASURES:
        m->u.treasures.seq = GET16(&p);
        m->u.treasures.present = GET8(&p);
        if (m->u.treasures.present > 1)
            return KN_ERR_FIELD;
        get_bytes(&p, m->u.treasures.data, KN_TREASURES_SIZE);
        break;
    }
    return m->version == KN_VERSION ? KN_OK : KN_ERR_VERSION;
}

/* ---- encode ---- */

static void put_tag(uint8_t **p, const kn_tag *t)
{
    put(p, t->len, 1);
    put_bytes(p, t->text, t->len);
    put_zero(p, (size_t)KN_TAG_MAX - t->len);
}

static void put_input(uint8_t **p, const kn_input_msg *in)
{
    put(p, in->first_frame, 4);
    for (int i = 0; i < KN_SLOTS; i++)
        put(p, in->ack[i], 4);
    put(p, (uint8_t)in->advantage, 1);
    put(p, in->count, 1);
    for (int i = 0; i < in->count; i++)
        put(p, in->keys[i], 2);
}

size_t kn_encode(const kn_msg *m, uint8_t *out, size_t cap)
{
    size_t total = KN_HEADER_SIZE + body_size(m->type);
    switch (m->type) {
    case KN_HELLO:
        if (m->u.hello.tag.len > KN_TAG_MAX)
            return 0;
        break;
    case KN_REFUSE:
        if (m->u.refuse.text_len > KN_TEXT_MAX)
            return 0;
        break;
    case KN_LOBBY:
        for (int i = 0; i < KN_SLOTS; i++)
            if (m->u.lobby.tags[i].len > KN_TAG_MAX)
                return 0;
        break;
    case KN_SAVE_CHUNK:
        if (m->u.chunk.data_len > KN_CHUNK_SIZE)
            return 0;
        total += m->u.chunk.data_len;
        break;
    case KN_INPUT:
        if (m->u.input.count > KN_MAX_KEYS)
            return 0;
        total += 2u * m->u.input.count;
        break;
    case KN_INPUTS:
        if (m->u.inputs.count < 1 || m->u.inputs.count > KN_SLOTS - 1)
            return 0;
        for (int i = 0; i < m->u.inputs.count; i++) {
            const kn_input_msg *in = &m->u.inputs.msg[i];
            if (in->count > KN_MAX_KEYS || in->game_id != m->u.inputs.msg[0].game_id)
                return 0;
            total += 1 + INPUT_FIXED + 2u * in->count;
        }
        break;
    case KN_DROP:
        if (m->u.drop.count > KN_MAX_KEYS)
            return 0;
        total += 2u * m->u.drop.count;
        break;
    }
    if (total == KN_HEADER_SIZE || total > cap)
        return 0;

    uint8_t *p = out;
    put_bytes(&p, MAGIC, 4);
    put(&p, KN_VERSION, 1);
    put(&p, m->type, 1);
    put(&p, m->slot, 1);
    put(&p, 0, 1);
    put(&p, m->token, 8);

    switch (m->type) {
    case KN_HELLO:
        put(&p, m->u.hello.nonce, 4);
        put_bytes(&p, m->u.hello.rom_sha1, 20);
        put_bytes(&p, m->u.hello.build_hash, 16);
        put_tag(&p, &m->u.hello.tag);
        put(&p, m->u.hello.max_rollback, 1);
        put_zero(&p, (size_t)(out + total - p));
        break;
    case KN_WELCOME:
        put(&p, m->u.welcome.nonce, 4);
        put(&p, m->u.welcome.slot, 1);
        put(&p, m->u.welcome.max_players, 1);
        break;
    case KN_REFUSE:
        put(&p, m->u.refuse.nonce, 4);
        put(&p, m->u.refuse.reason, 1);
        put(&p, m->u.refuse.text_len, 1);
        put_bytes(&p, m->u.refuse.text, m->u.refuse.text_len);
        put_zero(&p, (size_t)KN_TEXT_MAX - m->u.refuse.text_len);
        break;
    case KN_LOBBY:
        put(&p, m->u.lobby.seq, 4);
        put(&p, m->u.lobby.state, 1);
        put(&p, m->u.lobby.present_mask, 1);
        put(&p, m->u.lobby.leader_slot, 1);
        put(&p, m->u.lobby.loaded_mask, 1);
        for (int i = 0; i < KN_SLOTS; i++)
            put_tag(&p, &m->u.lobby.tags[i]);
        for (int i = 0; i < KN_SLOTS; i++)
            put(&p, m->u.lobby.ping_ms[i], 2);
        put(&p, m->u.lobby.desync_frame, 4);
        put_bytes(&p, m->u.lobby.colour, KN_SLOTS);
        for (int i = 0; i < KN_SLOTS; i++)
            put(&p, m->u.lobby.colour_seq[i], 2);
        for (int i = 0; i < KN_SLOTS; i++)
            put(&p, m->u.lobby.treasures_seq[i], 2);
        put(&p, m->u.lobby.has_treasures, 1);
        put_bytes(&p, m->u.lobby.treasures, KN_TREASURES_SIZE);
        break;
    case KN_PING:
    case KN_PONG:
        put(&p, m->u.ping.stamp, 4);
        break;
    case KN_START_REQ:
        put(&p, m->u.start_req.save_len, 4);
        put(&p, m->u.start_req.save_crc32, 4);
        break;
    case KN_SAVE_CHUNK:
        put(&p, m->u.chunk.save_crc32, 4);
        put(&p, m->u.chunk.save_len, 4);
        put(&p, m->u.chunk.index, 2);
        put(&p, m->u.chunk.count, 2);
        put(&p, m->u.chunk.data_len, 2);
        if (m->u.chunk.data_len)
            put_bytes(&p, m->u.chunk.data, m->u.chunk.data_len);
        break;
    case KN_SAVE_ACK:
        put(&p, m->u.save_ack.save_crc32, 4);
        put_bytes(&p, m->u.save_ack.bitmap, KN_BITMAP_SIZE);
        break;
    case KN_START:
        put(&p, m->u.start.game_id, 4);
        put(&p, m->u.start.seed, 4);
        put(&p, m->u.start.player_mask, 1);
        put_zero(&p, 3);
        put(&p, m->u.start.save_crc32, 4);
        put_bytes(&p, m->u.start.max_rollback, KN_SLOTS);
        put_bytes(&p, m->u.start.colour, KN_SLOTS);
        break;
    case KN_START_ACK:
        put(&p, m->u.start_ack.game_id, 4);
        break;
    case KN_INPUT:
        put(&p, m->u.input.game_id, 4);
        put_input(&p, &m->u.input);
        break;
    case KN_INPUTS:
        put(&p, m->u.inputs.msg[0].game_id, 4);
        put(&p, m->u.inputs.count, 1);
        for (int i = 0; i < m->u.inputs.count; i++) {
            put(&p, m->u.inputs.slot[i], 1);
            put_input(&p, &m->u.inputs.msg[i]);
        }
        break;
    case KN_DROP:
        put(&p, m->u.drop.game_id, 4);
        put(&p, m->u.drop.cpu_frame, 4);
        put(&p, m->u.drop.first_frame, 4);
        put(&p, m->u.drop.slot, 1);
        put(&p, m->u.drop.reason, 1);
        put(&p, m->u.drop.count, 1);
        for (int i = 0; i < m->u.drop.count; i++)
            put(&p, m->u.drop.keys[i], 2);
        break;
    case KN_DROP_ACK:
        put(&p, m->u.drop_ack.game_id, 4);
        put(&p, m->u.drop_ack.slot, 1);
        break;
    case KN_CHECKSUM:
        put(&p, m->u.checksum.game_id, 4);
        put(&p, m->u.checksum.frame, 4);
        put(&p, m->u.checksum.hash, 8);
        break;
    case KN_DESYNC:
        put(&p, m->u.desync.game_id, 4);
        put(&p, m->u.desync.frame, 4);
        put(&p, m->u.desync.present_mask, 1);
        put_zero(&p, 3);
        for (int i = 0; i < KN_SLOTS; i++)
            put(&p, m->u.desync.hash[i], 8);
        break;
    case KN_BYE:
        put(&p, m->u.bye.reason, 1);
        break;
    case KN_COLOUR:
        put(&p, m->u.colour.seq, 2);
        put(&p, m->u.colour.colour, 1);
        break;
    case KN_TREASURES:
        put(&p, m->u.treasures.seq, 2);
        put(&p, m->u.treasures.present, 1);
        put_bytes(&p, m->u.treasures.data, KN_TREASURES_SIZE);
        break;
    }

    /* Never emit something the other side would have to reject. */
    kn_msg check;
    if ((size_t)(p - out) != total || kn_decode(&check, out, total) != KN_OK)
        return 0;
    return total;
}

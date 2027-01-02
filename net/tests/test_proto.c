/* Codec: golden bytes, round trips, strict rejection, seeded fuzzing. */
#include "../proto.h"
#include "toy.h"

static uint64_t R = 12345;

static void random_tag(kn_tag *t)
{
    static const char ok[] = "ABCxyz019-_.";
    memset(t, 0, sizeof *t);
    t->len = (uint8_t)(1 + rnd_below(&R, KN_TAG_MAX));
    for (int i = 0; i < t->len; i++)
        t->text[i] = ok[rnd_below(&R, sizeof ok - 1)];
}

static uint8_t random_colour(void) { return (uint8_t)(rnd_below(&R, 3) ? rnd_below(&R, KN_PAINTS) : KN_COLOUR_OWN); }

static kn_msg random_msg(int type, uint8_t *data)
{
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.version = KN_VERSION;
    m.type = (uint8_t)type;
    m.token = rnd(&R) | 1;
    m.slot = KN_SLOT_NONE;
    switch (type) {
    case KN_HELLO:
        m.token = 0;
        m.u.hello.nonce = (uint32_t)rnd(&R);
        for (int i = 0; i < 20; i++) m.u.hello.rom_sha1[i] = (uint8_t)rnd(&R);
        for (int i = 0; i < 16; i++) m.u.hello.build_hash[i] = (uint8_t)rnd(&R);
        random_tag(&m.u.hello.tag);
        m.u.hello.max_rollback = (uint8_t)(1 + rnd_below(&R, KN_MAX_ROLLBACK));
        break;
    case KN_WELCOME:
        m.u.welcome.nonce = (uint32_t)rnd(&R);
        m.u.welcome.slot = (uint8_t)rnd_below(&R, 4);
        m.u.welcome.max_players = 4;
        break;
    case KN_REFUSE:
        m.token = 0;
        m.u.refuse.nonce = (uint32_t)rnd(&R);
        m.u.refuse.reason = (uint8_t)(1 + rnd_below(&R, 6));
        m.u.refuse.text_len = (uint8_t)rnd_below(&R, 65);
        for (int i = 0; i < m.u.refuse.text_len; i++) m.u.refuse.text[i] = (char)('a' + i % 26);
        break;
    case KN_LOBBY:
        m.u.lobby.seq = (uint32_t)rnd(&R);
        m.u.lobby.state = (uint8_t)rnd_below(&R, 3);
        m.u.lobby.present_mask = (uint8_t)rnd_below(&R, 16);
        m.u.lobby.leader_slot = (uint8_t)rnd_below(&R, 4);
        m.u.lobby.loaded_mask = (uint8_t)rnd_below(&R, 16);
        for (int i = 0; i < 4; i++)
            if (m.u.lobby.present_mask >> i & 1) random_tag(&m.u.lobby.tags[i]);
        for (int i = 0; i < 4; i++) m.u.lobby.ping_ms[i] = (uint16_t)rnd(&R);
        m.u.lobby.desync_frame = (uint32_t)rnd(&R);
        for (int i = 0; i < 4; i++) {
            m.u.lobby.colour[i] = random_colour();
            m.u.lobby.colour_seq[i] = (uint16_t)rnd(&R);
            m.u.lobby.treasures_seq[i] = (uint16_t)rnd(&R);
        }
        m.u.lobby.has_treasures = (uint8_t)rnd_below(&R, 2);
        for (int i = 0; i < KN_TREASURES_SIZE; i++) m.u.lobby.treasures[i] = (uint8_t)rnd(&R);
        break;
    case KN_COLOUR:
        m.slot = 1;
        m.u.colour.seq = (uint16_t)rnd(&R);
        m.u.colour.colour = (uint8_t)rnd(&R);   /* the server decides about odd ones */
        break;
    case KN_TREASURES:
        m.slot = 0;
        m.u.treasures.seq = (uint16_t)rnd(&R);
        m.u.treasures.present = (uint8_t)rnd_below(&R, 2);
        for (int i = 0; i < KN_TREASURES_SIZE; i++) m.u.treasures.data[i] = (uint8_t)rnd(&R);
        break;
    case KN_PING: case KN_PONG:
        m.u.ping.stamp = (uint32_t)rnd(&R);
        break;
    case KN_START_REQ:
        m.slot = 0;
        m.u.start_req.save_len = 1 + rnd_below(&R, KN_SAVE_MAX);
        m.u.start_req.save_crc32 = (uint32_t)rnd(&R);
        break;
    case KN_SAVE_CHUNK:
        m.u.chunk.save_crc32 = (uint32_t)rnd(&R);
        m.u.chunk.save_len = 1 + rnd_below(&R, KN_SAVE_MAX);
        m.u.chunk.count = (uint16_t)kn_chunk_count(m.u.chunk.save_len);
        m.u.chunk.index = (uint16_t)rnd_below(&R, m.u.chunk.count);
        m.u.chunk.data_len = (uint16_t)kn_chunk_len(m.u.chunk.save_len, m.u.chunk.index);
        for (int i = 0; i < m.u.chunk.data_len; i++) data[i] = (uint8_t)rnd(&R);
        m.u.chunk.data = data;
        break;
    case KN_SAVE_ACK:
        m.u.save_ack.save_crc32 = (uint32_t)rnd(&R);
        for (int i = 0; i < 16; i++) m.u.save_ack.bitmap[i] = (uint8_t)rnd(&R);
        break;
    case KN_START:
        m.u.start.game_id = (uint32_t)rnd(&R);
        m.u.start.seed = (uint32_t)rnd(&R);
        m.u.start.player_mask = (uint8_t)(1 + rnd_below(&R, 15));
        m.u.start.save_crc32 = (uint32_t)rnd(&R);
        for (int i = 0; i < KN_SLOTS; i++) m.u.start.colour[i] = m.u.start.player_mask >> i & 1 ? random_colour() : KN_COLOUR_OWN;
        for (int i = 0; i < KN_SLOTS; i++)
            if (m.u.start.player_mask >> i & 1) m.u.start.max_rollback[i] = (uint8_t)(1 + rnd_below(&R, KN_MAX_ROLLBACK));
        break;
    case KN_START_ACK:
        m.slot = 1;
        m.u.start_ack.game_id = (uint32_t)rnd(&R);
        break;
    case KN_INPUT:
        m.slot = (uint8_t)rnd_below(&R, 4);
        m.u.input.game_id = (uint32_t)rnd(&R);
        m.u.input.first_frame = (uint32_t)rnd(&R) >> 1;
        for (int i = 0; i < 4; i++) m.u.input.ack[i] = (uint32_t)rnd(&R);
        m.u.input.advantage = (int8_t)((int)rnd_below(&R, 256) - 128);
        m.u.input.count = (uint8_t)(1 + rnd_below(&R, 64));
        for (int i = 0; i < m.u.input.count; i++) m.u.input.keys[i] = (uint16_t)rnd_below(&R, 1024);
        break;
    case KN_INPUTS:
        m.u.inputs.count = (uint8_t)(1 + rnd_below(&R, 3));
        for (int k = 0, slot = (int)rnd_below(&R, 4); k < m.u.inputs.count; k++) {
            kn_input_msg *in = &m.u.inputs.msg[k];
            m.u.inputs.slot[k] = (uint8_t)((slot + k) % 4);
            in->game_id = k ? m.u.inputs.msg[0].game_id : (uint32_t)rnd(&R);
            in->first_frame = (uint32_t)rnd(&R) >> 1;
            for (int i = 0; i < 4; i++) in->ack[i] = (uint32_t)rnd(&R);
            in->advantage = (int8_t)((int)rnd_below(&R, 256) - 128);
            in->count = (uint8_t)(1 + rnd_below(&R, 64));
            for (int i = 0; i < in->count; i++) in->keys[i] = (uint16_t)rnd_below(&R, 1024);
        }
        break;
    case KN_DROP:
        m.u.drop.game_id = (uint32_t)rnd(&R);
        m.u.drop.slot = (uint8_t)rnd_below(&R, 4);
        m.u.drop.reason = (uint8_t)rnd(&R);
        m.u.drop.count = (uint8_t)rnd_below(&R, 65);
        m.u.drop.first_frame = (uint32_t)rnd(&R) >> 1;
        m.u.drop.cpu_frame = m.u.drop.first_frame + m.u.drop.count;
        for (int i = 0; i < m.u.drop.count; i++) m.u.drop.keys[i] = (uint16_t)rnd_below(&R, 1024);
        break;
    case KN_DROP_ACK:
        m.slot = 2;
        m.u.drop_ack.game_id = (uint32_t)rnd(&R);
        m.u.drop_ack.slot = (uint8_t)rnd_below(&R, 4);
        break;
    case KN_CHECKSUM:
        m.slot = 3;
        m.u.checksum.game_id = (uint32_t)rnd(&R);
        m.u.checksum.frame = (uint32_t)rnd(&R);
        m.u.checksum.hash = rnd(&R);
        break;
    case KN_DESYNC:
        m.u.desync.game_id = (uint32_t)rnd(&R);
        m.u.desync.frame = (uint32_t)rnd(&R);
        m.u.desync.present_mask = (uint8_t)rnd_below(&R, 16);
        for (int i = 0; i < 4; i++) m.u.desync.hash[i] = rnd(&R);
        break;
    case KN_BYE:
        m.slot = 0;
        m.u.bye.reason = (uint8_t)rnd(&R);
        break;
    }
    return m;
}

static void same(const kn_msg *a, const kn_msg *b)
{
    kn_msg x = *a, y = *b;
    if (a->type == KN_SAVE_CHUNK) {
        CHECK(a->u.chunk.data_len == b->u.chunk.data_len);
        CHECK(memcmp(a->u.chunk.data, b->u.chunk.data, a->u.chunk.data_len) == 0);
        x.u.chunk.data = y.u.chunk.data = NULL;
    }
    CHECK(memcmp(&x, &y, sizeof x) == 0, "type %d", a->type);
}

/* Written out by hand from the spec tables, not with the encoder. */
static void golden(void)
{
    static const uint8_t input[] = {
        'K','A','M','P', 3, 12, 2, 0, 0x88,0x77,0x66,0x55,0x44,0x33,0x22,0x11,
        0x04,0x03,0x02,0x01, 0x10,0,0,0, 1,0,0,0, 2,0,0,0, 3,0,0,0, 4,1,0,0,
        0xFE, 2, 0xFF,0x03, 0x01,0x02 };
    static const uint8_t drop[] = {
        'K','A','M','P', 3, 13, 0xFF, 0, 1,0,0,0,0,0,0,0,
        9,0,0,0, 0x02,0x01,0,0, 0x01,0x01,0,0, 3, 4, 1, 0x05,0x00 };
    static const uint8_t start[] = {
        'K','A','M','P', 3, 10, 0xFF, 0, 1,0,0,0,0,0,0,0,
        1,0,0,0, 2,0,0,0, 0x0B, 0,0,0, 0xEF,0xBE,0xAD,0xDE, 12, 4, 0, 1, 13, 0xFF, 0xFF, 0 };
    static const uint8_t colour[] = { 'K','A','M','P', 3, 19, 2, 0, 1,0,0,0,0,0,0,0, 0x02,0x01, 7 };
    static const uint8_t treasures[] = { 'K','A','M','P', 3, 20, 0, 0, 1,0,0,0,0,0,0,0, 0x02,0x01, 1,
        1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16, 17,18,19,20, 0x01,0x20,0,0, 21,22,23,24, 25,26,27,28, 29,30, 0,0 };
    static const uint8_t inputs[] = {
        'K','A','M','P', 3, 18, 0xFF, 0, 1,0,0,0,0,0,0,0,
        0x04,0x03,0x02,0x01, 2,
        3, 0x10,0,0,0, 1,0,0,0, 2,0,0,0, 3,0,0,0, 4,1,0,0, 0xFE, 2, 0xFF,0x03, 0x01,0x02,
        0, 0x11,0,0,0, 5,0,0,0, 6,0,0,0, 7,0,0,0, 8,0,0,0, 1, 1, 0x08,0x00 };
    kn_msg m;
    uint8_t buf[KN_MAX_DATAGRAM];
    CHECK(kn_decode(&m, inputs, sizeof inputs) == KN_OK);
    CHECK(m.u.inputs.count == 2 && m.u.inputs.slot[0] == 3 && m.u.inputs.slot[1] == 0);
    CHECK(m.u.inputs.msg[0].game_id == 0x01020304 && m.u.inputs.msg[1].game_id == 0x01020304);
    CHECK(m.u.inputs.msg[0].first_frame == 16 && m.u.inputs.msg[0].ack[3] == 260 && m.u.inputs.msg[0].advantage == -2);
    CHECK(m.u.inputs.msg[0].count == 2 && m.u.inputs.msg[0].keys[1] == 0x201);
    CHECK(m.u.inputs.msg[1].first_frame == 17 && m.u.inputs.msg[1].ack[0] == 5 && m.u.inputs.msg[1].keys[0] == 8);
    CHECK(kn_encode(&m, buf, sizeof buf) == sizeof inputs && !memcmp(buf, inputs, sizeof inputs));
    CHECK(kn_decode(&m, input, sizeof input) == KN_OK);
    CHECK(m.token == 0x1122334455667788u && m.slot == 2 && m.u.input.game_id == 0x01020304);
    CHECK(m.u.input.first_frame == 16 && m.u.input.ack[3] == 260 && m.u.input.advantage == -2);
    CHECK(m.u.input.count == 2 && m.u.input.keys[0] == 0x3FF && m.u.input.keys[1] == 0x201);
    CHECK(kn_encode(&m, buf, sizeof buf) == sizeof input && !memcmp(buf, input, sizeof input));
    CHECK(kn_decode(&m, drop, sizeof drop) == KN_OK);
    CHECK(m.u.drop.cpu_frame == 258 && m.u.drop.first_frame == 257 && m.u.drop.slot == 3 && m.u.drop.reason == KN_GONE_BEHIND);
    CHECK(kn_encode(&m, buf, sizeof buf) == sizeof drop && !memcmp(buf, drop, sizeof drop));
    CHECK(kn_decode(&m, start, sizeof start) == KN_OK);
    CHECK(m.u.start.player_mask == 11 && m.u.start.save_crc32 == 0xDEADBEEF);
    CHECK(m.u.start.max_rollback[0] == 12 && m.u.start.max_rollback[1] == 4 && m.u.start.max_rollback[3] == 1);
    CHECK(m.u.start.colour[0] == 13 && m.u.start.colour[1] == KN_COLOUR_OWN && m.u.start.colour[3] == 0);
    CHECK(kn_encode(&m, buf, sizeof buf) == sizeof start && !memcmp(buf, start, sizeof start));
    CHECK(kn_decode(&m, colour, sizeof colour) == KN_OK && m.slot == 2 && m.u.colour.seq == 258 && m.u.colour.colour == 7);
    CHECK(kn_encode(&m, buf, sizeof buf) == sizeof colour && !memcmp(buf, colour, sizeof colour));
    CHECK(kn_decode(&m, treasures, sizeof treasures) == KN_OK && m.u.treasures.seq == 258 && m.u.treasures.present == 1);
    CHECK(kn_encode(&m, buf, sizeof buf) == sizeof treasures && !memcmp(buf, treasures, sizeof treasures));
    for (int i = 0; i < 256; i++)               /* the paints are the u32 at byte 20: here 0 and 13 */
        CHECK(kn_has_paint(m.u.treasures.data, (uint8_t)i) == (i == 0 || (i >= 13 && i <= 23)), "colour %d", i);
    for (int i = 0; i < 256; i++)               /* no save chosen */
        CHECK(kn_has_paint(NULL, (uint8_t)i) == (i >= 14 && i <= 23), "colour %d", i);
    CHECK(kn_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);

    static const size_t total[KN_TREASURES + 1] = { 0, 128, 22, 86, 145, 20, 20, 24, 0, 36, 40, 20, 0, 0, 21, 32, 60, 17, 0, 19, 55 };
    uint8_t data[KN_CHUNK_SIZE];
    for (int t = 1; t <= KN_TREASURES; t++) {
        m = random_msg(t, data);
        size_t n = kn_encode(&m, buf, sizeof buf);
        CHECK(n && (!total[t] || n == total[t]), "type %d length %zu", t, n);
    }
}

static kn_err patched(const kn_msg *m, size_t off, uint8_t value)
{
    uint8_t buf[KN_MAX_DATAGRAM];
    kn_msg out;
    size_t n = kn_encode(m, buf, sizeof buf);
    CHECK(n > off);
    buf[off] = value;
    return kn_decode(&out, buf, n);
}

static void rejects(void)
{
    uint8_t data[KN_CHUNK_SIZE], buf[KN_MAX_DATAGRAM + 8];
    kn_msg m, out;
    for (int t = 1; t <= KN_TREASURES; t++) {
        for (int k = 0; k < 50; k++) {
            m = random_msg(t, data);
            memset(buf, 0, sizeof buf);
            size_t n = kn_encode(&m, buf, KN_MAX_DATAGRAM);
            CHECK(n);
            for (size_t cut = 0; cut < n; cut++)
                CHECK(kn_decode(&out, buf, cut) != KN_OK, "type %d cut to %zu", t, cut);
            kn_err longer = kn_decode(&out, buf, n + 1);
            CHECK(t == KN_HELLO ? longer == KN_OK : longer != KN_OK, "type %d", t);
            CHECK(kn_encode(&m, buf, n - 1) == 0);
        }
        m = random_msg(t, data);
        CHECK(patched(&m, 0, 'X') == KN_ERR_MAGIC);
        CHECK(patched(&m, 4, 1) == KN_ERR_VERSION);
        CHECK(patched(&m, 5, 0) == KN_ERR_TYPE);
        CHECK(patched(&m, 5, 21) == KN_ERR_TYPE);
        CHECK(patched(&m, 6, 4) == KN_ERR_FIELD);
        CHECK(patched(&m, 7, 1) == KN_OK);      /* receivers ignore flags */
        uint64_t tok = m.token;
        m.token = tok ? 0 : 5;
        CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    }
    CHECK(kn_decode(&out, buf, KN_MAX_DATAGRAM + 1) == KN_ERR_LENGTH);

    /* A refusal or HELLO of another version must still be readable. */
    m = random_msg(KN_REFUSE, data);
    size_t n = kn_encode(&m, buf, sizeof buf);
    buf[4] = 9;
    CHECK(kn_decode(&out, buf, n) == KN_ERR_VERSION && out.u.refuse.nonce == m.u.refuse.nonce);

    m = random_msg(KN_WELCOME, data);
    CHECK(patched(&m, 20, 4) == KN_ERR_FIELD && patched(&m, 21, 3) == KN_ERR_FIELD);
    m = random_msg(KN_REFUSE, data);
    CHECK(patched(&m, 20, 0) == KN_ERR_FIELD && patched(&m, 21, 65) == KN_ERR_FIELD);
    m = random_msg(KN_LOBBY, data);
    CHECK(patched(&m, 20, 3) && patched(&m, 21, 16) && patched(&m, 22, 4) && patched(&m, 23, 16));
    CHECK(patched(&m, 24, 13) == KN_ERR_FIELD);
    CHECK(patched(&m, 88, 24) == KN_ERR_FIELD && patched(&m, 91, 0xFE) == KN_ERR_FIELD);
    CHECK(patched(&m, 91, 13) == KN_OK && patched(&m, 91, 14) == KN_OK && patched(&m, 91, 23) == KN_OK && patched(&m, 88, 0xFF) == KN_OK && patched(&m, 108, 2) == KN_ERR_FIELD);
    m.u.lobby.present_mask = 1;
    m.u.lobby.tags[0].len = 0;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_START_REQ, data);
    m.u.start_req.save_len = 0;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m.u.start_req.save_len = KN_SAVE_MAX + 1;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_SAVE_CHUNK, data);
    m.u.chunk.index = m.u.chunk.count;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_SAVE_CHUNK, data);
    m.u.chunk.count++;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_SAVE_CHUNK, data);
    m.u.chunk.data_len--;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_HELLO, data);
    CHECK(patched(&m, 69, 0) == KN_ERR_FIELD && patched(&m, 69, KN_MAX_ROLLBACK + 1) == KN_ERR_FIELD);
    n = kn_encode(&m, buf, sizeof buf);
    buf[4] = 1;                                 /* version 1 had zeros here, and must get its refusal */
    buf[69] = 0;
    CHECK(kn_decode(&out, buf, n) == KN_ERR_VERSION && out.u.hello.nonce == m.u.hello.nonce);
    m = random_msg(KN_START, data);
    m.u.start.player_mask = 5;
    memcpy(m.u.start.max_rollback, "\1\0\30\0", KN_SLOTS);
    memcpy(m.u.start.colour, "\0\377\15\377", KN_SLOTS);
    CHECK(patched(&m, 36, 24) == KN_ERR_FIELD && patched(&m, 36, 23) == KN_OK && patched(&m, 36, 14) == KN_OK && patched(&m, 37, 3) == KN_ERR_FIELD && patched(&m, 38, 0xFF) == KN_OK);
    CHECK(kn_encode(&m, buf, sizeof buf) && patched(&m, 32, 0) == KN_ERR_FIELD);
    CHECK(patched(&m, 33, 1) == KN_ERR_FIELD && patched(&m, 34, KN_MAX_ROLLBACK + 1) == KN_ERR_FIELD);
    CHECK(patched(&m, 24, 0) == KN_ERR_FIELD && patched(&m, 24, 16) == KN_ERR_FIELD);
    m = random_msg(KN_TREASURES, data);
    CHECK(patched(&m, 18, 2) == KN_ERR_FIELD);
    m = random_msg(KN_INPUT, data);
    m.u.input.count = 0;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m.u.input.count = 65;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m.u.input.count = 1;
    m.u.input.keys[0] = 0x400;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m.u.input.keys[0] = 0;
    m.u.input.first_frame = UINT32_MAX;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_INPUTS, data);
    m.u.inputs.count = 3;
    for (int i = 0; i < 3; i++) { m.u.inputs.slot[i] = (uint8_t)i; m.u.inputs.msg[i] = m.u.inputs.msg[0]; m.u.inputs.msg[i].count = 1; }
    n = kn_encode(&m, buf, sizeof buf);
    CHECK(n == 16 + 5 + 3 * 25);
    CHECK(patched(&m, 20, 0) == KN_ERR_FIELD && patched(&m, 20, 4) == KN_ERR_FIELD);
    CHECK(patched(&m, 20, 1) == KN_ERR_LENGTH && patched(&m, 20, 2) == KN_ERR_LENGTH);
    CHECK(patched(&m, 46, 4) == KN_ERR_FIELD && patched(&m, 46, 0) == KN_ERR_FIELD);    /* no such slot, slot 0 twice */
    CHECK(patched(&m, 43, 0) == KN_ERR_FIELD && patched(&m, 43, 65) == KN_ERR_LENGTH && patched(&m, 45, 4) == KN_ERR_FIELD);
    m.u.inputs.msg[2].game_id++;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m.u.inputs.count = 0;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m.u.inputs.count = 4;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_DROP, data);
    m.u.drop.cpu_frame++;
    CHECK(kn_encode(&m, buf, sizeof buf) == 0);
    m = random_msg(KN_DROP_ACK, data);
    CHECK(patched(&m, 20, 4) == KN_ERR_FIELD);
    m = random_msg(KN_DESYNC, data);
    CHECK(patched(&m, 24, 16) == KN_ERR_FIELD);

    CHECK(kn_tag_valid("Kirby 1", 7) && kn_tag_valid("a", 1) && kn_tag_valid("ABCDEFGHIJKL", 12));
    CHECK(!kn_tag_valid("", 0) && !kn_tag_valid(" a", 2) && !kn_tag_valid("a ", 2));
    CHECK(!kn_tag_valid("ABCDEFGHIJKLM", 13) && !kn_tag_valid("a\nb", 3) && !kn_tag_valid("a/b", 3));
    CHECK(kn_tag_valid("星之卡比", 12) && kn_tag_valid("小卡比", 9) && kn_tag_valid("A星b", 5));
    CHECK(!kn_tag_valid("星之卡比大", 15) && !kn_tag_valid("星之卡比A", 13));
    CHECK(!kn_tag_valid("\xe4\xbc\xb1", 3) && !kn_tag_valid("\xe5\xb0", 2) && !kn_tag_valid("\xf0\xa0\xae\xb7", 4));
}

static void fuzz(void)
{
    uint8_t data[KN_CHUNK_SIZE], a[KN_MAX_DATAGRAM], b[KN_MAX_DATAGRAM];
    unsigned accepted = 0;
    for (int k = 0; k < 400000; k++) {
        size_t n;
        if (k % 4 == 0) {       /* noise, usually with a good header */
            n = rnd_below(&R, sizeof a + 1);
            for (size_t i = 0; i < n; i++) a[i] = (uint8_t)rnd(&R);
            if (n >= 16 && k % 8) { memcpy(a, "KAMP\1", 5); a[5] %= 20; a[7] = 0; }
        } else {                /* a valid message with a few bytes changed */
            kn_msg m = random_msg(1 + (int)rnd_below(&R, KN_TREASURES), data);
            n = kn_encode(&m, a, sizeof a);
            CHECK(n);
            for (uint32_t i = rnd_below(&R, 4); i; i--)
                a[rnd_below(&R, (uint32_t)n)] = (uint8_t)rnd(&R);
            if (k % 16 == 1) n = rnd_below(&R, (uint32_t)n + 1);
        }
        /* Exact-size heap copy, so the sanitizer sees any overread. */
        uint8_t *exact = malloc(n ? n : 1);
        memcpy(exact, a, n);
        kn_msg x, y;
        if (kn_decode(&x, exact, n) == KN_OK) {
            size_t m = kn_encode(&x, b, sizeof b);
            CHECK(m && kn_decode(&y, b, m) == KN_OK);
            same(&x, &y);
            accepted++;
        }
        free(exact);
    }
    CHECK(accepted > 50000);
    printf("  fuzz: 400000 datagrams, %u accepted and re-encoded identically\n", accepted);
}

int main(void)
{
    uint8_t data[KN_CHUNK_SIZE], buf[KN_MAX_DATAGRAM];
    golden();
    for (int t = 1; t <= KN_TREASURES; t++) {
        for (int k = 0; k < 2000; k++) {
            kn_msg m = random_msg(t, data), out;
            size_t n = kn_encode(&m, buf, sizeof buf);
            CHECK(n, "type %d", t);
            CHECK(kn_decode(&out, buf, n) == KN_OK, "type %d", t);
            same(&m, &out);
        }
    }
    rejects();
    fuzz();
    printf("test_proto: ok\n");
    return 0;
}

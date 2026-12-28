/* Packets that are nearly right, wrong or cut short into the relay of host.c,
 * for whole sessions. The memory checks of the compiler do most of the work;
 * what the relay should answer is tested by server/tests/test_host.py. */
#include "../host.h"
#include "toy.h"

enum { PACKETS = 4000000, SAVE = 2000 };

static kn_host H;
static uint8_t save_buf[KN_SAVE_MAX];
static uint64_t R = 1;
static uint32_t types_out[KN_BYE + 1], colours_out;

static void on_send(void *user, uint64_t addr, const uint8_t *data, size_t len)
{
    kn_msg m;
    (void)user;
    CHECK(addr >= 1 && addr <= 5 && kn_decode(&m, data, len) == KN_OK, "sent something malformed, type %d", data[5]);
    types_out[m.type]++;
    if (m.type == KN_LOBBY)
        for (int i = 0; i < KN_SLOTS; i++) {
            uint8_t c = m.u.lobby.colour[i];
            if (c == KN_COLOUR_OWN) continue;
            colours_out++;
            CHECK((m.u.lobby.present_mask >> i & 1) && (c < 14 ? m.u.lobby.has_treasures && (m.u.lobby.treasures[20 + c / 8] >> c % 8 & 1) : c < 24));
        }
    if (m.type == KN_START) {
        static kn_msg first;
        if (first.u.start.game_id != m.u.start.game_id) first = m;
        CHECK(!memcmp(&first.u.start, &m.u.start, sizeof m.u.start), "START changed");
    }
}

/* What player s could send now. 0: nothing. */
static size_t valid(uint8_t *out, int s)
{
    static uint8_t zeros[KN_CHUNK_SIZE];
    static uint8_t save[SAVE];
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.slot = (uint8_t)s;
    m.token = H.c[s].token;
    switch (rnd_below(&R, 14)) {
    case 0:
        m.type = KN_HELLO;
        m.slot = KN_SLOT_NONE;
        m.token = 0;
        m.u.hello.nonce = rnd_below(&R, 3);
        m.u.hello.max_rollback = 12;
        m.u.hello.tag.len = 1;
        m.u.hello.tag.text[0] = 'A';
        break;
    case 1: m.type = KN_PING; break;
    case 2:
        m.type = KN_START_REQ;
        m.u.start_req.save_len = SAVE;
        m.u.start_req.save_crc32 = kn_crc32(save, SAVE);
        break;
    case 3:
        if (!H.save_len) return 0;
        m.type = KN_SAVE_CHUNK;
        m.u.chunk.save_crc32 = H.save_crc;
        m.u.chunk.save_len = H.save_len;
        m.u.chunk.count = (uint16_t)H.chunks;
        m.u.chunk.index = (uint16_t)rnd_below(&R, H.chunks);
        m.u.chunk.data_len = (uint16_t)kn_chunk_len(H.save_len, m.u.chunk.index);
        m.u.chunk.data = zeros;
        break;
    case 4:
        m.type = KN_SAVE_ACK;
        m.u.save_ack.save_crc32 = H.save_crc;
        m.u.save_ack.bitmap[0] = (uint8_t)rnd_below(&R, 4);
        break;
    case 5: m.type = KN_START_ACK; m.u.start_ack.game_id = H.game_id; break;
    case 6: m.type = KN_DROP_ACK; m.u.drop_ack.game_id = H.game_id; m.u.drop_ack.slot = (uint8_t)rnd_below(&R, 4); break;
    case 7:
        m.type = KN_CHECKSUM;
        m.u.checksum.game_id = H.game_id;
        m.u.checksum.frame = H.c[s].next / 60 * 60;
        m.u.checksum.hash = rnd_below(&R, 5000) == 0;
        break;
    case 8:
        if (rnd_below(&R, 3000)) return 0;
        m.type = KN_BYE;
        break;
    case 9:
        m.type = KN_COLOUR;
        m.u.colour.seq = (uint16_t)(H.c[s].colour_seq + rnd_below(&R, 3));
        m.u.colour.colour = (uint8_t)(rnd_below(&R, 4) ? rnd_below(&R, 26) : rnd(&R));
        break;
    case 10:
        m.type = KN_TREASURES;
        m.u.treasures.seq = (uint16_t)(H.c[s].treasures_seq + rnd_below(&R, 3));
        m.u.treasures.present = (uint8_t)rnd_below(&R, 2);
        for (int i = 0; i < KN_TREASURES_SIZE; i++) m.u.treasures.data[i] = (uint8_t)rnd(&R);
        break;
    default:
        m.type = KN_INPUT;
        m.u.input.game_id = H.game_id;
        m.u.input.count = (uint8_t)(1 + rnd_below(&R, 8));
        m.u.input.first_frame = H.c[s].next > 3 ? H.c[s].next - rnd_below(&R, 3) : H.c[s].next;
    }
    return kn_encode(&m, out, KN_MAX_DATAGRAM);
}

int main(void)
{
    kn_host_config c = { .send = on_send, .save_buf = save_buf, .seed = 7 };
    uint32_t now = 0xFFFF0000u, states[3] = { 0 }, games = 0, game = 0;
    CHECK(kn_host_init(&H, &c) == 0);
    c.send = NULL;
    static kn_host none;
    CHECK(kn_host_init(&none, &c) == -1);
    for (int i = 0; i < PACKETS; i++) {
        uint8_t b[KN_MAX_DATAGRAM];
        uint64_t addr = 1 + rnd_below(&R, 5);
        int s = (int)rnd_below(&R, 4);
        for (int q = 0; q < KN_SLOTS; q++)
            if (H.c[q].addr == addr && (H.c[q].is == KN_HOST_JOINING || H.c[q].is == KN_HOST_PRESENT)) s = q;
        size_t n = valid(b, s);
        if (n && rnd_below(&R, 3) == 0)
            for (int k = (int)rnd_below(&R, 3); k >= 0; k--) b[rnd_below(&R, rnd_below(&R, 2) && n > 40 ? 40 : (uint32_t)n)] = (uint8_t)rnd(&R);
        if (n && rnd_below(&R, 20) == 0) n = rnd_below(&R, (uint32_t)n + 1);
        uint8_t *exact = malloc(n + 1);     /* so that reading past the end shows */
        CHECK(exact);
        memcpy(exact, b, n);
        exact = realloc(exact, n ? n : 1);
        kn_host_recv(&H, addr, exact, n, now);
        free(exact);
        if (rnd_below(&R, 4) == 0) {
            now += rnd_below(&R, 20);
            kn_host_update(&H, now);
        }
        if (rnd_below(&R, 400000) == 0) now += 13000;
        if (rnd_below(&R, 100000) == 0) kn_host_lost(&H, addr, now);
        CHECK(H.state <= KN_LOBBY_IN_GAME);
        states[H.state]++;
        if (H.state == KN_LOBBY_IN_GAME && H.game_id != game) game = H.game_id, games++;
        uint32_t lo = UINT32_MAX, hi = 0;
        for (int q = 0; q < KN_SLOTS && H.state == KN_LOBBY_IN_GAME; q++)
            if (H.c[q].is == KN_HOST_PRESENT) {
                if (H.c[q].next < lo) lo = H.c[q].next;
                if (H.c[q].next > hi) hi = H.c[q].next;
            }
        CHECK(lo == UINT32_MAX || hi - lo <= KN_HOST_MAX_AHEAD, "%u and %u", lo, hi);
    }
    static const int all[] = { KN_WELCOME, KN_REFUSE, KN_LOBBY, KN_PING, KN_PONG, KN_SAVE_CHUNK, KN_SAVE_ACK, KN_START, KN_INPUT, KN_DROP, KN_DESYNC, KN_BYE };
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++) CHECK(types_out[all[i]], "type %d was never sent", all[i]);
    CHECK(games > 5 && states[0] > 1000 && states[1] > 1000 && states[2] > 100000, "%u games, %u %u %u", games, states[0], states[1], states[2]);
    CHECK(colours_out > 1000);
    printf("  %d packets, %u games, %u inputs passed on\ntest_host: ok\n", PACKETS, games, types_out[KN_INPUT]);
    return 0;
}

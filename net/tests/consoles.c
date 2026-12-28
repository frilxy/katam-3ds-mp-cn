/* Up to four consoles as a shared library: client, rollback session and the toy game, packets in and
 * out through buffers, time from outside. server/tests/stress.py puts them on bad links. */
#include "../session.h"
#include "toy.h"

typedef struct {
    kn_session s;
    uint8_t save_buf[KN_SAVE_MAX];
    toy_state live, snap[KN_RB_MAX_SLOTS];
    uint8_t out[65536];             /* packets, each after its length (u16) */
    int out_len;
    uint32_t replays;
} console;

/* What cs_frame() reports. stress.py has the same list. */
enum { I_STATE, I_FRAME, I_STALLS, I_PACE, I_REPLAYS, I_BAD_INPUTS, I_PING, I_DESYNC, I_SEND_EVERY, I_LEFT_OUT, I_DROPPED, I_BYE, I_COUNT };

static console C[KN_SLOTS];

static void on_send(void *user, const uint8_t *data, size_t len)
{
    console *c = user;
    if ((size_t)c->out_len + len + 2 > sizeof c->out)
        return;
    c->out[c->out_len++] = (uint8_t)len;
    c->out[c->out_len++] = (uint8_t)(len >> 8);
    memcpy(c->out + c->out_len, data, len);
    c->out_len += (int)len;
}

static void on_save(void *user, int slot) { ((console *)user)->snap[slot] = ((console *)user)->live; }
static void on_load(void *user, int slot) { ((console *)user)->live = ((console *)user)->snap[slot]; }
static uint64_t on_checksum(void *user, int slot) { return toy_hash(&((console *)user)->snap[slot]); }

static void on_advance(void *user, const uint16_t in[KN_SLOTS], uint8_t cpu, int replay)
{
    ((console *)user)->replays += replay != 0;
    toy_advance(&((console *)user)->live, in, cpu);
}

static int on_start(void *user, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    (void)slot; (void)mask;
    toy_init(&((console *)user)->live, save, len, seed);
    return 0;
}

/* told: the limit that the others hear of, 0 = the same. */
int cs_open(int i, int max_rollback, int told, uint32_t now)
{
    console *c = &C[i];
    memset(c, 0, sizeof *c);
    kn_session_config sc = { .game = { on_save, on_load, on_advance, on_checksum, c }, .start = on_start,
                             .max_rollback = (uint8_t)max_rollback, .told_rollback = (uint8_t)told };
    kn_client_config cc = { .save_buf = c->save_buf, .send = on_send, .send_user = c };
    snprintf(cc.tag, sizeof cc.tag, "P%d", i + 1);
    return kn_session_init(&c->s, &sc, &cc) || kn_client_join(&c->s.client, now ^ (0x1000u + (uint32_t)i), now);
}

int cs_start(int i, uint32_t save_len, uint32_t now)
{
    static uint8_t save[KN_SAVE_MAX];
    return kn_client_can_start(&C[i].s.client) && kn_client_start(&C[i].s.client, save, save_len, now) == 0;
}

void cs_leave(int i, uint32_t now) { kn_client_leave(&C[i].s.client, KN_BYE_LEFT, now); }
void cs_recv(int i, const uint8_t *data, int len, uint32_t now) { kn_session_recv(&C[i].s, data, (size_t)len, now); }

/* One tick. Fills info and copies the packets to out; returns their total size. */
int cs_frame(int i, uint32_t now, uint8_t *out, int32_t *info)
{
    console *c = &C[i];
    const kn_client *n = &c->s.client;
    uint16_t keys = (uint16_t)(toy_mix(c->s.rb.frame / 20 * 4 + (uint32_t)i) & KN_KEYS_VALID);
    kn_session_frame(&c->s, now, &keys);
    memset(info, 0, I_COUNT * sizeof *info);
    info[I_STATE] = (int32_t)kn_client_state(n);
    info[I_FRAME] = (int32_t)c->s.rb.frame;
    info[I_STALLS] = (int32_t)c->s.rb.stats.stalls;
    info[I_PACE] = n->state == KN_PLAYING ? kn_rb_pace_ppm(&c->s.rb) : 0;
    info[I_REPLAYS] = (int32_t)c->replays;
    info[I_BAD_INPUTS] = (int32_t)c->s.bad_inputs;
    info[I_PING] = kn_client_rtt_ms(n);
    info[I_DESYNC] = n->desync;
    info[I_SEND_EVERY] = (int32_t)c->s.send_every;
    info[I_LEFT_OUT] = (int32_t)c->s.left_out;
    info[I_DROPPED] = n->dropped_mask;
    info[I_BYE] = n->state == KN_SERVER_ENDED ? n->server_bye_reason : -1;
    int len = c->out_len;
    memcpy(out, c->out, (size_t)len);
    c->out_len = 0;
    return len;
}

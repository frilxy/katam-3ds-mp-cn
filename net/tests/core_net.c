/* The real client, session and rollback code and the relay of host.c as one
 * WebAssembly module, for core_net.js. Up to four players live in it; the game
 * itself, the clock and the links are JavaScript's. */
#include <emscripten.h>
#include "../session.h"
#include "../host.h"
#include <stdio.h>

EM_JS(void, h_save, (int who, int slot), { Module.host.save(who, slot); });
EM_JS(void, h_load, (int who, int slot), { Module.host.load(who, slot); });
EM_JS(void, h_advance, (int who, int k0, int k1, int k2, int k3, int cpu, int replay, int last),
      { Module.host.advance(who, [k0, k1, k2, k3], cpu, replay, last); });
EM_JS(void, h_checksum, (int who, int slot, uint64_t *out), { Module.host.checksum(who, slot, out); });
EM_JS(int, h_start, (int who, const uint8_t *save, int len, uint32_t seed, int slot, int mask),
      { return Module.host.start(who, save, len, seed >>> 0, slot, mask); });
EM_JS(void, h_send, (int who, const uint8_t *data, int len), { Module.host.send(who, data, len); });
EM_JS(void, h_relay_send, (int to, const uint8_t *data, int len), { Module.host.relaySend(to, data, len); });
EM_JS(void, h_trace, (int who, int type, uint32_t frame, int slot, int value), { Module.host.trace(who, type, frame >>> 0, slot, value); });

static kn_session S[KN_SLOTS];
static uint8_t save_buf[KN_SLOTS][KN_SAVE_MAX], io[KN_SAVE_MAX];
static kn_host R;
static uint8_t relay_save[KN_SAVE_MAX];

#define WHO ((int)(intptr_t)user)
static void g_save(void *user, int slot) { h_save(WHO, slot); }
static void g_load(void *user, int slot) { h_load(WHO, slot); }
static void g_advance(void *user, const uint16_t k[KN_SLOTS], uint8_t cpu, int replay)
{
    h_advance(WHO, k[0], k[1], k[2], k[3], cpu, replay, !S[WHO].rb.will_advance);
}
static uint64_t g_checksum(void *user, int slot) { uint64_t h; h_checksum(WHO, slot, &h); return h; }
static int g_start(void *user, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    return h_start(WHO, save, (int)len, seed, slot, mask);
}
static void g_trace(void *user, const kn_trace *ev)
{
    if (ev->type != KN_TR_FRAME && ev->type != KN_TR_REMOTE)
        h_trace(WHO, ev->type, ev->frame, ev->type == KN_TR_DESYNC ? ev->cpu_mask : ev->slot, ev->value);
}
static void c_send(void *user, const uint8_t *d, size_t n) { h_send(WHO, d, (int)n); }
static void r_send(void *user, uint64_t addr, const uint8_t *d, size_t n) { (void)user; h_relay_send((int)addr, d, (int)n); }

uint8_t *net_io(void) { return io; }
int net_slots(int who) { return kn_rb_slots_needed(&S[who].rb.cfg); }

/* limit: how far it can go back, 0 = the default; + 100 * the limit that the others hear of, 0 = the same */
int net_join(int who, uint32_t nonce, uint32_t now, int limit)
{
    kn_session_config sc = { .game = { g_save, g_load, g_advance, g_checksum, (void *)(intptr_t)who }, .start = g_start, .max_rollback = (uint8_t)(limit % 100),
                             .told_rollback = (uint8_t)(limit / 100), .trace = g_trace, .trace_user = (void *)(intptr_t)who };
    kn_client_config cc = { .save_buf = save_buf[who], .send = c_send, .send_user = (void *)(intptr_t)who };
    snprintf(cc.tag, sizeof cc.tag, "P%d", who + 1);
    if (kn_session_init(&S[who], &sc, &cc)) return -1;
    return kn_client_join(&S[who].client, nonce, now);
}
void net_recv(int who, int len, uint32_t now) { kn_session_recv(&S[who], io, (size_t)len, now); }
void net_update(int who, uint32_t now) { kn_client_update(&S[who].client, now); }
int net_frame(int who, uint32_t now, int key, int hold)
{
    uint16_t k = (uint16_t)key;
    return kn_session_frame(&S[who], now, hold ? NULL : &k);
}
int net_begin(int who, int len, uint32_t now) { return kn_client_start(&S[who].client, io, (uint32_t)len, now); }
void net_leave(int who, uint32_t now) { kn_client_leave(&S[who].client, KN_BYE_LEFT, now); }

enum { STATE, SLOT, PRESENT, CAN_START, FRAME, CONFIRMED, PACE, ROLLBACKS, REPLAYED, DEEPEST, STALLS, CHECKSUMS, BAD, FLUSHED, DESYNC };
int net_get(int who, int what)
{
    const kn_session *s = &S[who];
    const kn_client *c = &s->client;
    switch (what) {
    case STATE: return kn_client_state(c);
    case SLOT: return kn_client_slot(c);
    case PRESENT: return kn_client_present(c);
    case CAN_START: return kn_client_can_start(c);
    case FRAME: return (int)kn_rb_frame(&s->rb);
    case CONFIRMED: return (int)kn_rb_confirmed_frame(&s->rb);
    case PACE: return kn_rb_pace_ppm(&s->rb);
    case ROLLBACKS: return (int)s->rb.stats.rollbacks;
    case REPLAYED: return (int)s->rb.stats.replayed_frames;
    case DEEPEST: return (int)s->rb.stats.max_depth;
    case STALLS: return (int)s->rb.stats.stalls;
    case CHECKSUMS: return (int)s->rb.stats.checksums;
    case BAD: return (int)(s->bad_inputs + c->stats.rejected);
    case FLUSHED: return kn_client_flushed(c);
    default: return c->desync;
    }
}

void relay_begin(uint32_t seed)
{
    kn_host_config c = { .send = r_send, .save_buf = relay_save, .seed = seed };
    kn_host_init(&R, &c);
}
void relay_in(int from, int len, uint32_t now) { kn_host_recv(&R, (uint64_t)from, io, (size_t)len, now); }
void relay_tick(uint32_t now) { kn_host_update(&R, now); }
int relay_get(int what)
{
    return (int)(what == 0 ? R.stats.desyncs : what == 1 ? R.stats.checks_compared : R.stats.bad_packets + R.stats.gaps + R.stats.contradictions + R.stats.overruns);
}

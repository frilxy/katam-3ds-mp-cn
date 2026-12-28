/* The client and rollback session with the toy game, as a shared library.
 * server/tests/test_c_client.py loads it and connects it to the real server
 * code, without sockets and in virtual time. */
#include "../session.h"
#include "toy.h"

enum { HASHES = 4096 };

typedef void (*pc_send)(int id, const uint8_t *data, size_t len);

typedef struct {
    kn_session s;
    int id;
    pc_send send;
    toy_state live, snap[KN_RB_MAX_SLOTS];
    uint8_t save[KN_SAVE_MAX];
    uint64_t hash[HASHES];          /* confirmed: hash[i] is for frame 60 * i + 59 */
    uint32_t hashes;
} peer;

static void cb_save(void *user, int slot) { ((peer *)user)->snap[slot] = ((peer *)user)->live; }
static void cb_load(void *user, int slot) { ((peer *)user)->live = ((peer *)user)->snap[slot]; }
static uint64_t cb_checksum(void *user, int slot) { return toy_hash(&((peer *)user)->snap[slot]); }

static void cb_advance(void *user, const uint16_t in[KN_SLOTS], uint8_t cpu, int is_replay)
{
    (void)is_replay;
    toy_advance(&((peer *)user)->live, in, cpu);
}

static int cb_start(void *user, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask)
{
    (void)slot;
    (void)mask;
    toy_init(&((peer *)user)->live, save, len, seed);
    ((peer *)user)->hashes = 0;
    return 0;
}

static void cb_trace(void *user, const kn_trace *ev)
{
    peer *p = user;
    if (ev->type == KN_TR_HASH && p->hashes < HASHES)
        p->hash[p->hashes++] = ev->hash;
}

static void cb_send(void *user, const uint8_t *data, size_t len)
{
    peer *p = user;
    p->send(p->id, data, len);
}

peer *pc_new(int id, pc_send send, const uint8_t *rom, const uint8_t *build, const char *tag);
peer *pc_new(int id, pc_send send, const uint8_t *rom, const uint8_t *build, const char *tag)
{
    peer *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->id = id;
    p->send = send;
    kn_session_config sc = { .game = { cb_save, cb_load, cb_advance, cb_checksum, p },
                             .start = cb_start, .trace = cb_trace, .trace_user = p };
    kn_client_config cc = { .save_buf = p->save, .send = cb_send, .send_user = p };
    memcpy(cc.rom_sha1, rom, sizeof cc.rom_sha1);
    memcpy(cc.build_hash, build, sizeof cc.build_hash);
    snprintf(cc.tag, sizeof cc.tag, "%s", tag);
    if (kn_session_init(&p->s, &sc, &cc) != 0) {
        free(p);
        return NULL;
    }
    return p;
}

#define API(ret, name, ...) ret name(__VA_ARGS__); ret name(__VA_ARGS__)

API(void, pc_free, peer *p) { free(p); }
API(int, pc_join, peer *p, uint32_t nonce, uint32_t now) { return kn_client_join(&p->s.client, nonce, now); }
API(int, pc_start, peer *p, const uint8_t *save, uint32_t len, uint32_t now)
{
    return kn_client_start(&p->s.client, save, len, now);
}
API(int, pc_can_start, peer *p) { return kn_client_can_start(&p->s.client); }
API(void, pc_set_treasures, peer *p, const uint8_t *t, uint32_t now) { kn_client_set_treasures(&p->s.client, t, now); }
API(void, pc_set_colour, peer *p, int colour, uint32_t now) { kn_client_set_colour(&p->s.client, (uint8_t)colour, now); }
API(int, pc_colour, peer *p, int slot) { return kn_client_colour(&p->s.client, slot); }
API(int, pc_picks, peer *p, int slot) { return kn_client_colour_picks(&p->s.client, slot); }
API(int, pc_treasures, peer *p, uint8_t *out)
{
    const uint8_t *t = kn_client_treasures(&p->s.client);
    if (t)
        memcpy(out, t, KN_TREASURES_SIZE);
    return t != NULL;
}
API(void, pc_leave, peer *p, uint32_t now) { kn_client_leave(&p->s.client, KN_BYE_LEFT, now); }
API(int, pc_flushed, peer *p) { return kn_client_flushed(&p->s.client); }
API(void, pc_recv, peer *p, const uint8_t *data, size_t len, uint32_t now)
{
    /* An exact heap copy, so that a sanitizer sees any read past the end. */
    uint8_t *copy = malloc(len ? len : 1);
    if (!copy)
        return;
    memcpy(copy, data, len);
    kn_session_recv(&p->s, copy, len, now);
    free(copy);
}
API(int, pc_frame, peer *p, uint32_t now, uint16_t keys) { return (int)kn_session_frame(&p->s, now, &keys); }
API(int, pc_state, peer *p) { return (int)kn_client_state(&p->s.client); }
API(int, pc_slot, peer *p) { return kn_client_slot(&p->s.client); }
API(uint32_t, pc_game, peer *p) { return p->s.client.game_id; }
API(uint32_t, pc_frames, peer *p) { return kn_rb_frame(&p->s.rb); }
API(uint32_t, pc_bad_inputs, peer *p) { return p->s.bad_inputs; }
API(int, pc_desync, peer *p) { return p->s.client.desync; }
API(uint32_t, pc_hashes, peer *p) { return p->hashes; }
API(uint64_t, pc_hash, peer *p, uint32_t i) { return p->hash[i]; }

/* net/host.c as a shared library with a few windows into its state, so that
 * server/tests/test_host.py can run the server's tests against it. */
#include "../host.h"

#include <stdlib.h>
#include <string.h>

typedef void (*ph_send)(uint64_t addr, const uint8_t *data, size_t len);

typedef struct {
    kn_host h;
    ph_send send;
    uint8_t save[KN_SAVE_MAX];
} peer_host;

enum { P_IS, P_TOKEN, P_ADDR, P_NEXT, P_LOADED, P_CHECKS, P_DROP_WAITS, P_LAST_RX };
enum { H_STATE, H_GAME, H_SAVE_LEN, H_CHUNKS, H_MISSING, H_BYES, H_DESYNC_LEFT, H_DESYNC_SENT, H_DESYNC_FRAME, H_FLUSHED, H_ALL };

peer_host *ph_new(uint64_t seed, ph_send send);
void ph_free(peer_host *p);
void ph_recv(peer_host *p, uint64_t addr, const uint8_t *data, size_t len, uint32_t now);
void ph_update(peer_host *p, uint32_t now);
void ph_lost(peer_host *p, uint64_t addr, uint32_t now);
void ph_close(peer_host *p, uint32_t now);
uint64_t ph_get(const peer_host *p, int what);
uint64_t ph_player(const peer_host *p, int slot, int what);
void ph_set_next(peer_host *p, int slot, uint32_t next);
size_t ph_tag(const peer_host *p, int slot, char *out);
int ph_check(const peer_host *p, int slot, uint32_t frame);

static void send_out(void *user, uint64_t addr, const uint8_t *data, size_t len)
{
    ((peer_host *)user)->send(addr, data, len);
}

peer_host *ph_new(uint64_t seed, ph_send send)
{
    peer_host *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->send = send;
    kn_host_config c = { .send = send_out, .send_user = p, .save_buf = p->save, .seed = seed };
    if (kn_host_init(&p->h, &c) != 0) {
        free(p);
        return NULL;
    }
    return p;
}

void ph_free(peer_host *p) { free(p); }
void ph_recv(peer_host *p, uint64_t addr, const uint8_t *data, size_t len, uint32_t now) { kn_host_recv(&p->h, addr, data, len, now); }
void ph_update(peer_host *p, uint32_t now) { kn_host_update(&p->h, now); }
void ph_lost(peer_host *p, uint64_t addr, uint32_t now) { kn_host_lost(&p->h, addr, now); }
void ph_close(peer_host *p, uint32_t now) { kn_host_close(&p->h, now); }
void ph_set_next(peer_host *p, int slot, uint32_t next) { p->h.c[slot].next = next; }

uint64_t ph_get(const peer_host *p, int what)
{
    const kn_host *h = &p->h;
    uint64_t n = 0;
    switch (what) {
    case H_STATE: return h->state;
    case H_GAME: return h->game_id;
    case H_SAVE_LEN: return h->save_len;
    case H_CHUNKS: return h->chunks;
    case H_MISSING: return h->missing;
    case H_BYES:
        for (int i = 0; i < KN_HOST_BYES; i++)
            n += h->byes[i].left > 0;
        return n;
    case H_DESYNC_LEFT: return (uint64_t)h->desync_left;
    case H_DESYNC_SENT: return (uint64_t)h->desync_sent;
    case H_DESYNC_FRAME: return h->desync.frame;
    case H_FLUSHED: return (uint64_t)kn_host_flushed(h);
    case H_ALL: return kn_crc32((const uint8_t *)h, sizeof *h);     /* to see whether anything changed */
    default: return 0;
    }
}

uint64_t ph_player(const peer_host *p, int slot, int what)
{
    const kn_host_client *c = &p->h.c[slot];
    uint64_t n = 0;
    switch (what) {
    case P_IS: return c->is;
    case P_TOKEN: return c->token;
    case P_ADDR: return c->addr;
    case P_NEXT: return c->next;
    case P_LOADED: return (uint64_t)c->loaded;
    case P_CHECKS:
        for (int k = 0; k < KN_HOST_CHECKS; k++)
            n += p->h.checks[k].mask >> slot & 1;
        return n;
    case P_DROP_WAITS: return c->drop_waits;
    case P_LAST_RX: return c->last_rx;
    default: return 0;
    }
}

int ph_check(const peer_host *p, int slot, uint32_t frame)
{
    for (int k = 0; k < KN_HOST_CHECKS; k++)
        if ((p->h.checks[k].mask >> slot & 1) && p->h.checks[k].frame == frame)
            return 1;
    return 0;
}

size_t ph_tag(const peer_host *p, int slot, char *out)
{
    memcpy(out, p->h.c[slot].tag.text, p->h.c[slot].tag.len);
    return p->h.c[slot].tag.len;
}

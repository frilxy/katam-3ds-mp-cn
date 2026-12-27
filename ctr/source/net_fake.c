// Offline stand-in for multiplayer. No packets are sent. It walks through every
// state with made-up players, and in play it really rolls the game back and
// replays it, comparing checksums, so the shell's side of rollback is exercised.
//
// To see each error screen, connect to one of these ports:
//   1 wrong protocol  2 wrong ROM  3 wrong build  4 full  5 already started
//   6 bad nametag     7 no answer  8 lost while playing
#include "net_if.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING (NIF_ROLLBACK_MAX + 1)

static struct {
    NifState state;
    NifConnect conn;
    uint64_t since, now;
    const char *error;
    uint8_t *save;
    size_t save_len;
    // play
    uint8_t *ring; // states before frames f-12..f
    uint16_t keys[RING][APP_PLAYERS];
    size_t state_size;
    NifStats stats;
} n;

static void set(NifState s) {
    n.state = s;
    n.since = n.now;
}

static void fail(const char *why) {
    n.error = why;
    set(NIF_ERROR);
}

NifState nif_state(void) { return n.state; }
const char *nif_last_error(void) { return n.error ? n.error : ""; }
const char *nif_notice(void) { return NULL; }
const char *nif_missing(void) { return NULL; }
bool nif_closing(void) { return false; }

void nif_leave(void) {
    free(n.save);
    free(n.ring);
    memset(&n, 0, sizeof n);
}

bool nif_connect(const NifConnect *c, uint64_t now_ms) {
    nif_leave();
    n.conn = *c;
    n.now = now_ms;
    set(NIF_CONNECTING);
    return true;
}

static int players(void) {
    if (n.state == NIF_CONNECTING) return 0;
    if (n.state != NIF_LOBBY) return APP_PLAYERS;
    uint64_t t = (n.now - n.since) / 1500 + 1;
    return t > APP_PLAYERS ? APP_PLAYERS : (int)t;
}

void nif_poll(uint64_t now_ms) {
    static const char *const refused[] = {
        "",
        "The server uses a different version of the network protocol. Update this app or the server.",
        "Your ROM is not the same version as the other players' ROM.",
        "Your copy of this app is not the same build as the other players' copy.",
        "The session is full. It holds 4 players.",
        "The game has already started. Wait for it to end and try again.",
        "The server did not accept your nametag. Change it in Settings.",
    };
    n.now = now_ms;
    uint64_t t = now_ms - n.since;
    uint16_t port = n.conn.port;
    if (n.state == NIF_CONNECTING) {
        if (port == 7) {
            if (t > 5000) fail("No answer from the server. Check the address, and that the server is running.");
        } else if (t > 1000) {
            if (port >= 1 && port <= 6) fail(refused[port]);
            else set(NIF_LOBBY);
        }
    } else if (n.state == NIF_STARTING && t > 1000) {
        set(NIF_PLAYING);
    } else if (n.state == NIF_PLAYING && port == 8 && t > 10000) {
        fail("The connection to the server was lost.");
    }
}

void nif_lobby(NifLobby *out) {
    static const char *const tags[APP_PLAYERS] = {"", "Fake Two", "3", "WWWWWWWWWWWW"};
    memset(out, 0, sizeof *out);
    int count = players();
    for (int i = 0; i < APP_PLAYERS; i++) {
        NifPlayer *p = &out->player[i];
        p->present = i < count;
        p->ping_ms = i == 0 ? 42 + (int)(n.now / 1000 % 7) : -1;
        if (p->present) snprintf(p->tag, sizeof p->tag, "%s", i ? tags[i] : n.conn.tag);
    }
    out->local_slot = out->leader_slot = count ? 0 : -1;
    out->can_start = n.state == NIF_LOBBY && count >= 2;
    uint64_t t = (n.now - n.since) / 10;
    out->start_percent = n.state == NIF_STARTING ? (t > 100 ? 100 : (int)t) : 0;
}

bool nif_request_start(const uint8_t *save, size_t len) {
    if (n.state != NIF_LOBBY || players() < 2 || !len) return false;
    uint8_t *copy = malloc(len);
    if (!copy) return false;
    memcpy(copy, save, len);
    free(n.save);
    n.save = copy;
    n.save_len = len;
    set(NIF_STARTING);
    return true;
}

bool nif_start_info(NifStart *out) {
    if (n.state != NIF_PLAYING) return false;
    *out = (NifStart){0x4B41544D, 0xF, 0, n.save, n.save_len};
    return true;
}

uint32_t nif_game_id(void) { return n.state == NIF_PLAYING ? (uint32_t)n.since | 1 : 0; }

static uint16_t scripted(uint32_t frame, int slot) {
    uint32_t h = (frame / 40 + 1) * 2654435761u + (uint32_t)slot * 40503u;
    return (uint16_t)(h >> 16 & 0xF2); // directions and B
}

bool nif_advance(uint16_t local_keys, uint32_t flags, const NifGame *g) {
    NifStats *s = &n.stats;
    if (n.state != NIF_PLAYING) return false;
    if (!n.ring) {
        n.state_size = g->state_size();
        n.ring = calloc(RING, n.state_size); // a snapshot may look at what its place held before
        if (!n.ring) {
            fail("Not enough memory for online play.");
            return false;
        }
    }
    s->ping_ms = 42;
    s->speed_ppm = s->frame / 600 % 2 ? 1000 : -1000;
    if (s->frame / 300 > s->stalls) { // a one-frame wait every 5 s
        s->stalls++;
        return false;
    }

    uint32_t depth = s->frame / 40 % NIF_ROLLBACK_MAX + 1;
    if (s->frame % 40 == 20 && s->frame >= RING) {
        uint64_t before = g->state_hash();
        g->state_load(n.ring + (s->frame - depth) % RING * n.state_size);
        for (uint32_t f = s->frame - depth; f < s->frame; f++) {
            g->state_save(n.ring + f % RING * n.state_size);
            g->run(n.keys[f % RING], 0, APP_NO_VIDEO | APP_NO_AUDIO);
        }
        if (g->state_hash() != before) s->desyncs++;
        s->rollbacks++;
        s->replayed += depth;
        s->rollback_last = (int)depth;
        if ((int)depth > s->rollback_max) s->rollback_max = (int)depth;
    }
    uint16_t *k = n.keys[s->frame % RING];
    k[0] = local_keys & APP_KEYS_MASK;
    for (int i = 1; i < APP_PLAYERS; i++) k[i] = scripted(s->frame, i);
    g->state_save(n.ring + s->frame % RING * n.state_size);
    g->run(k, 0, flags);
    s->frame++;
    s->confirmed = s->frame > 6 ? s->frame - 6 : 0;
    return true;
}

void nif_stats(NifStats *out) { *out = n.stats; }

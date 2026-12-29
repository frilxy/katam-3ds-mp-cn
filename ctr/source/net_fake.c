// Offline stand-in for multiplayer. No packets are sent. It walks through every
// state with made-up players, and in play it really rolls the game back and
// replays it, comparing checksums, so the shell's side of rollback is exercised.
//
// Local games: a list that fills up with games of every kind. One can be joined; its host ends it after a while.
//
// To see each error screen, connect to one of these ports:
//   1 wrong protocol  2 wrong ROM  3 wrong build  4 full  5 already started
//   6 bad nametag     7 no answer  8 lost while playing
//   9 two of the others drop out: "Fake Two" is lost in frame 600, the last one leaves in frame 1200
//  10 the game stands still for 8 s in frame 600, because of the last one, and in frame 900, because of the own connection
#include "net_if.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING (NIF_ROLLBACK_MAX + 1)

static struct {
    NifState state;
    NifConnect conn;
    uint64_t since, now, stands_since;
    const char *error;
    uint8_t *save;
    size_t save_len;
    bool has_treasures; // of this console's save
    uint8_t treasures[NIF_TREASURES];
    uint8_t wish, picks; // of this console
    // play
    uint8_t *ring; // states before frames f-12..f
    uint16_t keys[RING][APP_PLAYERS];
    size_t state_size;
    NifStats stats;
} n;

// Who has dropped out before frame f runs. The same for a replay of it.
static uint8_t dropped_at(uint32_t f) {
    if (n.conn.way != NIF_INTERNET || n.conn.port != 9) return 0;
    return (uint8_t)((f >= 600 ? 2 : 0) | (f >= 1200 ? 8 : 0));
}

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

// --- Games nearby ---

static bool scanning;
static uint64_t scan_from; // 0: with the next nif_poll()

const char *nif_local_missing(void) { return NULL; }
const char *nif_scan_start(const uint8_t rom_sha1[20], const uint8_t build_id[16]) {
    (void)rom_sha1, (void)build_id;
    scanning = true, scan_from = 0;
    return NULL;
}
void nif_scan_stop(void) { scanning = false; }
int nif_scan_list(NifNear out[NIF_NEAR_MAX]) {
    static const struct { uint32_t from_ms; NifNear game; } all[NIF_NEAR_MAX] = {
        {3000, {11, "Fake Host", 1, NIF_NEAR_FITS}}, {5000, {12, "WWWWWWWWWWWW", 2, NIF_NEAR_ROM}}, {4000, {13, "Other", 1, NIF_NEAR_BUILD}},
        {5000, {14, "Four", 4, NIF_NEAR_FULL}}, {5000, {15, "Playing", 2, NIF_NEAR_STARTED}}};
    const uint64_t t = scan_from ? n.now - scan_from : 0;
    int count = 0;
    if (!scanning || t < 1500) return -1;
    for (int i = 0; i < NIF_NEAR_MAX; i++)
        if (t >= all[i].from_ms) out[count++] = all[i].game;
    return count;
}

void nif_leave(void) {
    free(n.save);
    free(n.ring);
    memset(&n, 0, sizeof n);
}

bool nif_connect(const NifConnect *c, uint64_t now_ms) {
    nif_leave();
    n.conn = *c;
    n.now = now_ms;
    n.wish = NIF_OWN_COLOUR;
    set(NIF_CONNECTING);
    return true;
}

static int players(void) {
    if (n.state == NIF_CONNECTING) return 0;
    if (n.state != NIF_LOBBY) return APP_PLAYERS;
    uint64_t t = (n.now - n.since) / 1500 + 1 + (n.conn.way == NIF_LOCAL_JOIN);
    return t > APP_PLAYERS ? APP_PLAYERS : (int)t;
}

void nif_poll(uint64_t now_ms) {
    static const char *const refused[] = {
        "",
        "The server has a different version.",
        "You have different ROMs.",
        "You have different versions.",
        "The game is full.",
        "The game has already started.",
        "This name isn't allowed.",
    };
    n.now = now_ms;
    if (scanning && !scan_from) scan_from = now_ms;
    uint64_t t = now_ms - n.since;
    uint16_t port = n.conn.way == NIF_INTERNET ? n.conn.port : 0;
    if (n.state == NIF_CONNECTING) {
        if (port == 7) {
            if (t > 5000) fail("No answer from the server.");
        } else if (t > 1000) {
            if (port >= 1 && port <= 6) fail(refused[port]);
            else set(NIF_LOBBY);
        }
    } else if (n.state == NIF_LOBBY && n.conn.way == NIF_LOCAL_JOIN && t > 6000) {
        fail("The host ended the game.");
    } else if (n.state == NIF_STARTING && t > 1000) {
        set(NIF_PLAYING);
    } else if (n.state == NIF_PLAYING && port == 8 && t > 10000) {
        fail("Lost the connection to the server.");
    }
}

void nif_set_treasures(const uint8_t *treasures) {
    if (n.state != NIF_CONNECTING && n.state != NIF_LOBBY) return;
    n.has_treasures = treasures;
    memset(n.treasures, 0, sizeof n.treasures);
    if (treasures) memcpy(n.treasures, treasures, sizeof n.treasures);
}

void nif_set_colour(uint8_t colour) {
    if (n.state != NIF_CONNECTING && n.state != NIF_LOBBY) return;
    if (colour >= NIF_PAINTS) colour = NIF_OWN_COLOUR;
    if (colour != n.wish && n.state == NIF_LOBBY) n.picks++;
    n.wish = colour;
}

// Colours of the made-up players, as far as the save has them. The last one picks another one every 4 s in the lobby.
static void colours(NifLobby *l) {
    static const uint8_t wish[APP_PLAYERS] = {NIF_OWN_COLOUR, 3, 5, NIF_OWN_COLOUR};
    const uint8_t turns = n.state == NIF_LOBBY ? (uint8_t)((n.now - n.since) / 4000) : 0;
    const bool join = n.conn.way == NIF_LOCAL_JOIN;
    l->has_treasures = l->local_slot >= 0 && (join || n.has_treasures);
    if (l->has_treasures) memcpy(l->treasures, n.treasures, sizeof l->treasures);
    if (join && l->has_treasures) memset(l->treasures, 0xFF, sizeof l->treasures); // the made-up host has everything
    const unsigned paints = l->treasures[20] | (unsigned)l->treasures[21] << 8;
    for (int i = 0; i < APP_PLAYERS; i++) {
        NifPlayer *p = &l->player[i];
        uint8_t c = i == l->local_slot ? n.wish : i == 3 && turns % 2 ? 0 : wish[i];
        const bool there = c < NIF_SAVE_PAINTS ? l->has_treasures && paints >> c & 1 : c < NIF_PAINTS;
        p->colour = p->present && there ? c : NIF_OWN_COLOUR;
        p->colour_picks = i == l->local_slot ? n.picks : i == 3 && l->has_treasures && paints & 1 ? turns : 0;
    }
}

void nif_lobby(NifLobby *out) {
    static const char *const tags[APP_PLAYERS] = {"", "Fake Two", "3", "WWWWWWWWWWWW"};
    static const int away[APP_PLAYERS] = {42, 118, 9, 1204};
    memset(out, 0, sizeof *out);
    int count = players();
    for (int i = 0; i < APP_PLAYERS; i++) {
        NifPlayer *p = &out->player[i];
        p->present = i < count;
        const bool gone = n.state == NIF_PLAYING && n.stats.cpu_mask >> i & 1;
        p->ping_ms = p->present && !gone ? away[i] + (int)((n.now / 1000 + (uint64_t)i) % 7) : -1;
        p->gone = !gone ? NIF_HERE : i == 1 ? NIF_LOST : NIF_LEFT;
        if (p->present) snprintf(p->tag, sizeof p->tag, "%s", i ? tags[i] : n.conn.tag);
    }
    out->local_slot = out->leader_slot = count ? 0 : -1;
    if (count > 1 && n.conn.way == NIF_LOCAL_JOIN) {
        out->local_slot = 1;
        snprintf(out->player[0].tag, sizeof out->player[0].tag, "Fake Host");
        snprintf(out->player[1].tag, sizeof out->player[1].tag, "%s", n.conn.tag);
    }
    out->can_start = n.state == NIF_LOBBY && count >= 2 && !out->local_slot;
    colours(out);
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
    NifLobby l;
    nif_lobby(&l);
    *out = (NifStart){0x4B41544D, 0xF, 0, n.save, n.save_len, {12, 12, 12, 12}, {0}};
    for (int i = 0; i < APP_PLAYERS; i++) out->colour[i] = l.player[i].colour;
    return true;
}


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
            fail("Not enough memory. Restart the console.");
            return false;
        }
    }
    s->ping_ms = 42;
    s->waits_for = 1, s->silent_ms = 0;
    if (n.conn.way == NIF_INTERNET && n.conn.port == 10 && (s->frame == 600 || s->frame == 900)) {
        if (!n.stands_since) n.stands_since = n.now;
        if (n.now - n.stands_since < 8000) {
            if (s->frame == 600) s->waits_for = 3;
            else s->silent_ms = (int)(n.now - n.stands_since) + 200;
            return false;
        }
    } else {
        n.stands_since = 0;
    }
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
            g->run(n.keys[f % RING], dropped_at(f), APP_NO_VIDEO | APP_NO_AUDIO);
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
    s->cpu_mask = dropped_at(s->frame);
    g->run(k, s->cpu_mask, flags);
    s->frame++;
    s->confirmed = s->frame > 6 ? s->frame - 6 : 0;
    return true;
}

int nif_replay_due(void) {
    const uint32_t f = n.stats.frame;
    return n.state == NIF_PLAYING && f / 300 <= n.stats.stalls && f % 40 == 20 && f >= RING ? (int)(f / 40 % NIF_ROLLBACK_MAX) + 1 : 0;
}

bool nif_must_wait(void) { return false; }

void nif_stats(NifStats *out) { *out = n.stats; }

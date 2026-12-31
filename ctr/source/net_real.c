// Multiplayer: net_if.h on top of the client, rollback and sockets in ../../net. In a local game packets travel
// by console/uds_link.h, and the console that hosts it also does the server's part, with ../../net/host.c.
#include "../../net/session.h"
#include "../../net/udp.h"
#include "diag.h"
#include "diag_net_trace.h"
#include "net_if.h"
#include "savelist.h"
#include "sha1.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__3DS__) || defined(NIF_LOCAL) // the tests against the server have no local wireless
#define LOCAL 1
#include "../../net/host.h"
#include "console/uds_link.h"
#else
#define LOCAL 0
#endif

#define MAX_ROLLBACK NIF_ROLLBACK_MAX
#define DATAGRAMS_MAX 64 // per poll, so that a flood cannot hold up the frame
#define LINE 32          // snapshots start on a cache line
#define LEAVING_MAX 4
#define HASH_PARTS APP_HASH_PARTS

// The real game can also say which part of the state a hash belongs to.
extern uint64_t KatamStateHash(uint32_t *regions) __attribute__((weak));

_Static_assert(NIF_TAG_MAX == KN_TAG_MAX && APP_PLAYERS == KN_SLOTS, "same limits on both sides");
_Static_assert(NIF_TREASURES == KN_TREASURES_SIZE && NIF_OWN_COLOUR == KN_COLOUR_OWN && NIF_SAVE_PAINTS == KN_SAVE_PAINTS && NIF_PAINTS == KN_PAINTS,
               "same bytes on both sides");
_Static_assert(MAX_ROLLBACK <= KN_RB_MAX_ROLLBACK, "within what the session can do");

static kn_session s;
static kn_udp udp = {.fd = -1, .old = -1};
static uint32_t attempts;
static uint32_t now; // at the last call that told the time

// Sessions that are over but still have a goodbye to send. Each has its own
// socket, so a new session can start meanwhile.
static struct {
    bool busy;
    kn_client client;
    kn_udp udp;
} leaving[LEAVING_MAX];

static struct {
    NifState state;
    const char *error, *notice;
    char error_text[160];
    uint8_t *save; // KN_SAVE_MAX bytes, then room to check it
    bool save_seen, save_bad; // the received one was checked; it cannot be used
    char tag[APP_PLAYERS][NIF_TAG_MAX + 1]; // last known, also of players who left
    int host;        // whose save is being shared
    int leader;      // the host of the lobby, slot + 1, 0 = not known
    bool uploaded;   // it is ours
    bool has_treasures; // what this console chose in the lobby, also before it has joined
    uint8_t treasures[NIF_TREASURES], colour;
    // play
    bool started;
    NifStart start;
    const NifGame *game;
    uint32_t flags;
    uint8_t *ring; // snapshots, allocated once per session
    size_t stride;
    uint32_t live;                             // the frame the live state is at
    uint32_t slot_frame[KN_RB_MAX_SLOTS];
    uint64_t slot_hash[KN_RB_MAX_SLOTS]; // only for frames that are compared
    uint32_t slot_parts[KN_RB_MAX_SLOTS][HASH_PARTS];
    int checked; // the slot whose hash was asked for last
    uint8_t cpu_mask;
    bool redrawn;
    uint32_t desyncs;
    // for the log
    kn_client_stats counted;
    uint32_t lost, left_out, net_errors;
    bool bad_noted;
} n;

static bool is_local; // the session does not go through a server

const char *nif_missing(void) { return NULL; }
NifState nif_state(void) { return n.state; }
const char *nif_last_error(void) { return n.error ? n.error : ""; }

const char *nif_notice(void) {
    const char *t = n.notice;
    n.notice = NULL;
    return t;
}

static void fail(const char *why) {
    n.error = why;
    n.state = NIF_ERROR;
}

// --- What the rollback session calls ----------------------------------------

static uint64_t hash_state(uint32_t parts[HASH_PARTS]) {
    return KatamStateHash ? KatamStateHash(parts) : n.game->state_hash();
}

static void log_hash(uint32_t frame, uint64_t hash, const uint32_t parts[HASH_PARTS]) {
    if (KatamStateHash) diag_hash(frame, hash, parts, HASH_PARTS);
    else diag_hash(frame, hash, NULL, 0);
}

static void cb_save(void *user, int slot) {
    (void)user;
    n.game->state_save(n.ring + (size_t)slot * n.stride);
    n.slot_frame[slot] = n.live;
    // The hash is of the live state, so take it now: later it would cost a
    // restore. A replay that corrects this frame saves and hashes it again.
    if (n.live % KN_RB_CHECK_INTERVAL == 0) n.slot_hash[slot] = hash_state(n.slot_parts[slot]);
}

static void cb_load(void *user, int slot) {
    (void)user;
    n.game->state_load(n.ring + (size_t)slot * n.stride);
    n.live = n.slot_frame[slot];
}

static void cb_advance(void *user, const uint16_t keys[KN_SLOTS], uint8_t cpu_mask, int is_replay) {
    (void)user;
    uint32_t flags = is_replay ? APP_NO_VIDEO | APP_NO_AUDIO : n.flags;
    // When no new frame will follow, the last replayed one is the picture to show.
    if (is_replay && !s.rb.will_advance && n.live + 1 == kn_rb_frame(&s.rb)) {
        flags = n.flags | APP_NO_AUDIO;
        n.redrawn = !(flags & APP_NO_VIDEO);
    }
    n.game->run(keys, cpu_mask, flags);
    n.live++;
}

static uint64_t cb_checksum(void *user, int slot) {
    (void)user;
    n.checked = slot;
    return n.slot_hash[slot];
}

static int cb_start(void *user, const uint8_t *save, uint32_t len, uint32_t seed, uint8_t slot, uint8_t mask) {
    (void)user;
    n.save_bad = !save_is_ready(save, len, n.save + KN_SAVE_MAX);
    if (n.save_bad) return -1;
    n.start = (NifStart){.seed = seed, .player_mask = mask, .local_slot = slot, .save = save, .save_len = len};
    for (int i = 0; i < APP_PLAYERS; i++)
        if (mask >> i & 1) n.start.max_rollback[i] = s.rb.cfg.peer_rollback[i];
    memcpy(n.start.colour, s.client.start_colour, sizeof n.start.colour);
    n.started = true;
    return 0;
}

static void on_desync(void) {
    const kn_desync_msg *d = &s.client.desync_info;
    int32_t differ = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        if ((d->present_mask >> i & 1) && d->hash[i] != d->hash[n.start.local_slot]) differ |= 1 << i;
    n.desyncs++;
    diag_event(DIAG_E_NOTE, (int32_t)d->frame, differ, "desync: last frame, slots that differ from this console, 0 = heard of it too late to know");
}

static void on_trace(void *user, const kn_trace *ev) {
    diag_net_trace(user, ev);
    if (ev->type == KN_TR_FRAME) n.cpu_mask = ev->cpu_mask;
    else if (ev->type == KN_TR_HASH) log_hash(ev->frame + 1, ev->hash, n.slot_parts[n.checked]); // diag counts states, not frames
    else if (ev->type == KN_TR_DESYNC) on_desync();
}

// --- State ------------------------------------------------------------------

static const char *refusal(void) {
    switch (s.client.refuse_reason) {
    case KN_REFUSE_VERSION:
        if (is_local) return "You have different versions.";
        return "The server has a different version.";
    case KN_REFUSE_ROM: return "You have different ROMs.";
    case KN_REFUSE_BUILD: return "You have different versions.";
    case KN_REFUSE_FULL: return "The game is full.";
    case KN_REFUSE_STARTED: return "The game has already started.";
    case KN_REFUSE_TAG:
        return "This name isn't allowed.";
    default:
        snprintf(n.error_text, sizeof n.error_text, "The %s refused the connection%s%s", is_local ? "other console" : "server", s.client.refuse_text[0] ? ": " : ".",
                 s.client.refuse_text);
        return n.error_text;
    }
}

static int bits(unsigned m) { return __builtin_popcount(m); }

static const char bad_save[] = "The host's save is damaged.";

// A received save, before the server hears that it is here: until then nobody starts. All consoles check the same
// bytes in the same way, so none of the others starts with it either.
static void check_save(void) {
    kn_client *c = &s.client;
    if (c->state != KN_DOWNLOADING || !c->save_ready) n.save_seen = false;
    else if (!n.save_seen) {
        n.save_seen = true;
        if (save_is_ready(n.save, c->save_len, n.save + KN_SAVE_MAX)) return;
        diag_event(DIAG_E_NOTE, (int32_t)c->save_crc, (int32_t)c->save_len, "save refused: checksum, bytes");
        kn_client_leave(c, KN_BYE_ERROR, now);
        fail(bad_save);
    }
}

static const char *ended(void) { // the server or the host said goodbye
    static const char *const server[] = {
        [KN_BYE_SERVER_CLOSED] = "The server was closed.",
        [KN_BYE_TIMED_OUT] = "Connection lost.",
        [KN_BYE_BEHIND] = "Your connection was too slow.",
        [KN_BYE_SAVE_STALLED] = "Your connection was too slow.",
        [KN_BYE_TOO_LATE] = "Connection lost.",
        [KN_BYE_UNKNOWN] = "The server was restarted.",
    };
    static const char *const host[] = {
        [KN_BYE_SERVER_CLOSED] = "The host ended the game.",
        [KN_BYE_TIMED_OUT] = "Connection lost.",
        [KN_BYE_BEHIND] = "Your connection was too slow.",
        [KN_BYE_SAVE_STALLED] = "Your connection was too slow.",
        [KN_BYE_TOO_LATE] = "Connection lost.",
        [KN_BYE_UNKNOWN] = "Connection lost.", // hosts do not say this
    };
    unsigned why = s.client.server_bye_reason <= KN_BYE_UNKNOWN ? s.client.server_bye_reason : KN_BYE_TOO_LATE;
    return is_local ? host[why] : server[why];
}

static const char *new_host(int slot) {
    if (slot == kn_client_slot(&s.client)) snprintf(n.error_text, sizeof n.error_text, "You're the host now.");
    else snprintf(n.error_text, sizeof n.error_text, "%s is the host now.", n.tag[slot]);
    return n.error_text;
}

static void update_state(void) {
    const kn_client *c = &s.client;
    if (n.state == NIF_OFF || n.state == NIF_ERROR) return;
    if (c->have_lobby)
        for (int i = 0; i < APP_PLAYERS; i++)
            if (c->lobby.present_mask >> i & 1) memcpy(n.tag[i], c->lobby.tags[i].text, sizeof n.tag[i]);
    switch (c->state) {
    case KN_IDLE:
    case KN_JOINING: n.state = NIF_CONNECTING; break;
    case KN_LOBBY_JOINED: {
        const int to = kn_client_leader(c);
        const bool other = n.leader && to >= 0 && to + 1 != n.leader; // the one before has left
        if (n.state == NIF_STARTING) {
            n.notice = bits(c->lobby.present_mask) < 2
                           ? "The other players left."
                       : other ? new_host(to)
                       : n.uploaded && to != kn_client_slot(c)
                           ? "Another player is the host now."
                           : "Couldn't start the game.";
            n.uploaded = false;
        } else if (other) {
            n.notice = new_host(to);
        }
        n.leader = to + 1;
        n.state = NIF_LOBBY;
        break;
    }
    case KN_REQUESTING:
    case KN_UPLOADING:
    case KN_DOWNLOADING:
        // Another player's start can overtake ours. Then it is their save after all.
        if (!n.leader) n.leader = kn_client_leader(c) + 1; // joined just before the start
        if (n.state != NIF_STARTING || (n.uploaded && c->state == KN_DOWNLOADING)) n.host = kn_client_leader(c);
        if (c->state != KN_REQUESTING) n.uploaded = c->state == KN_UPLOADING;
        n.state = NIF_STARTING;
        break;
    case KN_PLAYING:
        if (n.state != NIF_STARTING && n.state != NIF_PLAYING) n.host = -1;
        n.state = NIF_PLAYING;
        break;
    case KN_REFUSED: fail(refusal()); break;
    case KN_TIMED_OUT:
        if (is_local) fail(c->slot == KN_SLOT_NONE ? "No answer from the host."
                                                   : "Connection lost.");
        else fail(c->slot == KN_SLOT_NONE ? "No answer from the server."
                                     : "Connection lost.");
        break;
    case KN_SERVER_ENDED:
        fail(ended());
        break;
    case KN_FAILED: fail(n.save_bad ? bad_save : "The game is out of sync."); break;
    case KN_LEFT: n.state = NIF_OFF; break;
    }
    if (n.state == NIF_ERROR)
        diag_event(DIAG_E_NOTE, c->state, c->state == KN_REFUSED ? c->refuse_reason : c->server_bye_reason,
                   "session ended: client state, reason");
}

static void count_packets(void) {
    const kn_client_stats *c = kn_client_get_stats(&s.client);
    diag_count(DIAG_C_PKT_IN, (int32_t)(c->packets_in - n.counted.packets_in));
    diag_count(DIAG_C_PKT_OUT, (int32_t)(c->packets_out - n.counted.packets_out));
    diag_count(DIAG_C_PKT_LATE, (int32_t)(c->input_late - n.counted.input_late));
    if (c->input_lost > n.lost) { // an estimate that also goes down again
        diag_count(DIAG_C_PKT_LOST, (int32_t)(c->input_lost - n.lost));
        n.lost = c->input_lost;
    }
    if (!n.bad_noted && (s.bad_inputs || c->rejected)) {
        n.bad_noted = true;
        diag_event(DIAG_E_NOTE, (int32_t)s.bad_inputs, (int32_t)c->rejected, "first unusable packet: inputs, others");
    }
    n.counted = *c;
    if (!n.started) return;
    kn_link_info l = kn_session_link(&s);
    uint32_t errors = is_local ? 0 : udp.send_errors + udp.recv_errors;
    diag_count(DIAG_C_WAITS_FOR, l.waits_for);
    diag_count(DIAG_C_UNCONFIRMED, (int32_t)l.unconfirmed);
    diag_count(DIAG_C_DELAY_MS, l.delay_ms);
    diag_count(DIAG_C_SEND_EVERY, (int32_t)l.send_every);
    diag_count(DIAG_C_LEFT_OUT, (int32_t)(l.left_out - n.left_out));
    diag_count(DIAG_C_NET_ERRORS, (int32_t)(errors - n.net_errors));
    n.left_out = l.left_out, n.net_errors = errors;
}

// --- Local wireless ----------------------------------------------------------

static void rest(void) { // while something has to be waited for
    nanosleep(&(struct timespec){0, 10000000}, NULL);
    now += 10;
}

#if LOCAL
#define SCAN_AGAIN_MS 3000
#define GOODBYE_MS 100 // at most. The host also sees that a console is no longer in its network

static struct {
    enum { L_OFF, L_SCANNING, L_OPENING, L_OPEN, L_CLOSING } at;
    bool hosting;
    uint32_t since; // of an error while looking, or of the goodbye
    uint32_t nonce;
    uint64_t seed;
    UdsInfo info; // what the others see, or while looking what fits
    kn_transport net;
    kn_host host;
    uint8_t *save;    // of the host
    kn_client client; // has left, its goodbye is on the way
    char notice[160];
} local;

// The host's own packets need no wireless: they go straight into its server's part, and what that passes on because
// of an input leaves at once, before the frame is simulated.
static void own_send(void *self, const uint8_t *data, size_t len) {
    (void)self;
    kn_host_recv(&local.host, UDS_HOST_NODE, data, len, now);
    if (len > 5 && data[5] == KN_INPUT) uds_relay_flush();
}

static void host_turn(void) {
    uint8_t buf[KN_MAX_DATAGRAM + 1];
    uint64_t from;
    size_t len;
    UdsEvent e;
    uds_relay_flush(); // left over if no nif_advance() came after the last turn
    while (uds_link_event(&e))
        if (e.kind == UDS_NODE_LOST) kn_host_lost(&local.host, e.node, now);
    for (int i = 0; i < DATAGRAMS_MAX && (len = uds_relay_recv(&from, buf, sizeof buf)) > 0; i++) kn_host_recv(&local.host, from, buf, len, now);
    // Without its own player the game does not go on for the others.
    if (n.state == NIF_ERROR) kn_host_close(&local.host, now);
    kn_host_update(&local.host, now);
    local.info.players = (uint8_t)bits(kn_host_present(&local.host));
    local.info.started = local.host.state != KN_LOBBY_WAITING;
    uds_link_info(&local.info);
    uds_link_block(local.info.started);
    // While playing, nif_advance() follows at once: what is collected leaves in the same frame as the host's input,
    // or after it if there was none.
    if (n.state != NIF_PLAYING) uds_relay_flush();
}

static void local_poll(void) { // before the session's own packets are read
    if (local.at == L_OFF && uds_link_state() == UDS_OFF) return;
    uds_link_poll();
    UdsState link = uds_link_state();
    if (local.at == L_SCANNING && link == UDS_ERROR) {
        if (!local.since) {
            snprintf(local.notice, sizeof local.notice, "%s", uds_link_error());
            n.notice = local.notice;
            local.since = now | 1;
        } else if (now - local.since >= SCAN_AGAIN_MS) {
            local.since = 0;
            uds_link_scan();
        }
    }
    if (local.at == L_OPENING && link == (local.hosting ? UDS_HOSTING : UDS_JOINED)) {
        const kn_host_config hc = {.send = uds_relay_send, .save_buf = local.save, .seed = local.seed, .own_addr = UDS_HOST_NODE};
        if (local.hosting) kn_host_init(&local.host, &hc);
        local.at = L_OPEN;
        kn_client_join(&s.client, local.nonce, now);
    }
    if (local.hosting && (local.at == L_OPEN || local.at == L_CLOSING)) host_turn();
    if (local.at == L_CLOSING) {
        kn_client_update(&local.client, now);
        bool said = local.hosting ? kn_host_flushed(&local.host) : kn_client_flushed(&local.client);
        if (said || link == UDS_ERROR || now - local.since >= GOODBYE_MS) {
            uds_link_stop();
            free(local.save);
            local.save = NULL;
            local.at = L_OFF;
        }
    }
}

static void local_check(void) { // after them: what arrived last may say more than the end of the network
    if ((local.at != L_OPEN && local.at != L_OPENING) || n.state == NIF_ERROR || uds_link_state() != UDS_ERROR) return;
    snprintf(n.error_text, sizeof n.error_text, "%s", uds_link_error());
    fail(n.error_text);
    diag_event(DIAG_E_NOTE, local.at, local.hosting, "local wireless ended: 3 = while playing, host");
}

static bool local_closing(void) {
    return local.at == L_CLOSING || (local.at == L_OFF && uds_link_state() != UDS_OFF);
}

static void local_leave(void) {
    if (local.at == L_OPENING) { // nobody has heard of this console yet
        uds_link_stop();
        free(local.save);
        local.save = NULL;
        local.at = L_OFF;
    } else if (local.at == L_OPEN) {
        if (local.hosting) kn_host_close(&local.host, now);
        else kn_client_leave(&s.client, KN_BYE_LEFT, now);
        uds_relay_flush();
        local.client = s.client;
        local.since = now;
        local.at = L_CLOSING;
    }
}

static void local_wait(void) { // until the wireless hardware is free, or the end of the thread takes far too long
    while (local.at == L_CLOSING) {
        rest();
        local_poll();
    }
    if (local.at == L_SCANNING) nif_scan_stop();
    if (local.at == L_OFF && uds_link_state() != UDS_OFF) uds_link_stop_within(3000);
}

static void describe(UdsInfo *i, const char *tag, const uint8_t *rom, const uint8_t *build) {
    *i = (UdsInfo){.proto = KN_VERSION, .players = 1};
    snprintf(i->tag, sizeof i->tag, "%s", tag);
    memcpy(i->rom, rom, sizeof i->rom);
    memcpy(i->build, build, sizeof i->build);
}

static bool local_open(const NifConnect *c, uint32_t nonce, uint64_t seed) {
    local.hosting = c->way == NIF_LOCAL_HOST;
    local.nonce = nonce;
    local.seed = seed;
    describe(&local.info, c->tag, c->rom_sha1, c->build_id);
    local.net = local.hosting ? uds_host() : uds_client();
    if (local.hosting && !(local.save = malloc(KN_SAVE_MAX))) {
        fail("Not enough memory. Restart the console.");
        return false;
    }
    local.at = L_OPENING;
    if (!(local.hosting ? uds_link_host(&local.info) : uds_link_join(c->near_id))) {
        local_check();
        return false;
    }
    return true;
}

static bool local_there(void) { return local.at == L_OPEN; }
static size_t local_recv(uint8_t *buf, size_t cap) { return local.net.recv(local.net.self, buf, cap); }
static void local_send(void *self, const uint8_t *data, size_t len) {
    if (local.hosting) own_send(self, data, len);
    else local.net.send(local.net.self, data, len);
}

const char *nif_local_missing(void) { return NULL; }

const char *nif_scan_start(const uint8_t rom_sha1[20], const uint8_t build_id[16]) {
    if (local.at == L_SCANNING) return NULL;
    while (local.at == L_CLOSING) { // the last goodbye. What comes after it need not end first
        rest();
        local_poll();
    }
    if (local.at != L_OFF) return "Leave the game first.";
    describe(&local.info, "", rom_sha1, build_id);
    local.since = 0;
    if (!uds_link_scan()) {
        snprintf(local.notice, sizeof local.notice, "%s", uds_link_error());
        uds_link_stop();
        return local.notice;
    }
    local.at = L_SCANNING;
    return NULL;
}

void nif_scan_stop(void) {
    if (local.at != L_SCANNING) return;
    uds_link_stop();
    local.at = L_OFF;
}

int nif_scan_list(NifNear out[NIF_NEAR_MAX]) {
    UdsGame game[NIF_NEAR_MAX];
    if (local.at != L_SCANNING) return 0;
    int count = uds_link_games(game, NIF_NEAR_MAX);
    for (int i = 0; i < count; i++) {
        const UdsInfo *g = &game[i].info;
        out[i] = (NifNear){.id = game[i].id, .players = g->players};
        snprintf(out[i].tag, sizeof out[i].tag, "%s", g->tag);
        out[i].fit = memcmp(g->rom, local.info.rom, sizeof g->rom)                                              ? NIF_NEAR_ROM
                     : g->proto != KN_VERSION || memcmp(g->build, local.info.build, sizeof g->build) ? NIF_NEAR_BUILD
                     : g->started                                                                    ? NIF_NEAR_STARTED
                     : g->players >= APP_PLAYERS                                                     ? NIF_NEAR_FULL
                                                                                                     : NIF_NEAR_FITS;
    }
    return count;
}
static bool hosting(void) { return is_local && local.hosting; }

#else
static void local_poll(void) {}
static void local_check(void) {}
static bool local_closing(void) { return false; }
static void local_leave(void) {}
static void local_wait(void) {}
static bool local_there(void) { return false; }
static size_t local_recv(uint8_t *buf, size_t cap) { return (void)buf, (void)cap, 0; }
static void local_send(void *self, const uint8_t *data, size_t len) { (void)self, (void)data, (void)len; }
static void uds_relay_flush(void) {}
static bool local_open(const NifConnect *c, uint32_t nonce, uint64_t seed) {
    (void)c, (void)nonce, (void)seed;
    fail(nif_local_missing());
    return false;
}
const char *nif_local_missing(void) { return "No local play in this version."; }
const char *nif_scan_start(const uint8_t rom_sha1[20], const uint8_t build_id[16]) {
    (void)rom_sha1, (void)build_id;
    return nif_local_missing();
}
void nif_scan_stop(void) {}
int nif_scan_list(NifNear out[NIF_NEAR_MAX]) { return (void)out, 0; }
static bool hosting(void) { return false; }
#endif

// --- Session ----------------------------------------------------------------

// Different for every attempt. It only pairs answers with questions.
static uint32_t nonce(const NifConnect *c, uint64_t now_ms) {
    struct {
        struct timespec wall, up;
        uint64_t now;
        NifConnect c;
        uint32_t attempt;
    } in;
    uint8_t out[20];
    uint32_t v;
    Sha1 h;
    memset(&in, 0, sizeof in);
    clock_gettime(CLOCK_REALTIME, &in.wall);
    clock_gettime(CLOCK_MONOTONIC, &in.up);
    in.now = now_ms;
    in.c = *c;
    in.attempt = ++attempts;
    sha1_init(&h);
    sha1_update(&h, &in, sizeof in);
    sha1_final(&h, out);
    memcpy(&v, out, sizeof v);
    return v;
}

static void send_goodbyes(void) {
    uint8_t buf[KN_MAX_DATAGRAM + 1];
    size_t len;
    for (int g = 0; g < LEAVING_MAX; g++) {
        if (!leaving[g].busy) continue;
        for (int i = 0; i < DATAGRAMS_MAX && (len = kn_udp_recv(&leaving[g].udp, buf, sizeof buf)) > 0; i++)
            kn_client_recv(&leaving[g].client, buf, len, now);
        kn_client_update(&leaving[g].client, now);
        if (!kn_client_flushed(&leaving[g].client)) continue;
        kn_udp_close(&leaving[g].udp);
        leaving[g].busy = false;
    }
}

static void wait_for_goodbyes(int at_most) { // until no more than this many are left
    for (;;) {
        int busy = 0;
        for (int g = 0; g < LEAVING_MAX; g++) busy += leaving[g].busy;
        if (busy <= at_most) return;
        rest();
        send_goodbyes();
    }
}

bool nif_closing(void) {
    for (int g = 0; g < LEAVING_MAX; g++)
        if (leaving[g].busy) return true;
    return local_closing();
}

static void leave(void) {
    local_leave();
    if (udp.fd >= 0) {
        kn_client_leave(&s.client, KN_BYE_LEFT, now);
        if (kn_client_flushed(&s.client)) {
            kn_udp_close(&udp);
        } else {
            int g = 0;
            wait_for_goodbyes(LEAVING_MAX - 1);
            while (leaving[g].busy) g++;
            leaving[g].busy = true;
            leaving[g].client = s.client;
            leaving[g].udp = udp;
            leaving[g].client.cfg.send_user = &leaving[g].udp;
            udp.fd = udp.old = -1;
        }
    }
    free(n.save);
    free(n.ring);
    memset(&n, 0, sizeof n);
}

// Sending counts as network time in the log, wherever it happens. Two functions and no look at is_local: a local game may
// still be saying goodbye when the next connection is one through a server.
static void timed_udp_send(void *self, const uint8_t *data, size_t len) {
    diag_timer_start(DIAG_T_NET);
    kn_udp_send(self, data, len);
    diag_timer_stop(DIAG_T_NET);
}

static void timed_local_send(void *self, const uint8_t *data, size_t len) {
    diag_timer_start(DIAG_T_NET);
    local_send(self, data, len);
    diag_timer_stop(DIAG_T_NET);
}

bool nif_connect(const NifConnect *c, uint64_t now_ms) {
    leave();
    now = (uint32_t)now_ms;
    is_local = c->way != NIF_INTERNET;
    if (is_local) wait_for_goodbyes(0); // the one hardware cannot do both
    local_wait();
    n.host = -1;
    n.colour = NIF_OWN_COLOUR;
    n.save = malloc(KN_SAVE_MAX + KATAM_SAVE_SIZE);
    if (!n.save) {
        fail("Not enough memory. Restart the console.");
        return false;
    }
    kn_session_config sc = {.game = {cb_save, cb_load, cb_advance, cb_checksum, NULL}, .start = cb_start,
                            .max_rollback = c->max_rollback && c->max_rollback < MAX_ROLLBACK ? c->max_rollback : MAX_ROLLBACK, .trace = on_trace};
    sc.told_rollback = c->told_rollback < sc.max_rollback ? c->told_rollback : 0;
    kn_client_config cc = {.save_buf = n.save, .send = is_local ? timed_local_send : timed_udp_send, .send_user = is_local ? NULL : &udp};
    memcpy(cc.rom_sha1, c->rom_sha1, sizeof cc.rom_sha1);
    memcpy(cc.build_hash, c->build_id, sizeof cc.build_hash);
    snprintf(cc.tag, sizeof cc.tag, "%s", c->tag);
    if (kn_session_init(&s, &sc, &cc) != 0) {
        fail("This name isn't allowed.");
        return false;
    }
    if (is_local) {
        uint32_t id = nonce(c, now_ms), a = nonce(c, now_ms), b = nonce(c, now_ms);
        if (!local_open(c, id, (uint64_t)a << 32 | b)) return false;
        n.state = NIF_CONNECTING;
        return true;
    }
    char ip[16];
    snprintf(ip, sizeof ip, "%u.%u.%u.%u", c->ip[0], c->ip[1], c->ip[2], c->ip[3]);
    if (kn_udp_open(&udp, ip, c->port) != 0) {
        fail("Can't connect. Check your Wi-Fi.");
        return false;
    }
    n.state = NIF_CONNECTING;
    kn_client_join(&s.client, nonce(c, now_ms), now);
    return true;
}

// The goodbye takes 40 ms, or 640 ms if the server has not even answered yet.
// It goes out during nif_poll(). Before the network goes down there is no later
// poll, so a second call waits for it.
void nif_leave(void) {
    if (n.state == NIF_OFF) wait_for_goodbyes(0), local_wait();
    else leave();
}

static void hand_over_choices(void) { // only a change does something
    kn_client_set_treasures(&s.client, n.has_treasures ? n.treasures : NULL, now);
    kn_client_set_colour(&s.client, n.colour, now);
}

void nif_poll(uint64_t now_ms) {
    uint8_t buf[KN_MAX_DATAGRAM + 1]; // one more, so that an oversized packet shows
    size_t len;
    now = (uint32_t)now_ms;
    send_goodbyes();
    local_poll();
    if (n.state == NIF_ERROR && (udp.fd >= 0 || local_there()) && !kn_client_flushed(&s.client)) kn_client_update(&s.client, now);
    if (n.state == NIF_OFF || n.state == NIF_ERROR) return;
    bool started = n.started;
    // Nothing more after START: the log of the game begins when the caller has seen it.
    for (int i = 0; i < DATAGRAMS_MAX && n.started == started && (len = is_local ? local_recv(buf, sizeof buf) : kn_udp_recv(&udp, buf, sizeof buf)) > 0; i++)
        kn_session_recv(&s, buf, len, now);
    if (!is_local && kn_client_slot(&s.client) >= 0) {
        uint32_t silent = kn_client_silent_ms(&s.client, now); // nothing arrives here, or nothing of ours arrives there
        if (kn_udp_keep(&udp, silent, now))
            diag_event(DIAG_E_NOTE, (int32_t)udp.renewed, (int32_t)silent, "no connection, new socket: how many so far, ms without a sign");
    }
    check_save();
    if (n.state == NIF_ERROR) return;
    hand_over_choices();
    kn_client_update(&s.client, now);
    update_state();
    local_check();
    count_packets();
}

// The console that hosts a local game has no way to go: what the client measures there is only waiting for the next frame.
static int ping_of(int slot) {
    if (hosting() && slot == kn_client_slot(&s.client)) return 0;
    return kn_client_ping_ms(&s.client, slot);
}

void nif_lobby(NifLobby *out) {
    const kn_client *c = &s.client;
    memset(out, 0, sizeof *out);
    out->local_slot = out->leader_slot = -1;
    for (int i = 0; i < APP_PLAYERS; i++) out->player[i].ping_ms = -1, out->player[i].colour = NIF_OWN_COLOUR;
    if (n.state != NIF_LOBBY && n.state != NIF_STARTING && n.state != NIF_PLAYING) return;
    uint8_t present = n.started ? n.start.player_mask : kn_client_present(c);
    out->local_slot = kn_client_slot(c);
    if (n.started) out->leader_slot = n.uploaded ? out->local_slot : n.host != out->local_slot ? n.host : -1;
    else out->leader_slot = kn_client_leader(c);
    out->can_start = kn_client_can_start(c);
    const uint8_t *treasures = kn_client_treasures(c);
    out->has_treasures = treasures;
    if (treasures) memcpy(out->treasures, treasures, sizeof out->treasures);
    for (int i = 0; i < APP_PLAYERS; i++) {
        out->player[i].colour = kn_client_colour(c, i);
        out->player[i].colour_picks = kn_client_colour_picks(c, i);
    }
    for (int i = 0; i < APP_PLAYERS; i++) {
        out->player[i].present = present >> i & 1;
        if (out->player[i].present) memcpy(out->player[i].tag, n.tag[i], sizeof n.tag[i]);
    }
    for (int i = 0; i < APP_PLAYERS; i++)
        if (out->player[i].present) {
            int why = kn_client_gone(c, i);
            out->player[i].ping_ms = ping_of(i);
            if (n.started && n.cpu_mask >> i & 1) out->player[i].gone = why == KN_GONE_LEFT || why == KN_GONE_APP_CLOSED ? NIF_LEFT : NIF_LOST;
        }
    if (n.state == NIF_STARTING) {
        unsigned done, total;
        kn_client_save_progress(c, &done, &total);
        out->start_percent = total ? (int)(done * 100 / total) : 0;
    }
}

static bool may_choose(void) { return n.state == NIF_CONNECTING || n.state == NIF_LOBBY || n.state == NIF_STARTING; }

void nif_set_treasures(const uint8_t *treasures) {
    if (!may_choose()) return;
    n.has_treasures = treasures;
    if (treasures) memcpy(n.treasures, treasures, sizeof n.treasures);
    hand_over_choices();
}

void nif_set_colour(uint8_t colour) {
    if (!may_choose()) return;
    n.colour = colour;
    hand_over_choices();
}

bool nif_request_start(const uint8_t *save, size_t len) {
    if (n.state != NIF_LOBBY || !save_is_ready(save, len, n.save + KN_SAVE_MAX) || kn_client_start(&s.client, save, (uint32_t)len, now) != 0) return false;
    n.uploaded = true;
    update_state();
    return true;
}

bool nif_start_info(NifStart *out) {
    if (n.state != NIF_PLAYING) return false;
    *out = n.start;
    return true;
}


// --- Play -------------------------------------------------------------------

static bool make_ring(void) {
    size_t slots = (size_t)kn_rb_slots_needed(&s.rb.cfg);
    n.stride = (n.game->state_size() + LINE - 1) / LINE * LINE;
    n.ring = aligned_alloc(LINE, slots * n.stride);
    if (!n.ring) return false;
    memset(n.ring, 0, slots * n.stride);
    diag_event(DIAG_E_NOTE, (int32_t)slots, (int32_t)(slots * n.stride / 1024), "snapshots for rollback: how many, KB in all");
    return true;
}

bool nif_advance(uint16_t local_keys, uint32_t flags, const NifGame *game) {
    if (n.state != NIF_PLAYING) return false;
    n.game = game;
    n.flags = flags;
    if (!n.ring) {
        if (!make_ring()) {
            kn_client_leave(&s.client, KN_BYE_ERROR, now);
            fail("Not enough memory. Restart the console.");
            return false;
        }
        uint32_t parts[HASH_PARTS];
        uint64_t hash = hash_state(parts);
        log_hash(0, hash, parts);
    }
    n.redrawn = false;
    bool ran = kn_session_frame(&s, now, &local_keys) == KN_FRAME_ADVANCED;
    if (hosting()) {
        diag_timer_start(DIAG_T_NET);
        uds_relay_flush();
        diag_timer_stop(DIAG_T_NET);
    }
    update_state();
    count_packets();
    return ran;
}

int nif_replay_due(void) { return n.state == NIF_PLAYING ? (int)kn_rb_pending(&s.rb) : 0; }
bool nif_must_wait(void) { return n.state == NIF_PLAYING && kn_rb_must_wait(&s.rb); }

void nif_stats(NifStats *out) {
    memset(out, 0, sizeof *out);
    out->ping_ms = out->waits_for = -1;
    if (!n.started) return;
    const kn_rb_stats *r = &s.rb.stats;
    int rtt = ping_of(kn_client_slot(&s.client));
    *out = (NifStats){.frame = kn_rb_frame(&s.rb), .confirmed = kn_rb_confirmed_frame(&s.rb),
                      .rollback_last = (int)kn_rb_last_depth(&s.rb), .rollback_max = (int)r->max_depth,
                      .rollbacks = r->rollbacks, .replayed = r->replayed_frames, .stalls = r->stalls, .desyncs = n.desyncs,
                      .ping_ms = rtt, .speed_ppm = -kn_rb_pace_ppm(&s.rb), .redrawn = n.redrawn, .cpu_mask = n.cpu_mask,
                      .waits_for = kn_session_link(&s).waits_for, .silent_ms = (int)kn_client_silent_ms(&s.client, now)};
}

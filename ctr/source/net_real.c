// Multiplayer: net_if.h on top of the client, rollback and sockets in ../../net.
#include "../../net/session.h"
#include "../../net/udp.h"
#include "diag.h"
#include "diag_net_trace.h"
#include "net_if.h"
#include "savegames.h"
#include "sha1.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_ROLLBACK NIF_ROLLBACK_MAX
#define DATAGRAMS_MAX 64 // per poll, so that a flood cannot hold up the frame
#define LINE 32          // snapshots start on a cache line
#define LEAVING_MAX 4
#define HASH_PARTS 12

// The real game can also say which part of the state a hash belongs to.
extern uint64_t KatamStateHash(uint32_t *regions) __attribute__((weak));

_Static_assert(NIF_TAG_MAX == KN_TAG_MAX && APP_PLAYERS == KN_SLOTS, "same limits on both sides");
_Static_assert(MAX_ROLLBACK <= KN_RB_MAX_ROLLBACK, "within what the session can do");

static kn_session s;
static kn_udp udp = {.fd = -1};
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
    bool uploaded;   // it is ours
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
    uint32_t lost;
    bool bad_noted;
} n;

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
    n.save_bad = !savegames_ready(save, len, n.save + KN_SAVE_MAX);
    if (n.save_bad) return -1;
    n.start = (NifStart){seed, mask, slot, save, len};
    n.started = true;
    return 0;
}

static void on_desync(void) {
    const kn_desync_msg *d = &s.client.desync_info;
    int32_t differ = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        if ((d->present_mask >> i & 1) && d->hash[i] != d->hash[n.start.local_slot]) differ |= 1 << i;
    n.desyncs++;
    n.notice = "The consoles no longer agree on the game. Leave it, and start a new one.";
    diag_event(DIAG_E_NOTE, (int32_t)d->frame, differ, "desync: last frame, slots that differ from this console");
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
        return "The server uses a different version of the network protocol. Update this app or the server.";
    case KN_REFUSE_ROM: return "Your ROM is not the same version as the other players' ROM.";
    case KN_REFUSE_BUILD: return "Your copy of this app is not the same build as the other players' copy.";
    case KN_REFUSE_FULL: return "The session is full. It holds 4 players.";
    case KN_REFUSE_STARTED: return "The game has already started. Wait for it to end and try again.";
    case KN_REFUSE_TAG: return "The server did not accept your nametag. Change it in Settings.";
    default:
        snprintf(n.error_text, sizeof n.error_text, "The server refused the connection%s%s", s.client.refuse_text[0] ? ": " : ".",
                 s.client.refuse_text);
        return n.error_text;
    }
}

static int bits(unsigned m) { return __builtin_popcount(m); }

static const char bad_save[] = "The save for this game is damaged, so you left. Player 1 has to choose another game.";

// A received save, before the server hears that it is here: until then nobody starts. All consoles check the same
// bytes in the same way, so none of the others starts with it either.
static void check_save(void) {
    kn_client *c = &s.client;
    if (c->state != KN_DOWNLOADING || !c->save_ready) n.save_seen = false;
    else if (!n.save_seen) {
        n.save_seen = true;
        if (savegames_ready(n.save, c->save_len, n.save + KN_SAVE_MAX)) return;
        diag_event(DIAG_E_NOTE, (int32_t)c->save_crc, (int32_t)c->save_len, "save refused: checksum, bytes");
        kn_client_leave(c, KN_BYE_ERROR, now);
        fail(bad_save);
    }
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
    case KN_LOBBY_JOINED:
        if (n.state == NIF_STARTING) {
            n.notice = bits(c->lobby.present_mask) < 2
                           ? "The start was cancelled because the other players left."
                       : n.uploaded && kn_client_leader(c) != kn_client_slot(c)
                           ? "Another player joined and is now the one who can start the game."
                           : "The start was cancelled because a player left or the save did not arrive intact. Try again.";
            n.uploaded = false;
        }
        n.state = NIF_LOBBY;
        break;
    case KN_REQUESTING:
    case KN_UPLOADING:
    case KN_DOWNLOADING:
        // Another player's start can overtake ours. Then it is their save after all.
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
        fail(c->slot == KN_SLOT_NONE ? "No answer from the server. Check the address, and that the server is running."
                                     : "The connection to the server was lost.");
        break;
    case KN_SERVER_ENDED:
        fail(c->server_bye_reason == KN_BYE_TIMED_OUT
                 ? "The server dropped the connection. Try joining again."
                 : "The server was closed.");
        break;
    case KN_FAILED: fail(n.save_bad ? bad_save : "This console could no longer follow the game, so it left. Start a new game."); break;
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
}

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
        nanosleep(&(struct timespec){0, 10000000}, NULL);
        now += 10;
        send_goodbyes();
    }
}

bool nif_closing(void) {
    for (int g = 0; g < LEAVING_MAX; g++)
        if (leaving[g].busy) return true;
    return false;
}

static void leave(void) {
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
            udp.fd = -1;
        }
    }
    free(n.save);
    free(n.ring);
    memset(&n, 0, sizeof n);
}

bool nif_connect(const NifConnect *c, uint64_t now_ms) {
    leave();
    now = (uint32_t)now_ms;
    n.host = -1;
    n.save = malloc(KN_SAVE_MAX + KATAM_SAVE_SIZE);
    if (!n.save) {
        fail("Not enough memory for online play.");
        return false;
    }
    kn_session_config sc = {.game = {cb_save, cb_load, cb_advance, cb_checksum, NULL}, .start = cb_start,
                            .max_rollback = MAX_ROLLBACK, .trace = on_trace};
    kn_client_config cc = {.save_buf = n.save, .send = kn_udp_send, .send_user = &udp};
    memcpy(cc.rom_sha1, c->rom_sha1, sizeof cc.rom_sha1);
    memcpy(cc.build_hash, c->build_id, sizeof cc.build_hash);
    snprintf(cc.tag, sizeof cc.tag, "%s", c->tag);
    if (kn_session_init(&s, &sc, &cc) != 0) {
        fail("The nametag is not valid. Change it in Settings.");
        return false;
    }
    char ip[16];
    snprintf(ip, sizeof ip, "%u.%u.%u.%u", c->ip[0], c->ip[1], c->ip[2], c->ip[3]);
    if (kn_udp_open(&udp, ip, c->port) != 0) {
        fail("The network could not be used. Check the wireless connection and the server address.");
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
    if (n.state == NIF_OFF) wait_for_goodbyes(0);
    else leave();
}

void nif_poll(uint64_t now_ms) {
    uint8_t buf[KN_MAX_DATAGRAM + 1]; // one more, so that an oversized packet shows
    size_t len;
    now = (uint32_t)now_ms;
    send_goodbyes();
    if (n.state == NIF_ERROR && udp.fd >= 0 && !kn_client_flushed(&s.client)) kn_client_update(&s.client, now);
    if (n.state == NIF_OFF || n.state == NIF_ERROR) return;
    bool started = n.started;
    // Nothing more after START: the log of the game begins when the caller has seen it.
    for (int i = 0; i < DATAGRAMS_MAX && n.started == started && (len = kn_udp_recv(&udp, buf, sizeof buf)) > 0; i++)
        kn_session_recv(&s, buf, len, now);
    check_save();
    if (n.state == NIF_ERROR) return;
    kn_client_update(&s.client, now);
    update_state();
    count_packets();
}

void nif_lobby(NifLobby *out) {
    const kn_client *c = &s.client;
    memset(out, 0, sizeof *out);
    out->local_slot = out->leader_slot = -1;
    for (int i = 0; i < APP_PLAYERS; i++) out->player[i].ping_ms = -1;
    if (n.state != NIF_LOBBY && n.state != NIF_STARTING && n.state != NIF_PLAYING) return;
    uint8_t present = n.started ? n.start.player_mask : kn_client_present(c);
    out->local_slot = kn_client_slot(c);
    if (n.started) out->leader_slot = n.uploaded ? out->local_slot : n.host != out->local_slot ? n.host : -1;
    else out->leader_slot = kn_client_leader(c);
    out->can_start = kn_client_can_start(c);
    for (int i = 0; i < APP_PLAYERS; i++) {
        out->player[i].present = present >> i & 1;
        if (out->player[i].present) memcpy(out->player[i].tag, n.tag[i], sizeof n.tag[i]);
    }
    if (out->local_slot >= 0) out->player[out->local_slot].ping_ms = kn_client_rtt_ms(c);
    if (n.state == NIF_STARTING) {
        unsigned done, total;
        kn_client_save_progress(c, &done, &total);
        out->start_percent = total ? (int)(done * 100 / total) : 0;
    }
}

bool nif_request_start(const uint8_t *save, size_t len) {
    if (n.state != NIF_LOBBY || !savegames_ready(save, len, n.save + KN_SAVE_MAX) || kn_client_start(&s.client, save, (uint32_t)len, now) != 0) return false;
    n.uploaded = true;
    update_state();
    return true;
}

bool nif_start_info(NifStart *out) {
    if (n.state != NIF_PLAYING) return false;
    *out = n.start;
    return true;
}

uint32_t nif_game_id(void) { return n.state == NIF_PLAYING ? s.client.game_id : 0; }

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
            fail("Not enough memory for online play.");
            return false;
        }
        uint32_t parts[HASH_PARTS];
        uint64_t hash = hash_state(parts);
        log_hash(0, hash, parts);
    }
    n.redrawn = false;
    bool ran = kn_session_frame(&s, now, &local_keys) == KN_FRAME_ADVANCED;
    update_state();
    count_packets();
    return ran;
}

void nif_stats(NifStats *out) {
    memset(out, 0, sizeof *out);
    out->ping_ms = -1;
    if (!n.started) return;
    const kn_rb_stats *r = &s.rb.stats;
    int rtt = kn_client_rtt_ms(&s.client);
    *out = (NifStats){.frame = kn_rb_frame(&s.rb), .confirmed = kn_rb_confirmed_frame(&s.rb),
                      .rollback_last = (int)kn_rb_last_depth(&s.rb), .rollback_max = (int)r->max_depth,
                      .rollbacks = r->rollbacks, .replayed = r->replayed_frames, .stalls = r->stalls, .desyncs = n.desyncs,
                      .ping_ms = rtt, .speed_ppm = -kn_rb_pace_ppm(&s.rb), .redrawn = n.redrawn, .cpu_mask = n.cpu_mask};
}

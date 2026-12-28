#include "host.h"

#include <string.h>

enum {
    LOBBY_MS = 250,
    CHOICE_MS = 100,            /* one player's choices make us send LOBBY no more often */
    PING_MS = 1000,
    RESEND_MS = 100,            /* START, DROP and DESYNC */
    DESYNC_COPIES = 10,
    BYE_COPIES = 3,
    BYE_MS = 20,
    BYE_AGAIN_MS = 500,         /* and again, if a removed client still sends after so long */
    CHUNK_EVERY_MS = 8,         /* per player, about 1 Mbit/s */
    CHUNK_RESEND_MS = 500,
    TIMEOUT_MS = 12000,
    LOBBY_TIMEOUT_MS = 5000,    /* for a silence that began in the lobby: it must not delay the start */
    STALL_MS = 25000            /* without progress, while the others wait for it: well above TIMEOUT_MS, so
                                 * that whoever was silent for so long still has time to catch up */
};

static int bit(const uint8_t *map, unsigned i) { return map[i / 8] >> (i % 8) & 1; }
static void set_bit(uint8_t *map, unsigned i) { map[i / 8] |= (uint8_t)(1u << (i % 8)); }

static uint64_t next_random(kn_host *h)     /* splitmix64 */
{
    uint64_t x = h->rng += 0x9E3779B97F4A7C15u;
    x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9u;
    x = (x ^ x >> 27) * 0x94D049BB133111EBu;
    return x ^ x >> 31;
}

static int present(const kn_host *h, int i) { return h->c[i].is == KN_HOST_PRESENT; }

uint8_t kn_host_present(const kn_host *h)
{
    uint8_t mask = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        if (present(h, i))
            mask |= (uint8_t)(1u << i);
    return mask;
}

static int count_present(const kn_host *h)
{
    int n = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        n += present(h, i);
    return n;
}

static int leader(const kn_host *h)
{
    for (int i = 0; i < KN_SLOTS; i++)
        if (present(h, i))
            return i;
    return -1;
}

/* ---- sending ---- */

static kn_msg new_msg(kn_type type)
{
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.type = (uint8_t)type;
    m.slot = KN_SLOT_NONE;
    return m;
}

static void send_msg(kn_host *h, uint64_t addr, uint64_t token, kn_msg *m)
{
    uint8_t buf[KN_MAX_DATAGRAM];
    m->token = token;
    size_t n = kn_encode(m, buf, sizeof buf);
    if (n)
        h->cfg.send(h->cfg.send_user, addr, buf, n);
}

static void send_to(kn_host *h, int i, kn_msg *m) { send_msg(h, h->c[i].addr, h->c[i].token, m); }

static void send_all(kn_host *h, kn_msg *m)
{
    for (int i = 0; i < KN_SLOTS; i++)
        if (present(h, i))
            send_to(h, i, m);
}

/* The player whose save the game is or will be about, -1 = gone. */
static int save_owner(const kn_host *h)
{
    if (h->state != KN_LOBBY_SENDING)
        return leader(h);
    return present(h, h->uploader) ? h->uploader : -1;
}

static void look_at_treasures(kn_host *h)
{
    int s = save_owner(h);
    if (h->state == KN_LOBBY_IN_GAME || s < 0)
        return;
    h->has_treasures = h->c[s].has_treasures;
    memcpy(h->treasures, h->c[s].treasures, sizeof h->treasures);
}

static uint8_t colour_of(const kn_host *h, int i)
{
    if (!present(h, i))
        return KN_COLOUR_OWN;
    if (h->state == KN_LOBBY_IN_GAME)
        return h->colours[i];
    return kn_has_paint(h->has_treasures ? h->treasures : NULL, h->c[i].colour) ? h->c[i].colour : KN_COLOUR_OWN;
}

static void send_lobby(kn_host *h, uint32_t now)
{
    look_at_treasures(h);
    kn_msg m = new_msg(KN_LOBBY);
    h->last_lobby = now;
    m.u.lobby.seq = ++h->seq;
    m.u.lobby.state = h->state;
    m.u.lobby.present_mask = kn_host_present(h);
    m.u.lobby.leader_slot = (uint8_t)(leader(h) < 0 ? 0 : leader(h));
    m.u.lobby.has_treasures = h->has_treasures;
    memcpy(m.u.lobby.treasures, h->treasures, sizeof h->treasures);
    for (int i = 0; i < KN_SLOTS; i++) {
        m.u.lobby.ping_ms[i] = KN_PING_UNKNOWN;
        m.u.lobby.colour[i] = colour_of(h, i);
        h->c[i].choice_waits = 0;
        if (!present(h, i))
            continue;
        m.u.lobby.colour_seq[i] = h->c[i].colour_seq;
        m.u.lobby.treasures_seq[i] = h->c[i].treasures_seq;
        if (h->cfg.own_addr && h->c[i].addr == h->cfg.own_addr)
            m.u.lobby.ping_ms[i] = 0;
        else if (h->c[i].have_rtt)
            m.u.lobby.ping_ms[i] = (uint16_t)h->c[i].rtt_ms;
        if (h->c[i].loaded)
            m.u.lobby.loaded_mask |= (uint8_t)(1u << i);
        m.u.lobby.tags[i] = h->c[i].tag;
    }
    if (h->desync_sent && !h->desync_left)      /* not before DESYNC itself, which says more */
        m.u.lobby.desync_frame = h->desync.frame ? h->desync.frame : 1;
    send_all(h, &m);
}

/* The latest choice always goes out, at once or, if this player's last one was only just sent,
 * a little later. */
static void tell_choice(kn_host *h, int s, uint32_t now)
{
    if (now - h->c[s].told_at < CHOICE_MS) {
        h->c[s].choice_waits = 1;
        return;
    }
    h->c[s].told_at = now;
    send_lobby(h, now);
}

static void on_colour(kn_host *h, int s, const kn_msg *m, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    if (h->state == KN_LOBBY_IN_GAME || (int16_t)(m->u.colour.seq - c->colour_seq) <= 0)
        return;
    c->colour_seq = m->u.colour.seq;
    c->colour = m->u.colour.colour;
    tell_choice(h, s, now);
}

static void on_treasures(kn_host *h, int s, const kn_msg *m, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    if (h->state == KN_LOBBY_IN_GAME || (int16_t)(m->u.treasures.seq - c->treasures_seq) <= 0)
        return;
    c->treasures_seq = m->u.treasures.seq;
    c->has_treasures = m->u.treasures.present;
    memset(c->treasures, 0, sizeof c->treasures);
    if (c->has_treasures)
        memcpy(c->treasures, m->u.treasures.data, sizeof c->treasures);
    if (s == save_owner(h))         /* nobody sees the others' */
        tell_choice(h, s, now);
}

/* The stamp is random, so nobody can answer a PING before it arrives. */
static void send_ping(kn_host *h, int i, uint32_t now)
{
    kn_host_client *c = &h->c[i];
    kn_msg m = new_msg(KN_PING);
    unsigned k = c->ping_next++ % KN_HOST_PINGS;
    m.u.ping.stamp = (uint32_t)next_random(h);
    c->pings[k].stamp = m.u.ping.stamp;
    c->pings[k].at = c->last_ping = now;
    c->pings[k].open = 1;
    send_to(h, i, &m);
}

/* Each stamp that was really sent counts once. */
static void on_pong(kn_host_client *c, uint32_t stamp, uint32_t now)
{
    for (int k = 0; k < KN_HOST_PINGS; k++) {
        if (!c->pings[k].open || c->pings[k].stamp != stamp)
            continue;
        uint32_t rtt = now - c->pings[k].at;
        c->pings[k].open = 0;
        if (rtt > TIMEOUT_MS)
            return;
        c->rtt_ms = c->have_rtt ? (c->rtt_ms * 3 + rtt + 2) / 4 : rtt;
        c->have_rtt = 1;
        return;
    }
}

static void send_start(kn_host *h, int i, uint32_t now)
{
    kn_msg m = new_msg(KN_START);
    m.u.start.game_id = h->game_id;
    m.u.start.seed = h->seed;
    m.u.start.player_mask = h->player_mask;
    m.u.start.save_crc32 = h->game_crc;
    memcpy(m.u.start.max_rollback, h->limits, sizeof h->limits);
    memcpy(m.u.start.colour, h->colours, sizeof h->colours);
    h->c[i].last_start = now;
    send_to(h, i, &m);
}

/* Tells everyone who has not acknowledged it that s is computer-controlled. */
static void send_drop(kn_host *h, int s, uint32_t now)
{
    kn_host_client *gone = &h->c[s];
    kn_msg m = new_msg(KN_DROP);
    uint32_t n = gone->next < KN_MAX_KEYS ? gone->next : KN_MAX_KEYS;
    m.u.drop.game_id = h->game_id;
    m.u.drop.cpu_frame = gone->next;
    m.u.drop.first_frame = gone->next - n;
    m.u.drop.slot = (uint8_t)s;
    m.u.drop.reason = gone->why;
    m.u.drop.count = (uint8_t)n;
    for (uint32_t i = 0; i < n; i++)
        m.u.drop.keys[i] = gone->keys[(m.u.drop.first_frame + i) % KN_HOST_HISTORY];
    gone->last_drop = now;
    for (int i = 0; i < KN_SLOTS; i++)
        if (gone->drop_waits >> i & 1)
            send_to(h, i, &m);
}

static void send_bye(kn_host *h, int k, uint32_t now)
{
    kn_msg m = new_msg(KN_BYE);
    m.u.bye.reason = h->byes[k].reason;
    h->byes[k].left--;
    h->byes[k].next = now + BYE_MS;
    send_msg(h, h->byes[k].addr, h->byes[k].token, &m);
}

/* Its slot may be free or taken again before the last copy goes out. */
static void say_bye(kn_host *h, uint64_t addr, uint64_t token, kn_server_bye reason, uint32_t now)
{
    int k = 0;
    for (int i = 1; i < KN_HOST_BYES; i++)
        if (h->byes[i].left < h->byes[k].left)
            k = i;
    h->byes[k].addr = addr;
    h->byes[k].token = token;
    h->byes[k].reason = (uint8_t)reason;
    h->byes[k].left = BYE_COPIES;
    send_bye(h, k, now);
}

/* A client goes on that is none: it missed every BYE, or this host was restarted. The
 * answer is never longer than the packet, and only the console with the token believes it. */
static void remind(kn_host *h, uint64_t addr, const kn_msg *m, uint32_t now)
{
    const kn_host_client *c = &h->c[m->slot];
    int known = m->type == KN_BYE ||        /* or the right token from the wrong node */
                (c->token == m->token && (present(h, m->slot) || c->is == KN_HOST_JOINING));
    for (int k = 0; k < KN_HOST_BYES && !known; k++)
        if (m->token && h->byes[k].token == m->token) {
            known = 1;
            if (h->byes[k].addr == addr && !h->byes[k].left &&
                now - (h->byes[k].next - BYE_MS) >= BYE_AGAIN_MS) {     /* since the last one */
                h->byes[k].left = 1;
                send_bye(h, k, now);
            }
        }
    if (!known) {
        kn_msg answer = new_msg(KN_BYE);
        answer.u.bye.reason = KN_BYE_UNKNOWN;
        send_msg(h, addr, m->token, &answer);
    }
}

/* ---- the save ---- */

static void clear_save(kn_host *h)
{
    h->save_len = h->save_crc = 0;
    h->chunks = h->missing = 0;
    h->save_ready = 0;
    memset(h->arrived, 0, sizeof h->arrived);
}

static void back_to_lobby(kn_host *h)
{
    h->state = KN_LOBBY_WAITING;
    clear_save(h);
    for (int i = 0; i < KN_SLOTS; i++) {
        h->c[i].loaded = 0;
        memset(h->c[i].held, 0, KN_BITMAP_SIZE);
        memset(h->c[i].ever, 0, KN_BITMAP_SIZE);
        memset(h->c[i].sent, 0, KN_BITMAP_SIZE);
    }
}

static void start_if_ready(kn_host *h, uint32_t now)
{
    if (!h->save_ready)
        return;
    for (int i = 0; i < KN_SLOTS; i++)
        if (present(h, i) && !h->c[i].loaded)
            return;
    uint32_t previous = h->game_id;
    while (h->game_id == 0 || h->game_id == previous)
        h->game_id = (uint32_t)next_random(h);
    h->seed = (uint32_t)next_random(h);
    h->game_crc = h->save_crc;
    h->player_mask = kn_host_present(h);
    look_at_treasures(h);
    for (int i = 0; i < KN_SLOTS; i++)
        h->colours[i] = colour_of(h, i);
    h->state = KN_LOBBY_IN_GAME;
    clear_save(h);
    for (int i = 0; i < KN_SLOTS; i++) {
        h->limits[i] = present(h, i) ? h->c[i].max_rollback : 0;
        if (present(h, i))
            h->c[i].progress_at = now;
    }
    for (int i = 0; i < KN_SLOTS; i++)
        if (present(h, i))
            send_start(h, i, now);
}

static void on_start_req(kn_host *h, int s, const kn_msg *m, uint32_t now)
{
    if (h->state != KN_LOBBY_WAITING || s != leader(h) || count_present(h) < 2)
        return;
    h->state = KN_LOBBY_SENDING;
    h->lobby_left = now;
    h->uploader = (uint8_t)s;
    h->save_len = m->u.start_req.save_len;
    h->save_crc = m->u.start_req.save_crc32;
    h->chunks = h->missing = kn_chunk_count(h->save_len);
    h->c[s].progress_at = now;
    send_lobby(h, now);
}

static void on_chunk(kn_host *h, int s, const kn_msg *m, uint32_t now)
{
    if (h->state != KN_LOBBY_SENDING || s != h->uploader ||
        m->u.chunk.save_crc32 != h->save_crc || m->u.chunk.save_len != h->save_len)
        return;
    unsigned i = m->u.chunk.index;
    if (!bit(h->arrived, i)) {
        memcpy(h->cfg.save_buf + (size_t)i * KN_CHUNK_SIZE, m->u.chunk.data, m->u.chunk.data_len);
        set_bit(h->arrived, i);
        h->missing--;
        h->c[s].progress_at = now;
    }
    if (h->missing == 0 && !h->save_ready) {
        if (kn_crc32(h->cfg.save_buf, h->save_len) != h->save_crc) {
            back_to_lobby(h);
            send_lobby(h, now);
            return;
        }
        h->save_ready = 1;
        h->c[s].loaded = 1;
        for (int k = 0; k < KN_SLOTS; k++)
            h->c[k].progress_at = now;
        send_lobby(h, now);
    }
    kn_msg a = new_msg(KN_SAVE_ACK);
    a.u.save_ack.save_crc32 = h->save_crc;
    memcpy(a.u.save_ack.bitmap, h->arrived, KN_BITMAP_SIZE);
    send_to(h, s, &a);
}

static void on_save_ack(kn_host *h, int s, const kn_msg *m, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    if (h->state != KN_LOBBY_SENDING || !h->save_ready || c->loaded || m->u.save_ack.save_crc32 != h->save_crc)
        return;
    int any = 0, all = 1;
    for (unsigned i = 0; i < h->chunks; i++) {
        if (bit(m->u.save_ack.bitmap, i)) {
            any = 1;
            set_bit(c->held, i);        /* an older ack may arrive late: take nothing back */
            if (!bit(c->ever, i)) {
                set_bit(c->ever, i);
                c->progress_at = now;
            }
        }
        all &= bit(c->held, i);
    }
    if (!any) {                         /* its copy was damaged and it threw everything away */
        memset(c->held, 0, sizeof c->held);
        memset(c->sent, 0, sizeof c->sent);
        return;
    }
    if (all) {
        c->loaded = 1;
        start_if_ready(h, now);
        send_lobby(h, now);
    }
}

/* One chunk: a new one, else the one unanswered longest. */
static void send_chunk(kn_host *h, int s, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    unsigned best = h->chunks;
    uint32_t oldest = CHUNK_RESEND_MS - 1;
    for (unsigned i = 0; i < h->chunks; i++) {
        if (bit(c->held, i))
            continue;
        if (!bit(c->sent, i)) {
            best = i;
            break;
        }
        if (now - c->sent_at[i] > oldest) {
            best = i;
            oldest = now - c->sent_at[i];
        }
    }
    if (best == h->chunks)
        return;
    set_bit(c->sent, best);
    c->sent_at[best] = c->last_chunk = now;
    kn_msg m = new_msg(KN_SAVE_CHUNK);
    m.u.chunk.save_crc32 = h->save_crc;
    m.u.chunk.save_len = h->save_len;
    m.u.chunk.index = (uint16_t)best;
    m.u.chunk.count = (uint16_t)h->chunks;
    m.u.chunk.data_len = (uint16_t)kn_chunk_len(h->save_len, best);
    m.u.chunk.data = h->cfg.save_buf + (size_t)best * KN_CHUNK_SIZE;
    send_to(h, s, &m);
}

/* ---- playing ---- */

static void on_input(kn_host *h, int s, const kn_msg *m, const uint8_t *data, size_t len, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    const kn_input_msg *in = &m->u.input;
    if (h->state != KN_LOBBY_IN_GAME || in->game_id != h->game_id)
        return;
    uint32_t end = in->first_frame + in->count;
    if (in->first_frame > c->next || (c->next > KN_HOST_HISTORY && in->first_frame < c->next - KN_HOST_HISTORY)) {
        h->stats.gaps++;
        return;
    }
    /* A DROP repeats only the last 64 inputs. Whoever leaves must not be so far
     * ahead that the others miss older ones. */
    uint32_t slowest = UINT32_MAX;
    for (int i = 0; i < KN_SLOTS; i++)
        if (i != s && present(h, i) && h->c[i].next < slowest)
            slowest = h->c[i].next;
    if (slowest != UINT32_MAX && end > slowest && end - slowest > KN_HOST_MAX_AHEAD) {
        h->stats.overruns++;
        return;
    }
    for (uint32_t f = in->first_frame; f < end && f < c->next; f++)     /* the first value is final */
        if (c->keys[f % KN_HOST_HISTORY] != in->keys[f - in->first_frame]) {
            h->stats.contradictions++;
            return;
        }

    uint8_t copy[KN_MAX_DATAGRAM];      /* the same packet with another token */
    memcpy(copy, data, len);
    copy[7] = 0;
    for (int i = 0; i < KN_SLOTS; i++) {
        if (i == s || !present(h, i))
            continue;
        for (int b = 0; b < 8; b++)
            copy[8 + b] = (uint8_t)(h->c[i].token >> (8 * b));
        h->cfg.send(h->cfg.send_user, h->c[i].addr, copy, len);
    }

    c->started = 1;
    if (end > c->next) {
        for (uint32_t f = c->next; f < end; f++)
            c->keys[f % KN_HOST_HISTORY] = in->keys[f - in->first_frame];
        c->next = end;
        c->progress_at = now;
    }
}

/* Entry k holds what the players present report for one frame. */
static void compare_checks(kn_host *h, int k, uint32_t now)
{
    uint8_t live = kn_host_present(h), mask = h->checks[k].mask;
    if (!mask || h->desync_sent || !(live & (live - 1)) || (mask & live) != live)
        return;
    int same = 1, first = leader(h);
    uint64_t hash[KN_SLOTS] = { 0 };
    for (int i = 0; i < KN_SLOTS; i++)
        if (live >> i & 1) {
            hash[i] = h->checks[k].hash[i];
            same &= hash[i] == h->checks[k].hash[first];
        }
    h->checks[k].mask = 0;
    h->stats.checks_compared++;
    if (same)
        return;
    h->stats.desyncs++;
    h->desync_sent = 1;
    h->desync.game_id = h->game_id;
    h->desync.frame = h->checks[k].frame;
    h->desync.present_mask = live;
    memcpy(h->desync.hash, hash, sizeof hash);
    h->desync_left = DESYNC_COPIES;
    h->next_desync = now;
}

static void repeat_desync(kn_host *h, uint32_t now)
{
    if (!h->desync_left || (int32_t)(now - h->next_desync) < 0)
        return;
    kn_msg m = new_msg(KN_DESYNC);
    m.u.desync = h->desync;
    h->desync_left--;
    h->next_desync += RESEND_MS;
    send_all(h, &m);
}

static void on_checksum(kn_host *h, int s, const kn_msg *m, uint32_t now)
{
    uint32_t frame = m->u.checksum.frame;
    if (h->state != KN_LOBBY_IN_GAME || m->u.checksum.game_id != h->game_id || h->desync_sent ||
        (frame > h->c[s].next && frame - h->c[s].next > KN_MAX_KEYS))
        return;
    int at = -1, spare = -1, oldest = 0;
    for (int k = 0; k < KN_HOST_CHECKS; k++) {
        if (!h->checks[k].mask)
            spare = k;
        else if (h->checks[k].frame == frame)
            at = k;
        else if (h->checks[k].frame < h->checks[oldest].frame)
            oldest = k;
    }
    if (at < 0) {
        at = spare < 0 ? oldest : spare;
        h->checks[at].frame = frame;
        h->checks[at].mask = 0;
    }
    if (h->checks[at].mask >> s & 1)
        return;
    h->checks[at].mask |= (uint8_t)(1u << s);
    h->checks[at].hash[s] = m->u.checksum.hash;
    compare_checks(h, at, now);
    repeat_desync(h, now);
}

/* ---- joining and leaving ---- */

static void reset(kn_host *h)
{
    back_to_lobby(h);
    for (int i = 0; i < KN_SLOTS; i++)
        if (h->c[i].is == KN_HOST_GONE)
            h->c[i].is = KN_HOST_FREE;
    memset(h->checks, 0, sizeof h->checks);
    h->desync_sent = h->desync_left = 0;
}

static void remove_client(kn_host *h, int s, kn_gone_reason why, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    c->is = KN_HOST_FREE;
    if (count_present(h) == 0) {
        reset(h);
        return;
    }
    if (h->state == KN_LOBBY_SENDING) {
        if (count_present(h) < 2 || (s == h->uploader && !h->save_ready))
            back_to_lobby(h);
        else
            start_if_ready(h, now);
    } else if (h->state == KN_LOBBY_IN_GAME) {
        c->is = KN_HOST_GONE;
        c->why = (uint8_t)why;
        for (int i = 0; i < KN_SLOTS; i++)
            h->c[i].drop_waits &= (uint8_t)~(1u << s);
        c->drop_waits = kn_host_present(h);
        send_drop(h, s, now);
        for (int k = 0; k < KN_HOST_CHECKS; k++)
            compare_checks(h, k, now);
        repeat_desync(h, now);
    }
    send_lobby(h, now);
}

static void welcome(kn_host *h, int i)
{
    kn_msg m = new_msg(KN_WELCOME);
    m.u.welcome.nonce = h->c[i].nonce;
    m.u.welcome.slot = (uint8_t)i;
    m.u.welcome.max_players = KN_SLOTS;
    send_to(h, i, &m);
}

static void refuse(kn_host *h, uint64_t addr, uint32_t nonce, kn_refuse_reason reason)
{
    static const char *const text[] = {
        "", "This game has a different version than the host's", "Different ROM than the other players",
        "Different version than the other players", "The game is full",
        "The game has already started", "That name isn't allowed",
    };
    kn_msg m = new_msg(KN_REFUSE);
    m.u.refuse.nonce = nonce;
    m.u.refuse.reason = (uint8_t)reason;
    m.u.refuse.text_len = (uint8_t)strlen(text[reason]);
    memcpy(m.u.refuse.text, text[reason], m.u.refuse.text_len);
    send_msg(h, addr, 0, &m);
}

static void on_hello(kn_host *h, uint64_t addr, const kn_msg *m, kn_err err, uint32_t now)
{
    uint32_t nonce = m->u.hello.nonce;
    int slot = -1, first = leader(h);
    if (m->version != KN_VERSION) {
        refuse(h, addr, nonce, KN_REFUSE_VERSION);
        return;
    }
    int bad_tag = !kn_tag_valid(m->u.hello.tag.text, m->u.hello.tag.len);
    if (m->slot != KN_SLOT_NONE || m->token != 0 || (err != KN_OK && !bad_tag))
        return;
    for (int i = 0; i < KN_SLOTS; i++) {
        kn_host_client *c = &h->c[i];
        if ((c->is == KN_HOST_PRESENT || c->is == KN_HOST_JOINING) && c->addr == addr && c->nonce == nonce) {
            welcome(h, i);
            return;
        }
    }
    /* Problems the player must fix come before ones that pass with time. */
    if (first >= 0 && memcmp(h->c[first].rom, m->u.hello.rom_sha1, 20))
        refuse(h, addr, nonce, KN_REFUSE_ROM);
    else if (first >= 0 && memcmp(h->c[first].build, m->u.hello.build_hash, 16))
        refuse(h, addr, nonce, KN_REFUSE_BUILD);
    else if (bad_tag)
        refuse(h, addr, nonce, KN_REFUSE_TAG);
    else if (h->state != KN_LOBBY_WAITING)
        refuse(h, addr, nonce, KN_REFUSE_STARTED);
    else if (count_present(h) == KN_SLOTS)
        refuse(h, addr, nonce, KN_REFUSE_FULL);
    else {
        /* An earlier try of the same console, then a free slot, then whoever has
         * been silent longest since its WELCOME. */
        for (int i = KN_SLOTS - 1; i >= 0; i--)
            if (h->c[i].is == KN_HOST_FREE)
                slot = i;
        for (int i = 0; i < KN_SLOTS; i++)
            if (h->c[i].is == KN_HOST_JOINING && h->c[i].addr == addr) {
                slot = i;
                break;
            }
        for (int i = 0, all_taken = slot < 0; all_taken && i < KN_SLOTS; i++)
            if (h->c[i].is == KN_HOST_JOINING && (slot < 0 || now - h->c[i].joined_at > now - h->c[slot].joined_at))
                slot = i;
        kn_host_client *c = &h->c[slot];
        memset(c, 0, sizeof *c);
        c->is = KN_HOST_JOINING;
        c->addr = addr;
        while (!c->token)
            c->token = next_random(h);
        c->nonce = nonce;
        c->tag = m->u.hello.tag;
        c->max_rollback = m->u.hello.max_rollback;
        c->colour = KN_COLOUR_OWN;
        memcpy(c->rom, m->u.hello.rom_sha1, 20);
        memcpy(c->build, m->u.hello.build_hash, 16);
        c->joined_at = now;
        welcome(h, slot);
    }
}

/* The first packet with its token shows that the WELCOME arrived. */
static int confirm(kn_host *h, int s, uint32_t now)
{
    kn_host_client *c = &h->c[s];
    int first = leader(h);
    if (h->state != KN_LOBBY_WAITING ||
        (first >= 0 && (memcmp(h->c[first].rom, c->rom, 20) || memcmp(h->c[first].build, c->build, 16)))) {
        c->is = KN_HOST_FREE;           /* its next HELLO gets the reason */
        say_bye(h, c->addr, c->token, KN_BYE_TOO_LATE, now);
        return 0;
    }
    c->is = KN_HOST_PRESENT;
    c->last_rx = c->progress_at = now;
    c->last_ping = now - PING_MS;       /* measure at once */
    c->told_at = now - CHOICE_MS;
    send_lobby(h, now);
    return 1;
}

/* ---- from outside ---- */

int kn_host_init(kn_host *h, const kn_host_config *cfg)
{
    memset(h, 0, sizeof *h);
    h->cfg = *cfg;
    h->rng = cfg->seed;
    return cfg->send && cfg->save_buf ? 0 : -1;
}

void kn_host_recv(kn_host *h, uint64_t addr, const uint8_t *data, size_t len, uint32_t now)
{
    kn_msg m;
    kn_err err = kn_decode(&m, data, len);
    if (h->closed)
        return;
    if (m.type == KN_HELLO && err != KN_ERR_LENGTH && err != KN_ERR_MAGIC) {
        on_hello(h, addr, &m, err, now);
        return;
    }
    if (err != KN_OK) {
        h->stats.bad_packets++;
        return;
    }
    int s = m.slot;
    if (s >= KN_SLOTS)
        return;
    if (h->c[s].token != m.token || h->c[s].addr != addr || !(present(h, s) || h->c[s].is == KN_HOST_JOINING)) {
        remind(h, addr, &m, now);
        return;
    }
    if (!present(h, s) && !confirm(h, s, now))
        return;
    h->c[s].last_rx = now;
    switch (m.type) {
    case KN_PING: {
        kn_msg p = new_msg(KN_PONG);
        p.u.ping.stamp = m.u.ping.stamp;
        send_to(h, s, &p);
        break;
    }
    case KN_PONG:       on_pong(&h->c[s], m.u.ping.stamp, now); break;
    case KN_START_REQ:  on_start_req(h, s, &m, now); break;
    case KN_SAVE_CHUNK: on_chunk(h, s, &m, now); break;
    case KN_SAVE_ACK:   on_save_ack(h, s, &m, now); break;
    case KN_INPUT:      on_input(h, s, &m, data, len, now); break;
    case KN_CHECKSUM:   on_checksum(h, s, &m, now); break;
    case KN_COLOUR:     on_colour(h, s, &m, now); break;
    case KN_TREASURES:  on_treasures(h, s, &m, now); break;
    case KN_BYE:        remove_client(h, s, m.u.bye.reason < KN_GONE_ERROR ? (kn_gone_reason)m.u.bye.reason : KN_GONE_ERROR, now); break;
    case KN_START_ACK:
        if (h->state == KN_LOBBY_IN_GAME && m.u.start_ack.game_id == h->game_id)
            h->c[s].started = 1;
        break;
    case KN_DROP_ACK:
        if (h->state == KN_LOBBY_IN_GAME && m.u.drop_ack.game_id == h->game_id)
            h->c[m.u.drop_ack.slot].drop_waits &= (uint8_t)~(1u << s);
        break;
    default:
        break;
    }
}

void kn_host_lost(kn_host *h, uint64_t addr, uint32_t now)
{
    for (int i = 0; i < KN_SLOTS; i++) {
        if (h->c[i].addr != addr)
            continue;
        if (h->c[i].is == KN_HOST_JOINING)
            h->c[i].is = KN_HOST_FREE;
        else if (present(h, i))
            remove_client(h, i, KN_GONE_UNREACHABLE, now);
    }
}

/* The player everyone else waits for, once that has lasted too long, or -1. The
 * others stop at their rollback limit, so the one to blame is furthest behind. */
static int holding_up(const kn_host *h, uint32_t now)
{
    int last = -1;
    uint32_t newest = 0;
    if (h->state == KN_LOBBY_SENDING) {
        for (int i = 0; i < KN_SLOTS; i++)
            if (present(h, i) && (h->save_ready ? !h->c[i].loaded : i == h->uploader) &&
                now - h->c[i].progress_at >= STALL_MS)
                return i;
        return -1;
    }
    if (h->state != KN_LOBBY_IN_GAME || count_present(h) < 2)
        return -1;
    for (int i = 0; i < KN_SLOTS; i++) {
        if (!present(h, i))
            continue;
        const kn_host_client *c = &h->c[i];
        if (c->next > newest)
            newest = c->next;
        if (last < 0 || c->next < h->c[last].next ||
            (c->next == h->c[last].next && now - c->progress_at > now - h->c[last].progress_at))
            last = i;
    }
    return now - h->c[last].progress_at < STALL_MS || h->c[last].next == newest ? -1 : last;
}

static void throw_out(kn_host *h, int s, kn_gone_reason why, kn_server_bye bye, uint32_t now)
{
    uint64_t addr = h->c[s].addr, token = h->c[s].token;
    remove_client(h, s, why, now);
    say_bye(h, addr, token, bye, now);
}

void kn_host_update(kn_host *h, uint32_t now)
{
    for (int k = 0; k < KN_HOST_BYES; k++)
        if (h->byes[k].left && (int32_t)(now - h->byes[k].next) >= 0)
            send_bye(h, k, now);
    if (h->closed)
        return;
    for (int i = 0; i < KN_SLOTS; i++) {
        const kn_host_client *c = &h->c[i];
        int in_lobby = h->state == KN_LOBBY_WAITING || (int32_t)(c->last_rx - h->lobby_left) < 0;
        if (c->is == KN_HOST_JOINING && now - c->joined_at >= LOBBY_TIMEOUT_MS)
            h->c[i].is = KN_HOST_FREE;
        else if (present(h, i) && now - c->last_rx >= (in_lobby ? LOBBY_TIMEOUT_MS : TIMEOUT_MS))
            throw_out(h, i, KN_GONE_TIMED_OUT, KN_BYE_TIMED_OUT, now);
    }
    for (int s; (s = holding_up(h, now)) >= 0;) {
        int playing = h->state == KN_LOBBY_IN_GAME;
        if (playing)                            /* the others could not go on: a new chance */
            for (int i = 0; i < KN_SLOTS; i++)
                h->c[i].progress_at = now;
        throw_out(h, s, KN_GONE_BEHIND, playing ? KN_BYE_BEHIND : KN_BYE_SAVE_STALLED, now);
    }
    if (!kn_host_present(h))
        return;
    if (now - h->last_lobby >= LOBBY_MS)
        send_lobby(h, now);
    for (int i = 0; i < KN_SLOTS; i++) {
        kn_host_client *c = &h->c[i];
        if (c->is == KN_HOST_GONE && c->drop_waits && now - c->last_drop >= RESEND_MS)
            send_drop(h, i, now);
        if (!present(h, i))
            continue;
        if (now - c->last_ping >= PING_MS)
            send_ping(h, i, now);
        if (c->choice_waits)
            tell_choice(h, i, now);
        if (h->state == KN_LOBBY_SENDING && h->save_ready && !c->loaded && now - c->last_chunk >= CHUNK_EVERY_MS)
            send_chunk(h, i, now);
        if (h->state == KN_LOBBY_IN_GAME && !c->started && now - c->last_start >= RESEND_MS)
            send_start(h, i, now);
    }
    repeat_desync(h, now);
}

void kn_host_close(kn_host *h, uint32_t now)
{
    if (h->closed)
        return;
    h->closed = 1;
    for (int i = 0; i < KN_SLOTS; i++)
        if (present(h, i) || h->c[i].is == KN_HOST_JOINING)
            say_bye(h, h->c[i].addr, h->c[i].token, KN_BYE_SERVER_CLOSED, now);
}

int kn_host_flushed(const kn_host *h)
{
    for (int k = 0; k < KN_HOST_BYES; k++)
        if (h->byes[k].left)
            return 0;
    return 1;
}

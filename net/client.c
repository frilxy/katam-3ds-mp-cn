#include "client.h"

#include <string.h>

enum {
    HELLO_MS = 250,
    REQUEST_MS = 250,
    CHOICE_MS = 100,            /* between two COLOURs or two TREASURES, new or repeated */
    PING_MS = 1000,
    QUIET_MS = 1000,            /* nothing heard for so long before the game, or no answer: ask... */
    PING_QUIET_MS = 250,        /* ...so often, so that the server learns a new address soon */
    TIMEOUT_MS = 12000,         /* a console can be without Wi-Fi for several seconds */
    LOBBY_TIMEOUT_MS = 5000,    /* while joining and in the lobby, where nothing is lost */
    LATE_MS = 60000,        /* an older PONG says nothing */
    CHUNK_EVERY_MS = 8,         /* about 1 Mbit/s while uploading */
    CHUNK_BURST = 4,
    CHUNK_RESEND_MIN_MS = 300,
    CHUNK_STRAGGLER_MS = 1000,
    CHUNK_STRAGGLERS = 4,
    BYE_COPIES = 3,
    BYE_MS = 20,
    CANCEL_MS = 600             /* longest wait for the answer to a HELLO after leaving */
};

static int bit(const uint8_t *map, unsigned i) { return map[i / 8] >> (i % 8) & 1; }
static void set_bit(uint8_t *map, unsigned i) { map[i / 8] |= (uint8_t)(1u << (i % 8)); }

static int is_connected(const kn_client *c)
{
    return c->state >= KN_LOBBY_JOINED && c->state <= KN_PLAYING;
}

static void send_msg(kn_client *c, kn_msg *m)
{
    uint8_t buf[KN_MAX_DATAGRAM];
    m->token = m->type == KN_HELLO ? 0 : c->token;
    m->slot = m->type == KN_HELLO ? KN_SLOT_NONE : c->slot;
    size_t n = kn_encode(m, buf, sizeof buf);
    if (!n)
        return;
    c->stats.packets_out++;
    c->stats.bytes_out += (uint32_t)n;
    c->cfg.send(c->cfg.send_user, buf, n);
}

static kn_msg new_msg(kn_type type)
{
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.type = (uint8_t)type;
    return m;
}

int kn_client_init(kn_client *c, const kn_client_config *cfg)
{
    memset(c, 0, sizeof *c);
    c->cfg = *cfg;
    c->cfg.tag[KN_TAG_MAX] = 0;
    c->state = KN_IDLE;
    c->slot = KN_SLOT_NONE;
    c->colour = KN_COLOUR_OWN;
    memset(c->start_colour, KN_COLOUR_OWN, sizeof c->start_colour);
    if (!cfg->save_buf || !cfg->send || !cfg->event || !kn_tag_valid(c->cfg.tag, strlen(c->cfg.tag)) ||
        cfg->max_rollback < 1 || cfg->max_rollback > KN_MAX_ROLLBACK)
        return -1;
    return 0;
}

int kn_client_join(kn_client *c, uint32_t nonce, uint32_t now)
{
    if (is_connected(c) || c->state == KN_JOINING)
        return -1;
    kn_client_config cfg = c->cfg;
    if (kn_client_init(c, &cfg) != 0)
        return -1;
    c->nonce = nonce;
    c->last_rx = now;
    c->state = KN_JOINING;
    kn_client_update(c, now);
    return 0;
}

/* ---- choices in the lobby ---- */

static int colour_known(const kn_client *c)
{
    return c->colour_seq == (c->have_lobby ? c->lobby.colour_seq[c->slot] : 0);
}

static int treasures_known(const kn_client *c)
{
    return c->treasures_seq == (c->have_lobby ? c->lobby.treasures_seq[c->slot] : 0);
}

static void send_choices(kn_client *c, uint32_t now)
{
    if (!is_connected(c) || c->state == KN_PLAYING)
        return;
    if (!treasures_known(c) && (!c->treasures_sent || now - c->treasures_at >= CHOICE_MS)) {
        kn_msg m = new_msg(KN_TREASURES);
        m.u.treasures.seq = c->treasures_seq;
        m.u.treasures.present = c->has_treasures;
        memcpy(m.u.treasures.data, c->treasures, sizeof c->treasures);
        send_msg(c, &m);
        c->treasures_sent = 1;
        c->treasures_at = now;
    }
    if (!colour_known(c) && (!c->colour_sent || now - c->colour_at >= CHOICE_MS)) {
        kn_msg m = new_msg(KN_COLOUR);
        m.u.colour.seq = c->colour_seq;
        m.u.colour.colour = c->colour;
        send_msg(c, &m);
        c->colour_sent = 1;
        c->colour_at = now;
    }
}

static int may_choose(const kn_client *c)
{
    return c->state == KN_JOINING || (is_connected(c) && c->state != KN_PLAYING);
}

static void count_up(uint16_t *seq)
{
    if (++*seq == 0)
        *seq = 1;
}

void kn_client_set_treasures(kn_client *c, const uint8_t *treasures, uint32_t now)
{
    static const uint8_t none[KN_TREASURES_SIZE];
    uint8_t has = treasures != NULL;
    if (!has)
        treasures = none;
    if (!may_choose(c) || (has == c->has_treasures && !memcmp(c->treasures, treasures, sizeof c->treasures)))
        return;
    c->has_treasures = has;
    memcpy(c->treasures, treasures, sizeof c->treasures);
    count_up(&c->treasures_seq);
    send_choices(c, now);
}

void kn_client_set_colour(kn_client *c, uint8_t colour, uint32_t now)
{
    if (colour >= KN_PAINTS)
        colour = KN_COLOUR_OWN;
    if (!may_choose(c) || colour == c->colour)
        return;
    int slot = kn_client_slot(c);
    uint8_t before = kn_client_colour(c, slot);
    c->colour = colour;
    count_up(&c->colour_seq);
    if (kn_client_colour(c, slot) != before)
        c->colour_picks[slot]++;
    send_choices(c, now);
}

/* ---- save transfer ---- */

static void forget_progress(kn_client *c)
{
    c->chunk_done = c->chunk_next = c->chunk_strange = 0;
    c->ack_due = 0;
    memset(c->bitmap, 0, sizeof c->bitmap);
    memset(c->chunk_sent, 0, sizeof c->chunk_sent);
}

static void forget_save(kn_client *c)
{
    c->save_len = c->save_crc = 0;
    c->chunk_total = 0;
    c->save_ready = 0;
    forget_progress(c);
}

int kn_client_can_start(const kn_client *c)
{
    unsigned n = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        n += c->lobby.present_mask >> i & 1;
    return c->state == KN_LOBBY_JOINED && c->have_lobby && c->lobby.state == KN_LOBBY_WAITING &&
           c->lobby.leader_slot == c->slot && n >= 2;
}

int kn_client_start(kn_client *c, const uint8_t *save, uint32_t len, uint32_t now)
{
    if (!kn_client_can_start(c) || len < 1 || len > KN_SAVE_MAX)
        return -1;
    forget_save(c);
    memmove(c->cfg.save_buf, save, len);
    c->save_len = len;
    c->save_crc = kn_crc32(c->cfg.save_buf, len);
    c->chunk_total = kn_chunk_count(len);
    c->save_ready = 1;
    c->request_sent = 0;
    c->state = KN_REQUESTING;
    kn_client_update(c, now);
    return 0;
}

static void upload(kn_client *c, uint32_t now)
{
    uint32_t resend = 2 * c->rtt_ms > CHUNK_RESEND_MIN_MS ? 2 * c->rtt_ms : CHUNK_RESEND_MIN_MS;
    uint32_t budget = (now - c->upload_clock) / CHUNK_EVERY_MS;
    if (budget > CHUNK_BURST) {
        budget = CHUNK_BURST;
        c->upload_clock = now;
    } else {
        c->upload_clock += budget * CHUNK_EVERY_MS;
    }
    for (unsigned tried = 0; tried < c->chunk_total && budget; tried++) {
        unsigned i = c->chunk_next;
        c->chunk_next = (c->chunk_next + 1) % c->chunk_total;
        if (bit(c->bitmap, i) || (bit(c->chunk_sent, i) && now - c->chunk_sent_at[i] < resend))
            continue;
        kn_msg m = new_msg(KN_SAVE_CHUNK);
        m.u.chunk.save_crc32 = c->save_crc;
        m.u.chunk.save_len = c->save_len;
        m.u.chunk.index = (uint16_t)i;
        m.u.chunk.count = (uint16_t)c->chunk_total;
        m.u.chunk.data_len = (uint16_t)kn_chunk_len(c->save_len, i);
        m.u.chunk.data = c->cfg.save_buf + (size_t)i * KN_CHUNK_SIZE;
        send_msg(c, &m);
        set_bit(c->chunk_sent, i);
        c->chunk_sent_at[i] = now;
        budget--;
    }
}

/* Chunks count only after LOBBY announced the transfer. Acking one earlier and
 * then seeing a delayed "waiting" LOBBY would lose a chunk the server believes
 * we hold. Whatever is not acked is sent again. */
static void on_chunk(kn_client *c, const kn_msg *m, uint32_t now)
{
    if (c->state != KN_DOWNLOADING)
        return;
    if (c->chunk_total == 0 || m->u.chunk.save_crc32 != c->save_crc ||
        m->u.chunk.save_len != c->save_len) {
        /* Stragglers of an abandoned transfer must not wipe the current one, not
         * even when it is complete and no more chunks of it come. */
        if (c->chunk_total != 0 &&
            (++c->chunk_strange < CHUNK_STRAGGLERS || now - c->chunk_good_at < CHUNK_STRAGGLER_MS))
            return;
        forget_save(c);
        c->save_crc = m->u.chunk.save_crc32;
        c->save_len = m->u.chunk.save_len;
        c->chunk_total = m->u.chunk.count;
    }
    c->chunk_good_at = now;
    c->chunk_strange = 0;
    unsigned i = m->u.chunk.index;
    c->ack_due = 1;
    if (bit(c->bitmap, i))
        return;
    memcpy(c->cfg.save_buf + (size_t)i * KN_CHUNK_SIZE, m->u.chunk.data, m->u.chunk.data_len);
    set_bit(c->bitmap, i);
    if (++c->chunk_done < c->chunk_total)
        return;
    if (kn_crc32(c->cfg.save_buf, c->save_len) == c->save_crc) {
        c->save_ready = 1;
    } else {        /* start over; the server resends what we do not ack */
        memset(c->bitmap, 0, sizeof c->bitmap);
        c->chunk_done = 0;
    }
}

static void on_save_ack(kn_client *c, const kn_msg *m)
{
    if (c->state != KN_UPLOADING || m->u.save_ack.save_crc32 != c->save_crc)
        return;
    for (unsigned i = 0; i < c->chunk_total; i++) {
        if (bit(m->u.save_ack.bitmap, i) && !bit(c->bitmap, i)) {
            set_bit(c->bitmap, i);
            c->chunk_done++;
        }
    }
}

/* ---- goodbye ---- */

static void send_bye(kn_client *c, uint32_t now)
{
    kn_msg m = new_msg(KN_BYE);
    m.u.bye.reason = c->bye_reason;
    send_msg(c, &m);
    c->byes_left--;
    c->last_bye = now;
}

/* ---- incoming ---- */

static void on_desync(kn_client *c, const kn_desync_msg *d)
{
    if (c->state != KN_PLAYING || d->game_id != c->game_id || c->desync)
        return;
    c->desync = 1;
    c->desync_info = *d;
    kn_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = KN_EV_DESYNC;
    ev.u.desync = d;
    c->cfg.event(c->cfg.event_user, &ev);
}

static void on_lobby(kn_client *c, const kn_lobby_msg *l)
{
    if (c->have_lobby && (int32_t)(l->seq - c->lobby.seq) <= 0)
        return;
    for (int i = 0; i < KN_SLOTS && c->have_lobby; i++)     /* our own are counted when they are set */
        if (i != c->slot && (c->lobby.present_mask & l->present_mask) >> i & 1 &&
            strcmp(c->lobby.tags[i].text, l->tags[i].text) == 0 &&
            (int16_t)(l->colour_seq[i] - c->lobby.colour_seq[i]) > 0 && l->colour[i] != c->lobby.colour[i])
            c->colour_picks[i]++;
    c->lobby = *l;
    c->have_lobby = 1;
    if (l->desync_frame && l->state == KN_LOBBY_IN_GAME) {      /* we missed every DESYNC */
        kn_desync_msg d;
        memset(&d, 0, sizeof d);
        d.game_id = c->game_id;
        d.frame = l->desync_frame;
        d.present_mask = l->present_mask;
        on_desync(c, &d);
    }
    int leading = l->leader_slot == c->slot;
    if (c->state == KN_REQUESTING && !leading) {
        /* Someone joined a lower slot first: the server ignores our request. */
        forget_save(c);
        c->state = KN_LOBBY_JOINED;
    }
    if (l->state == KN_LOBBY_SENDING) {
        if (c->state == KN_REQUESTING) {
            c->state = KN_UPLOADING;
        } else if (c->state == KN_LOBBY_JOINED && leading && c->save_ready) {
            c->state = KN_UPLOADING;    /* a late copy of our last request started it */
        } else if (c->state == KN_LOBBY_JOINED) {
            forget_save(c);
            c->state = KN_DOWNLOADING;
        }
    } else if (l->state == KN_LOBBY_WAITING) {
        /* The start was abandoned because too few players were left. A state 0
         * while still REQUESTING normally means the request has not arrived. */
        if (c->state == KN_UPLOADING || c->state == KN_DOWNLOADING ||
            (c->state == KN_REQUESTING && (l->present_mask & (l->present_mask - 1)) == 0)) {
            if (leading && c->state != KN_DOWNLOADING)
                forget_progress(c);
            else
                forget_save(c);
            c->state = KN_LOBBY_JOINED;
        }
    }
}

static void fail(kn_client *c, uint32_t now)
{
    kn_client_leave(c, KN_BYE_ERROR, now);
    c->state = KN_FAILED;
}

static void on_start(kn_client *c, const kn_msg *m, uint32_t now)
{
    if (c->state == KN_PLAYING) {
        if (m->u.start.game_id != c->game_id)
            return;
    } else {
        int waiting = c->state == KN_REQUESTING || c->state == KN_UPLOADING || c->state == KN_DOWNLOADING;
        if (!waiting || !c->save_ready || m->u.start.save_crc32 != c->save_crc ||
            !(m->u.start.player_mask >> c->slot & 1) || m->u.start.max_rollback[c->slot] != c->cfg.max_rollback)
            return;
        c->game_id = m->u.start.game_id;
        c->player_mask = m->u.start.player_mask;
        memcpy(c->start_colour, m->u.start.colour, sizeof c->start_colour);
        kn_event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = KN_EV_START;
        ev.u.start.seed = m->u.start.seed;
        ev.u.start.my_slot = c->slot;
        ev.u.start.player_mask = c->player_mask;
        ev.u.start.max_rollback = m->u.start.max_rollback;
        ev.u.start.save = c->cfg.save_buf;
        ev.u.start.save_len = c->save_len;
        c->state = KN_PLAYING;
        if (c->cfg.event(c->cfg.event_user, &ev) != 0) {
            fail(c, now);
            return;
        }
    }
    kn_msg a = new_msg(KN_START_ACK);
    a.u.start_ack.game_id = c->game_id;
    send_msg(c, &a);
}

/* A peer sends one INPUT per tick, each normally one frame longer. */
static void count_input(kn_client *c, int slot, uint32_t end)
{
    if (end < c->input_end[slot]) {
        c->stats.input_late++;
    } else if (end > c->input_end[slot]) {
        c->input_skipped += end - c->input_end[slot] - 1;
        c->input_end[slot] = end;
    }
    c->stats.input_lost = c->input_skipped > c->stats.input_late ? c->input_skipped - c->stats.input_late : 0;
}

static void on_input(kn_client *c, uint8_t slot, const kn_input_msg *in)
{
    if (c->state != KN_PLAYING || in->game_id != c->game_id || slot == c->slot || !(c->player_mask >> slot & 1))
        return;
    count_input(c, slot, in->first_frame + in->count);
    kn_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = KN_EV_INPUT;
    ev.u.input.slot = slot;
    ev.u.input.msg = in;
    c->cfg.event(c->cfg.event_user, &ev);
}

static void on_drop(kn_client *c, const kn_drop_msg *d, uint32_t now)
{
    if (c->state != KN_PLAYING || d->game_id != c->game_id || d->slot == c->slot ||
        !(c->player_mask >> d->slot & 1))
        return;
    kn_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = KN_EV_DROP;
    ev.u.drop = d;
    if (c->cfg.event(c->cfg.event_user, &ev) != 0) {
        fail(c, now);
        return;
    }
    c->dropped_mask |= (uint8_t)(1u << d->slot);
    c->gone_reason[d->slot] = d->reason;
    kn_msg a = new_msg(KN_DROP_ACK);
    a.u.drop_ack.game_id = d->game_id;
    a.u.drop_ack.slot = d->slot;
    send_msg(c, &a);
}

void kn_client_recv(kn_client *c, const uint8_t *data, size_t len, uint32_t now)
{
    kn_msg m;
    kn_err err = kn_decode(&m, data, len);
    c->stats.packets_in++;
    c->stats.bytes_in += (uint32_t)len;
    if ((err == KN_OK && m.type == KN_WELCOME && m.u.welcome.nonce == c->nonce) ||
        ((err == KN_OK || err == KN_ERR_VERSION) && m.type == KN_REFUSE && m.u.refuse.nonce == c->nonce))
        c->answers++;

    if (c->state == KN_JOINING) {
        if (err == KN_OK && m.type == KN_WELCOME && m.u.welcome.nonce == c->nonce) {
            c->token = m.token;
            c->slot = m.u.welcome.slot;
            c->last_rx = now;
            c->unanswered = 0;
            c->state = KN_LOBBY_JOINED;
        } else if ((err == KN_OK || err == KN_ERR_VERSION) && m.type == KN_REFUSE &&
                   m.u.refuse.nonce == c->nonce) {
            c->refuse_reason = m.u.refuse.reason;
            for (unsigned i = 0; i < m.u.refuse.text_len; i++) {
                char ch = m.u.refuse.text[i];
                c->refuse_text[i] = ch >= 32 && ch < 127 ? ch : '?';
            }
            c->state = KN_REFUSED;
        }
        return;
    }
    if (c->cancelling) {        /* we left, but a HELLO still got us a slot: give it back */
        if (err == KN_OK && m.type == KN_WELCOME && m.u.welcome.nonce == c->nonce && m.token != c->token) {
            c->token = m.token;
            c->slot = m.u.welcome.slot;
            c->byes_left = BYE_COPIES;
            send_bye(c, now);
        }
        if (c->answers >= c->hellos)
            c->cancelling = 0;
        return;
    }
    if (!is_connected(c))
        return;
    if (err != KN_OK || m.token != c->token || (m.type != KN_INPUT && m.slot != KN_SLOT_NONE)) {
        c->stats.rejected++;
        return;
    }
    c->last_rx = now;

    switch (m.type) {
    case KN_LOBBY:
        on_lobby(c, &m.u.lobby);
        break;
    case KN_PING: {
        kn_msg r = new_msg(KN_PONG);
        r.u.ping.stamp = m.u.ping.stamp;
        send_msg(c, &r);
        break;
    }
    case KN_PONG: {
        uint32_t rtt = now - m.u.ping.stamp;
        if (rtt <= LATE_MS) {
            c->last_rtt = rtt;
            c->pongs++;
        }
        c->unanswered = 0;      /* also a late one: something came through both ways */
        if (rtt > TIMEOUT_MS)
            break;
        c->rtt_ms = c->have_rtt ? (c->rtt_ms * 3 + rtt + 2) / 4 : rtt;
        c->have_rtt = 1;
        break;
    }
    case KN_SAVE_CHUNK:
        on_chunk(c, &m, now);
        break;
    case KN_SAVE_ACK:
        on_save_ack(c, &m);
        break;
    case KN_START:
        on_start(c, &m, now);
        break;
    case KN_INPUT:
        on_input(c, m.slot, &m.u.input);
        break;
    case KN_INPUTS:
        for (int i = 0; i < m.u.inputs.count; i++)
            on_input(c, m.u.inputs.slot[i], &m.u.inputs.msg[i]);
        break;
    case KN_DROP:
        on_drop(c, &m.u.drop, now);
        break;
    case KN_DESYNC:
        on_desync(c, &m.u.desync);
        break;
    case KN_BYE:
        c->server_bye_reason = m.u.bye.reason;
        c->state = KN_SERVER_ENDED;
        break;
    default:        /* WELCOME repeats, late REFUSE, client-only types */
        break;
    }
}

/* ---- outgoing ---- */

void kn_client_leave(kn_client *c, kn_client_bye reason, uint32_t now)
{
    if (is_connected(c) || c->state == KN_JOINING) {
        c->bye_reason = (uint8_t)reason;
        c->cancelling = c->answers < c->hellos && now - c->last_hello < CANCEL_MS;
        c->cancelled_at = now;
    }
    if (is_connected(c)) {      /* while joining there is no token yet, so no BYE yet */
        c->byes_left = BYE_COPIES;
        send_bye(c, now);
    }
    c->state = KN_LEFT;
}

int kn_client_flushed(const kn_client *c) { return c->byes_left == 0 && !c->cancelling; }

void kn_client_update(kn_client *c, uint32_t now)
{
    if (c->byes_left && now - c->last_bye >= BYE_MS)
        send_bye(c, now);
    if (c->cancelling && now - c->cancelled_at >= CANCEL_MS)
        c->cancelling = 0;
    if (c->state != KN_JOINING && !is_connected(c))
        return;
    if (now - c->last_rx >= (c->state == KN_JOINING || c->state == KN_LOBBY_JOINED ? LOBBY_TIMEOUT_MS : TIMEOUT_MS)) {
        /* We may only have stopped hearing the server. If it still hears us, this
         * spares the others its own timeout. */
        if (is_connected(c)) {
            c->bye_reason = KN_BYE_ERROR;
            c->byes_left = BYE_COPIES;
            send_bye(c, now);
        }
        c->state = KN_TIMED_OUT;
        return;
    }
    if (c->state == KN_JOINING) {
        if (!c->hellos || now - c->last_hello >= HELLO_MS) {
            kn_msg m = new_msg(KN_HELLO);
            m.u.hello.nonce = c->nonce;
            memcpy(m.u.hello.rom_sha1, c->cfg.rom_sha1, 20);
            memcpy(m.u.hello.build_hash, c->cfg.build_hash, 16);
            m.u.hello.max_rollback = c->cfg.max_rollback;
            m.u.hello.tag.len = (uint8_t)strlen(c->cfg.tag);
            memcpy(m.u.hello.tag.text, c->cfg.tag, m.u.hello.tag.len);
            send_msg(c, &m);
            c->hellos++;
            c->last_hello = now;
        }
        return;
    }
    /* Nothing arrives, or no answer does: a single lost PING must not look like a dead way. In
     * the game every INPUT shows the server where we are, so silence alone is no reason there. */
    int quiet = (c->state != KN_PLAYING && now - c->last_rx >= QUIET_MS) ||
                (c->unanswered && now - c->asked_at >= QUIET_MS);
    if (!c->ping_sent || now - c->last_ping >= (quiet ? PING_QUIET_MS : PING_MS)) {
        kn_msg m = new_msg(KN_PING);
        m.u.ping.stamp = now;
        send_msg(c, &m);
        c->ping_sent = 1;
        c->last_ping = now;
        if (!c->unanswered) {
            c->unanswered = 1;
            c->asked_at = now;
        }
    }
    send_choices(c, now);
    /* The server has to know our latest choices before the game can start with them. */
    if (c->state == KN_REQUESTING && colour_known(c) && treasures_known(c) && (!c->request_sent || now - c->last_request >= REQUEST_MS)) {
        kn_msg m = new_msg(KN_START_REQ);
        m.u.start_req.save_len = c->save_len;
        m.u.start_req.save_crc32 = c->save_crc;
        send_msg(c, &m);
        c->request_sent = 1;
        c->last_request = now;
        c->upload_clock = now;
    }
    if (c->state == KN_UPLOADING && c->chunk_done < c->chunk_total)
        upload(c, now);
    if (c->state == KN_DOWNLOADING && c->ack_due) {     /* one ack for all chunks since last time */
        kn_msg m = new_msg(KN_SAVE_ACK);
        m.u.save_ack.save_crc32 = c->save_crc;
        memcpy(m.u.save_ack.bitmap, c->bitmap, KN_BITMAP_SIZE);
        send_msg(c, &m);
        c->ack_due = 0;
    }
}

void kn_client_send_input(kn_client *c, kn_input_msg *in)
{
    if (c->state != KN_PLAYING)
        return;
    kn_msg m = new_msg(KN_INPUT);
    in->game_id = c->game_id;
    m.u.input = *in;
    send_msg(c, &m);
}

void kn_client_send_checksum(kn_client *c, uint32_t frame, uint64_t hash)
{
    if (c->state != KN_PLAYING)
        return;
    kn_msg m = new_msg(KN_CHECKSUM);
    m.u.checksum.game_id = c->game_id;
    m.u.checksum.frame = frame;
    m.u.checksum.hash = hash;
    send_msg(c, &m);
}

/* ---- for the UI ---- */

kn_state kn_client_state(const kn_client *c) { return c->state; }
int kn_client_slot(const kn_client *c) { return c->slot < KN_SLOTS ? c->slot : -1; }
int kn_client_leader(const kn_client *c) { return c->have_lobby ? c->lobby.leader_slot : -1; }
uint8_t kn_client_present(const kn_client *c) { return c->lobby.present_mask; }
const kn_client_stats *kn_client_get_stats(const kn_client *c) { return &c->stats; }
int kn_client_rtt_ms(const kn_client *c) { return c->have_rtt ? (int)c->rtt_ms : -1; }

void kn_client_ping_soon(kn_client *c) { c->ping_sent = 0; }

uint32_t kn_client_silent_ms(const kn_client *c, uint32_t now)
{
    if (!is_connected(c))
        return 0;
    uint32_t heard = now - c->last_rx, waits = c->unanswered ? now - c->asked_at : 0;
    return heard > waits ? heard : waits;
}

int kn_client_delay_ms(const kn_client *c) { return c->have_rtt ? (int)c->last_rtt : -1; }

int kn_client_ping_ms(const kn_client *c, int slot)
{
    if (slot == kn_client_slot(c))
        return kn_client_rtt_ms(c);
    if (slot < 0 || slot >= KN_SLOTS || !(kn_client_present(c) >> slot & 1) ||
        c->lobby.ping_ms[slot] == KN_PING_UNKNOWN)
        return -1;
    return c->lobby.ping_ms[slot];
}

const uint8_t *kn_client_treasures(const kn_client *c)
{
    if (!c->have_lobby)
        return NULL;
    if (c->lobby.leader_slot == c->slot && !treasures_known(c) && c->state != KN_PLAYING)
        return c->has_treasures ? c->treasures : NULL;
    return c->lobby.has_treasures ? c->lobby.treasures : NULL;
}

uint8_t kn_client_colour(const kn_client *c, int slot)
{
    if (slot < 0 || slot >= KN_SLOTS)
        return KN_COLOUR_OWN;
    if (c->state == KN_PLAYING)
        return c->start_colour[slot];
    if (!c->have_lobby || !(c->lobby.present_mask >> slot & 1))
        return KN_COLOUR_OWN;
    int own = slot == c->slot && !colour_known(c);
    if (!own && !(c->lobby.leader_slot == c->slot && !treasures_known(c)))
        return c->lobby.colour[slot];
    uint8_t colour = own ? c->colour : c->lobby.colour[slot];
    const uint8_t *treasures = kn_client_treasures(c);
    return kn_has_paint(treasures, colour) ? colour : KN_COLOUR_OWN;
}

uint8_t kn_client_colour_picks(const kn_client *c, int slot)
{
    return slot >= 0 && slot < KN_SLOTS ? c->colour_picks[slot] : 0;
}

const char *kn_client_tag(const kn_client *c, int slot)
{
    if (slot < 0 || slot >= KN_SLOTS)
        return "";
    return c->lobby.tags[slot].text;
}

int kn_client_gone(const kn_client *c, int slot)
{
    return slot >= 0 && slot < KN_SLOTS && c->dropped_mask >> slot & 1 ? c->gone_reason[slot] : -1;
}

void kn_client_save_progress(const kn_client *c, unsigned *done, unsigned *total)
{
    *done = c->chunk_done;
    *total = c->chunk_total;
}

const char *kn_client_error_text(const kn_client *c)
{
    switch (c->state) {
    case KN_TIMED_OUT:
        return c->slot == KN_SLOT_NONE ? "No answer from the server" : "Connection to the server lost";
    case KN_SERVER_ENDED:
        switch (c->server_bye_reason) {
        case KN_BYE_SERVER_CLOSED: return "The server was closed";
        case KN_BYE_TIMED_OUT:     return "The server heard nothing from this client";
        case KN_BYE_BEHIND:        return "This client fell too far behind the others";
        case KN_BYE_SAVE_STALLED:  return "The save transfer took too long";
        case KN_BYE_UNKNOWN:       return "The server was restarted";
        default:                   return "The server dropped the connection";
        }
    case KN_LEFT:
        return "You left the session";
    case KN_FAILED:
        return "The game could not continue in sync";
    case KN_REFUSED:
        if (c->refuse_text[0])
            return c->refuse_text;
        switch (c->refuse_reason) {
        case KN_REFUSE_VERSION: return "Server uses a different protocol version";
        case KN_REFUSE_ROM:     return "Your ROM differs from the other players'";
        case KN_REFUSE_BUILD:   return "Your game build differs from the other players'";
        case KN_REFUSE_FULL:    return "The session is full";
        case KN_REFUSE_STARTED: return "The game has already started";
        case KN_REFUSE_TAG:     return "The server does not accept this nametag";
        default:                return "The server refused the connection";
        }
    default:
        return "";
    }
}

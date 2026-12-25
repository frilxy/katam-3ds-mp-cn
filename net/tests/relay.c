#include "relay.h"
#include "toy.h"

static kn_msg new_msg(kn_type t)
{
    kn_msg m;
    memset(&m, 0, sizeof m);
    m.type = (uint8_t)t;
    m.slot = KN_SLOT_NONE;
    return m;
}

static void send_to(relay *r, int i, kn_msg *m)
{
    uint8_t buf[KN_MAX_DATAGRAM];
    m->token = r->c[i].token;
    size_t n = kn_encode(m, buf, sizeof buf);
    CHECK(n > 0, "relay built an invalid message, type %d", m->type);
    r->send(r->user, r->c[i].addr, buf, n);
}

static int count_present(const relay *r)
{
    int n = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        n += r->c[i].present;
    return n;
}

static int leader(const relay *r)
{
    for (int i = 0; i < KN_SLOTS; i++)
        if (r->c[i].present)
            return i;
    return -1;
}

static void send_lobby(relay *r, uint32_t now)
{
    kn_msg m = new_msg(KN_LOBBY);
    m.u.lobby.seq = ++r->seq;
    m.u.lobby.state = r->state;
    m.u.lobby.leader_slot = (uint8_t)(leader(r) < 0 ? 0 : leader(r));
    for (int i = 0; i < KN_SLOTS; i++) {
        if (!r->c[i].present)
            continue;
        m.u.lobby.present_mask |= (uint8_t)(1u << i);
        if (r->c[i].loaded)
            m.u.lobby.loaded_mask |= (uint8_t)(1u << i);
        m.u.lobby.tags[i] = r->c[i].tag;
    }
    for (int i = 0; i < KN_SLOTS; i++)
        if (r->c[i].present)
            send_to(r, i, &m);
    r->last_lobby = now;
}

void relay_init(relay *r, uint64_t rng_seed,
                void (*send)(void *, uint64_t, const uint8_t *, size_t), void *user)
{
    memset(r, 0, sizeof *r);
    r->rng = rng_seed;
    r->send = send;
    r->user = user;
}

static void clear_transfer(relay *r)
{
    r->state = KN_LOBBY_WAITING;
    r->save_len = 0;
    r->save_complete = 0;
    r->uploader = -1;
    memset(r->save_bitmap, 0, sizeof r->save_bitmap);
    for (int i = 0; i < KN_SLOTS; i++) {
        r->c[i].loaded = 0;
        memset(r->c[i].bitmap, 0, KN_BITMAP_SIZE);
        memset(r->c[i].sent_at, 0, sizeof r->c[i].sent_at);
    }
}

static void send_drop(relay *r, int to, int s)
{
    relay_client *d = &r->c[s];
    kn_msg m = new_msg(KN_DROP);
    uint32_t n = d->cpu_frame < 64 ? d->cpu_frame : 64;
    m.u.drop.game_id = r->game_id;
    m.u.drop.cpu_frame = d->cpu_frame;
    m.u.drop.first_frame = d->cpu_frame - n;
    m.u.drop.slot = (uint8_t)s;
    m.u.drop.count = (uint8_t)n;
    for (uint32_t i = 0; i < n; i++)
        m.u.drop.keys[i] = d->keys[(m.u.drop.first_frame + i) % RELAY_HISTORY];
    send_to(r, to, &m);
}

static void compare_checks(relay *r);

static void remove_client(relay *r, int i, uint32_t now)
{
    relay_client *c = &r->c[i];
    c->present = 0;
    if (r->state == KN_LOBBY_IN_GAME) {
        c->dead = 1;
        c->cpu_frame = c->next;
        for (int j = 0; j < KN_SLOTS; j++)
            if (r->c[j].present)
                send_drop(r, j, i);
        compare_checks(r);
    } else if (r->state == KN_LOBBY_SENDING) {
        if (count_present(r) < 2 || (i == r->uploader && !r->save_complete))
            clear_transfer(r);
    }
    if (count_present(r) == 0) {
        r->state = KN_LOBBY_WAITING;
        clear_transfer(r);
        return;
    }
    send_lobby(r, now);
}

static void on_hello(relay *r, uint64_t addr, const kn_msg *m, kn_err err, uint32_t now)
{
    int free_slot = -1, reason = 0;
    for (int i = KN_SLOTS - 1; i >= 0; i--) {
        if (r->c[i].present && r->c[i].addr == addr && r->c[i].nonce == m->u.hello.nonce) {
            kn_msg w = new_msg(KN_WELCOME);
            w.u.welcome.nonce = m->u.hello.nonce;
            w.u.welcome.slot = (uint8_t)i;
            w.u.welcome.max_players = KN_SLOTS;
            r->c[i].last_rx = now;
            send_to(r, i, &w);
            return;
        }
        if (!r->c[i].present)
            free_slot = i;
    }
    if (count_present(r) == 0) {
        memcpy(r->rom, m->u.hello.rom_sha1, 20);
        memcpy(r->build, m->u.hello.build_hash, 16);
    }
    if (err == KN_ERR_VERSION)                          reason = KN_REFUSE_VERSION;
    else if (memcmp(r->rom, m->u.hello.rom_sha1, 20))   reason = KN_REFUSE_ROM;
    else if (memcmp(r->build, m->u.hello.build_hash, 16)) reason = KN_REFUSE_BUILD;
    else if (r->state != KN_LOBBY_WAITING)              reason = KN_REFUSE_STARTED;
    else if (free_slot < 0)                             reason = KN_REFUSE_FULL;
    if (reason) {
        uint8_t buf[KN_MAX_DATAGRAM];
        kn_msg f = new_msg(KN_REFUSE);
        f.u.refuse.nonce = m->u.hello.nonce;
        f.u.refuse.reason = (uint8_t)reason;
        size_t n = kn_encode(&f, buf, sizeof buf);
        r->send(r->user, addr, buf, n);
        return;
    }
    relay_client *c = &r->c[free_slot];
    memset(c, 0, sizeof *c);
    c->present = 1;
    c->addr = addr;
    c->token = rnd(&r->rng) | 1;
    c->nonce = m->u.hello.nonce;
    c->tag = m->u.hello.tag;
    c->last_rx = now;
    kn_msg w = new_msg(KN_WELCOME);
    w.u.welcome.nonce = c->nonce;
    w.u.welcome.slot = (uint8_t)free_slot;
    w.u.welcome.max_players = KN_SLOTS;
    send_to(r, free_slot, &w);
    send_lobby(r, now);
}

static void on_input(relay *r, int s, const kn_msg *m)
{
    relay_client *c = &r->c[s];
    const kn_input_msg *in = &m->u.input;
    if (r->state != KN_LOBBY_IN_GAME || in->game_id != r->game_id)
        return;
    c->start_acked = 1;
    if (in->first_frame > c->next) {
        r->gaps++;
        return;
    }
    uint32_t end = in->first_frame + in->count;
    if (end > c->next + 64) {
        r->overruns++;
        return;
    }
    for (uint32_t f = in->first_frame; f < end; f++) {
        if (f < c->next && f + RELAY_HISTORY > c->next &&
            c->keys[f % RELAY_HISTORY] != in->keys[f - in->first_frame]) {
            r->contradictions++;
            return;
        }
    }
    for (uint32_t f = c->next; f < end; f++)
        c->keys[f % RELAY_HISTORY] = in->keys[f - in->first_frame];
    if (end > c->next)
        c->next = end;
    kn_msg fwd = *m;
    for (int i = 0; i < KN_SLOTS; i++)
        if (i != s && r->c[i].present)
            send_to(r, i, &fwd);
}

static void compare_checks(relay *r)
{
    uint8_t live = 0;
    for (int i = 0; i < KN_SLOTS; i++)
        if (r->c[i].present)
            live |= (uint8_t)(1u << i);
    for (int k = 0; k < RELAY_CHECKS; k++) {
        uint8_t mask = r->checks[k].mask;
        if (!mask || !live || (mask & live) != live)
            continue;
        int same = 1;
        uint64_t h = 0;
        for (int i = 0, first = 1; i < KN_SLOTS; i++) {
            if (!(mask >> i & 1))
                continue;
            if (!first && r->checks[k].hash[i] != h)
                same = 0;
            h = r->checks[k].hash[i];
            first = 0;
        }
        r->checks_compared++;
        if (!same) {
            r->desyncs++;
            if (!r->desync_left && r->desyncs == 1) {
                kn_msg d = new_msg(KN_DESYNC);
                d.u.desync.game_id = r->game_id;
                d.u.desync.frame = r->checks[k].frame;
                d.u.desync.present_mask = mask;
                memcpy(d.u.desync.hash, r->checks[k].hash, sizeof d.u.desync.hash);
                r->desync_msg = d;
                r->desync_left = 10;
            }
        }
        r->checks[k].mask = 0;
    }
}

static void on_checksum(relay *r, int s, const kn_msg *m)
{
    if (r->state != KN_LOBBY_IN_GAME || m->u.checksum.game_id != r->game_id)
        return;
    unsigned k = m->u.checksum.frame / 60 % RELAY_CHECKS;
    if (r->checks[k].frame != m->u.checksum.frame)
        r->checks[k].mask = 0;
    r->checks[k].frame = m->u.checksum.frame;
    r->checks[k].mask |= (uint8_t)(1u << s);
    r->checks[k].hash[s] = m->u.checksum.hash;
    compare_checks(r);
}

static void try_start(relay *r)
{
    if (r->state != KN_LOBBY_SENDING || !r->save_complete)
        return;
    uint8_t mask = 0;
    for (int i = 0; i < KN_SLOTS; i++) {
        if (r->c[i].present && !r->c[i].loaded)
            return;
        if (r->c[i].present)
            mask |= (uint8_t)(1u << i);
        r->c[i].dead = 0;
        r->c[i].next = 0;
        r->c[i].start_acked = 0;
        r->c[i].drop_acked = 0;
    }
    r->state = KN_LOBBY_IN_GAME;
    r->player_mask = mask;
    r->game_id = (uint32_t)rnd(&r->rng);
    r->seed = (uint32_t)rnd(&r->rng);
    r->desync_left = 0;
    memset(r->checks, 0, sizeof r->checks);
}

void relay_recv(relay *r, uint64_t addr, const uint8_t *data, size_t len, uint32_t now)
{
    kn_msg m;
    kn_err err = kn_decode(&m, data, len);
    if ((err == KN_OK || err == KN_ERR_VERSION) && m.type == KN_HELLO) {
        on_hello(r, addr, &m, err, now);
        return;
    }
    if (err != KN_OK) {
        r->bad_packets++;
        return;
    }
    if (m.slot >= KN_SLOTS || !r->c[m.slot].present || r->c[m.slot].token != m.token)
        return;
    int s = m.slot;
    relay_client *c = &r->c[s];
    c->addr = addr;
    c->last_rx = now;
    switch (m.type) {
    case KN_PING: {
        kn_msg p = new_msg(KN_PONG);
        p.u.ping.stamp = m.u.ping.stamp;
        send_to(r, s, &p);
        break;
    }
    case KN_START_REQ:
        if (r->state == KN_LOBBY_WAITING && s == leader(r) && count_present(r) >= 2) {
            clear_transfer(r);
            r->state = KN_LOBBY_SENDING;
            r->uploader = s;
            r->save_len = m.u.start_req.save_len;
            r->save_crc = m.u.start_req.save_crc32;
            send_lobby(r, now);
        }
        break;
    case KN_SAVE_CHUNK: {
        if (r->state != KN_LOBBY_SENDING || s != r->uploader || m.u.chunk.save_crc32 != r->save_crc ||
            m.u.chunk.save_len != r->save_len)
            break;
        unsigned i = m.u.chunk.index;
        memcpy(r->save + i * KN_CHUNK_SIZE, m.u.chunk.data, m.u.chunk.data_len);
        r->save_bitmap[i / 8] |= (uint8_t)(1u << i % 8);
        r->upload_ack_due = 1;
        int full = 1;
        for (unsigned k = 0; k < m.u.chunk.count; k++)
            full &= r->save_bitmap[k / 8] >> (k % 8) & 1;
        if (full && !r->save_complete) {
            CHECK(kn_crc32(r->save, r->save_len) == r->save_crc);
            r->save_complete = 1;
            c->loaded = 1;
            send_lobby(r, now);
        }
        break;
    }
    case KN_SAVE_ACK: {
        if (r->state != KN_LOBBY_SENDING || !r->save_complete || s == r->uploader ||
            m.u.save_ack.save_crc32 != r->save_crc)
            break;
        int full = 1;
        for (unsigned k = 0; k < KN_BITMAP_SIZE; k++)
            c->bitmap[k] |= m.u.save_ack.bitmap[k];
        for (unsigned k = 0; k < kn_chunk_count(r->save_len); k++)
            full &= c->bitmap[k / 8] >> (k % 8) & 1;
        if (full && !c->loaded) {
            c->loaded = 1;
            send_lobby(r, now);
        }
        break;
    }
    case KN_START_ACK:
        if (m.u.start_ack.game_id == r->game_id)
            c->start_acked = 1;
        break;
    case KN_INPUT:
        on_input(r, s, &m);
        break;
    case KN_DROP_ACK:
        if (m.u.drop_ack.game_id == r->game_id)
            c->drop_acked |= (uint8_t)(1u << m.u.drop_ack.slot);
        break;
    case KN_CHECKSUM:
        on_checksum(r, s, &m);
        break;
    case KN_BYE:
        remove_client(r, s, now);
        break;
    }
}

void relay_update(relay *r, uint32_t now)
{
    for (int i = 0; i < KN_SLOTS; i++)
        if (r->c[i].present && now - r->c[i].last_rx >= 5000) {
            kn_msg b = new_msg(KN_BYE);
            b.u.bye.reason = KN_BYE_TIMED_OUT;
            for (int k = 0; k < 3; k++)
                send_to(r, i, &b);
            remove_client(r, i, now);
        }
    if (now - r->last_lobby >= 250 && count_present(r))
        send_lobby(r, now);
    if (now - r->last_ping >= 1000) {
        for (int i = 0; i < KN_SLOTS; i++) {
            kn_msg p = new_msg(KN_PING);
            p.u.ping.stamp = now;
            if (r->c[i].present)
                send_to(r, i, &p);
        }
        r->last_ping = now;
    }
    if (r->state == KN_LOBBY_SENDING) {
        if (r->upload_ack_due && r->c[r->uploader].present) {
            kn_msg a = new_msg(KN_SAVE_ACK);
            a.u.save_ack.save_crc32 = r->save_crc;
            memcpy(a.u.save_ack.bitmap, r->save_bitmap, KN_BITMAP_SIZE);
            send_to(r, r->uploader, &a);
            r->upload_ack_due = 0;
        }
        for (int i = 0; i < KN_SLOTS && r->save_complete; i++) {
            relay_client *c = &r->c[i];
            int burst = 2;
            if (!c->present || c->loaded)
                continue;
            for (unsigned k = 0; k < kn_chunk_count(r->save_len) && burst; k++) {
                if ((c->bitmap[k / 8] >> (k % 8) & 1) || (c->sent_at[k] && now - c->sent_at[k] < 500))
                    continue;
                kn_msg m = new_msg(KN_SAVE_CHUNK);
                m.u.chunk.save_crc32 = r->save_crc;
                m.u.chunk.save_len = r->save_len;
                m.u.chunk.index = (uint16_t)k;
                m.u.chunk.count = (uint16_t)kn_chunk_count(r->save_len);
                m.u.chunk.data_len = (uint16_t)kn_chunk_len(r->save_len, k);
                m.u.chunk.data = r->save + k * KN_CHUNK_SIZE;
                send_to(r, i, &m);
                c->sent_at[k] = now ? now : 1;
                burst--;
            }
        }
        try_start(r);
        if (r->state == KN_LOBBY_IN_GAME) {
            send_lobby(r, now);
            r->last_repeat = now - 100;
        }
    }
    if (r->state == KN_LOBBY_IN_GAME && now - r->last_repeat >= 100) {
        r->last_repeat = now;
        if (r->desync_left) {
            r->desync_left--;
            for (int i = 0; i < KN_SLOTS; i++)
                if (r->c[i].present)
                    send_to(r, i, &r->desync_msg);
        }
        for (int i = 0; i < KN_SLOTS; i++) {
            if (!r->c[i].present)
                continue;
            if (!r->c[i].start_acked) {
                kn_msg m = new_msg(KN_START);
                m.u.start.game_id = r->game_id;
                m.u.start.seed = r->seed;
                m.u.start.player_mask = r->player_mask;
                m.u.start.save_crc32 = r->save_crc;
                send_to(r, i, &m);
            }
            for (int s = 0; s < KN_SLOTS; s++)
                if (r->c[s].dead && !(r->c[i].drop_acked >> s & 1))
                    send_drop(r, i, s);
        }
    }
}

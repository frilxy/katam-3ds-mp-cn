#include "session.h"

#include <string.h>

enum {
    REPEAT_EVERY_MAX = 6,    /* ticks between repeats without news */
    SEND_EVERY_MAX = 12,
    WINDOW = 15,            /* ticks */
    STALLS = 3,             /* stalled ticks in a window that count as trouble */
    SLOW_MS = 100,          /* a round trip this much above the best one: a queue on the way */
    CALM = 4,               /* windows without trouble before sending more often again... */
    CALM_MAX = 128,         /* ...and at most, after attempts that failed */
    CALM_AGAIN = 20,        /* trouble within so many windows after sending more was caused by that */
    NEW_ROUTE = 40,         /* windows of sending less without effect: the way is just longer now */
    SAME_ANSWERS = 4,       /* the same, much sooner, if so many round trips in a row... */
    SAME_MS = 40            /* ...differ by less than this. A queue would grow or shrink */
};

static int on_event(void *user, const kn_event *ev)
{
    kn_session *s = user;
    switch (ev->type) {
    case KN_EV_START: {
        kn_rb_config rc;
        memset(&rc, 0, sizeof rc);
        rc.local_slot = ev->u.start.my_slot;
        rc.player_mask = ev->u.start.player_mask;
        rc.max_rollback = s->cfg.max_rollback;
        memcpy(rc.peer_rollback, ev->u.start.max_rollback, sizeof rc.peer_rollback);
        rc.save_interval = s->cfg.save_interval;
        rc.pace = s->cfg.pace;
        rc.cb = s->cfg.game;
        rc.trace = s->cfg.trace;
        rc.trace_user = s->cfg.trace_user;
        if (kn_rb_init(&s->rb, &rc) != 0)
            return -1;
        int least = rc.max_rollback ? rc.max_rollback : KN_RB_DEFAULT_ROLLBACK;
        for (int i = 0; i < KN_SLOTS; i++)
            if ((rc.player_mask >> i & 1) && rc.peer_rollback[i] && rc.peer_rollback[i] < least)
                least = rc.peer_rollback[i];
        s->least_delay = -1;
        s->send_every = 1;
        s->calm_needed = CALM;
        s->send_every_max = least < 4 ? 1 : least > SEND_EVERY_MAX ? SEND_EVERY_MAX : (unsigned)least;
        return s->cfg.start(s->cfg.game.user, ev->u.start.save, ev->u.start.save_len,
                            ev->u.start.seed, rc.local_slot, rc.player_mask);
    }
    case KN_EV_INPUT:
        if (kn_rb_remote_input(&s->rb, ev->u.input.slot, ev->u.input.msg) != 0)
            s->bad_inputs++;
        return 0;
    case KN_EV_DROP:
        return kn_rb_drop(&s->rb, ev->u.drop);
    case KN_EV_DESYNC:
        if (s->cfg.trace) {
            kn_trace t = { .type = KN_TR_DESYNC, .local_frame = s->rb.frame,
                           .frame = ev->u.desync->frame, .cpu_mask = ev->u.desync->present_mask };
            s->cfg.trace(s->cfg.trace_user, &t);
        }
        break;
    }
    return 0;
}

int kn_session_init(kn_session *s, const kn_session_config *cfg, const kn_client_config *net)
{
    memset(s, 0, sizeof *s);
    s->cfg = *cfg;
    kn_client_config cc = *net;
    cc.event = on_event;
    cc.event_user = s;
    uint8_t limit = cfg->max_rollback ? cfg->max_rollback : KN_RB_DEFAULT_ROLLBACK;
    cc.max_rollback = cfg->told_rollback ? cfg->told_rollback : limit;
    if (!cfg->start || cc.max_rollback > limit)
        return -1;
    return kn_client_init(&s->client, &cc);
}

void kn_session_recv(kn_session *s, const uint8_t *data, size_t len, uint32_t now)
{
    kn_client_recv(&s->client, data, len, now);
}

/* Slow links
 *
 * If our link carries fewer packets than we send, they wait in a queue on the way, and all consoles
 * soon wait for inputs that are seconds old. Two things keep that queue short. The server does the
 * same for the way back.
 *
 * 1. A waiting console has nothing new to say. It repeats its last INPUT, because that may have been
 *    lost, but less and less often. At the full rate the repeats alone would keep the queue full, and
 *    the game would stand still long after the link has recovered.
 * 2. If we wait and our round trip to the server has grown as well, one INPUT leaves only every few
 *    ticks. It holds all inputs since the last one, so nothing is missing, the others just guess for
 *    longer. When the round trip is normal again, so is the rate. If that brings the queue back at
 *    once, the next attempt waits twice as long.
 *
 * A route can also become longer without any queue. Then sending less only costs speed. The round
 * trips tell: they stay the same, while those through a queue change with what we send.
 *
 * Without stalls every tick sends its INPUT at once. Only the sending depends on the round trip,
 * never the simulation, the pacing or the rollback limit. */
static int input_due(kn_session *s, const kn_input_msg *in)
{
    uint32_t end = in->first_frame + in->count;
    unsigned every = s->send_every;
    s->sent_ago++;
    if (end != s->sent_end || memcmp(in->ack, s->sent_ack, sizeof in->ack) != 0) {
        s->sent_copies = 0;
    } else {
        unsigned wait = 1 + s->sent_copies / 4;
        if (wait > REPEAT_EVERY_MAX)
            wait = REPEAT_EVERY_MAX;
        if (wait > every)
            every = wait;
    }
    if (s->sent_ago < every) {
        s->left_out++;
        return 0;
    }
    s->sent_end = end;
    memcpy(s->sent_ack, in->ack, sizeof s->sent_ack);
    s->sent_copies++;
    s->sent_ago = 0;
    return 1;
}

static void watch_link(kn_session *s, int stalled)
{
    s->stalled += (unsigned)stalled;
    if (++s->ticks < WINDOW)
        return;
    if ((s->send_every < s->send_every_max && (s->stalled || s->send_every > 1)) ||
        (s->slow_for && s->slow_for <= 2 * SAME_ANSWERS))       /* no longer: PINGs take up room too */
        kn_client_ping_soon(&s->client);
    int trouble = s->stalled >= STALLS, delay = kn_client_delay_ms(&s->client);
    s->ticks = s->stalled = 0;
    if (delay < 0)
        return;
    if (s->least_delay < 0 || delay < s->least_delay)
        s->least_delay = delay;
    int slow = delay > s->least_delay + SLOW_MS;
    s->slow_for = slow && s->send_every == s->send_every_max ? s->slow_for + 1 : 0;
    if (!s->slow_for) {
        s->same = 0;
    } else if (s->client.pongs != s->pongs_seen) {
        if (!s->same || delay < s->same_least)
            s->same_least = delay;
        if (!s->same || delay > s->same_most)
            s->same_most = delay;
        s->same = s->same_most - s->same_least < SAME_MS ? s->same + 1 : 0;
    }
    s->pongs_seen = s->client.pongs;
    if (s->same >= SAME_ANSWERS) {
        s->slow_for = s->same = 0;
        s->least_delay = s->same_least;
        s->send_every = 1;      /* at once: there is no queue that could come back */
        s->calm_for = 1;
        slow = 0;
    } else if (s->slow_for >= NEW_ROUTE) {
        s->slow_for = 0;
        s->least_delay = delay;
        slow = 0;
    }
    if (slow && trouble) {
        if (s->send_every < s->send_every_max) {
            if (s->send_every == 1 && s->calm_for && s->calm_for < CALM_AGAIN && s->calm_needed < CALM_MAX)
                s->calm_needed *= 2;
            s->send_every = 2 * s->send_every < s->send_every_max ? 2 * s->send_every : s->send_every_max;
        }
        s->calm_for = 0;
    } else if (!slow) {
        if (s->calm_for < CALM_MAX)
            s->calm_for++;
        if (s->send_every > 1 && s->calm_for >= s->calm_needed) {
            s->send_every /= 2;
            s->calm_for = s->send_every > 1 ? 0 : 1;
        } else if (s->send_every == 1 && s->calm_for >= CALM_AGAIN) {
            s->calm_needed = CALM;
        }
    }
}

kn_frame_result kn_session_frame(kn_session *s, uint32_t now, const uint16_t *keys)
{
    kn_client_update(&s->client, now);
    if (s->client.state != KN_PLAYING)
        return KN_FRAME_IDLE;

    int advance = kn_rb_begin(&s->rb, keys);
    watch_link(s, keys && !advance);
    kn_input_msg in;
    if (kn_rb_fill_input(&s->rb, &in) && input_due(s, &in))
        kn_client_send_input(&s->client, &in);
    kn_rb_run(&s->rb);

    uint32_t frame;
    uint64_t hash;
    while (kn_rb_pop_checksum(&s->rb, &frame, &hash))
        kn_client_send_checksum(&s->client, frame, hash);
    return advance ? KN_FRAME_ADVANCED : keys ? KN_FRAME_STALLED : KN_FRAME_HELD;
}

kn_link_info kn_session_link(const kn_session *s)
{
    const kn_rollback *rb = &s->rb;
    kn_link_info out = { .waits_for = -1, .unconfirmed_by = -1, .delay_ms = kn_client_delay_ms(&s->client),
                         .send_every = s->send_every, .left_out = s->left_out };
    for (int i = 0; i < KN_SLOTS; i++) {
        if (i == rb->cfg.local_slot || !(rb->live_mask >> i & 1))
            continue;
        uint32_t behind = rb->frame > rb->next[i] ? rb->frame - rb->next[i] : 0;
        uint32_t open = rb->next[rb->cfg.local_slot] - rb->peer_ack[i];
        if (out.waits_for < 0 || behind > out.behind) {
            out.waits_for = i;
            out.behind = behind;
        }
        if (out.unconfirmed_by < 0 || open > out.unconfirmed) {
            out.unconfirmed_by = i;
            out.unconfirmed = open;
        }
    }
    return out;
}

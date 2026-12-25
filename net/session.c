#include "session.h"

#include <string.h>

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
        rc.save_interval = s->cfg.save_interval;
        rc.pace = s->cfg.pace;
        rc.cb = s->cfg.game;
        rc.trace = s->cfg.trace;
        rc.trace_user = s->cfg.trace_user;
        if (kn_rb_init(&s->rb, &rc) != 0)
            return -1;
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
    if (!cfg->start)
        return -1;
    return kn_client_init(&s->client, &cc);
}

void kn_session_recv(kn_session *s, const uint8_t *data, size_t len, uint32_t now)
{
    kn_client_recv(&s->client, data, len, now);
}

kn_frame_result kn_session_frame(kn_session *s, uint32_t now, const uint16_t *keys)
{
    kn_client_update(&s->client, now);
    if (s->client.state != KN_PLAYING)
        return KN_FRAME_IDLE;

    int advance = kn_rb_begin(&s->rb, keys);
    kn_input_msg in;
    if (kn_rb_fill_input(&s->rb, &in))
        kn_client_send_input(&s->client, &in);
    kn_rb_run(&s->rb);

    uint32_t frame;
    uint64_t hash;
    while (kn_rb_pop_checksum(&s->rb, &frame, &hash))
        kn_client_send_checksum(&s->client, frame, hash);
    return advance ? KN_FRAME_ADVANCED : keys ? KN_FRAME_STALLED : KN_FRAME_HELD;
}

/* Glue: one client plus one rollback session. This is what the game uses.
 *
 * Every displayed frame:
 *     while ((n = net.recv(net.self, buf, sizeof buf)) > 0)      (transport.h)
 *         kn_session_recv(&s, buf, n, now);
 *     read the buttons, as late as possible
 *     kn_session_frame(&s, now, &keys);
 * The input packet leaves before the frame is simulated. */
#ifndef KN_SESSION_H
#define KN_SESSION_H

#include "client.h"
#include "rollback.h"

typedef enum {
    KN_FRAME_IDLE,          /* not playing: lobby, transfer or finished */
    KN_FRAME_ADVANCED,      /* one new frame ran */
    KN_FRAME_STALLED,       /* waiting for a remote player's input */
    KN_FRAME_HELD           /* keys was NULL */
} kn_frame_result;

typedef struct {
    kn_rb_callbacks game;
    /* Load the save and seed, put the game at frame 0. Return nonzero on failure. */
    int (*start)(void *user, const uint8_t *save, uint32_t save_len, uint32_t seed,
                 uint8_t my_slot, uint8_t player_mask);
    uint8_t max_rollback, save_interval;    /* 0 = defaults */
    uint8_t told_rollback;      /* the limit that the others plan with, 0 = max_rollback, else at most that. If it
                                 * is lower, a console with a higher limit still runs ahead of us as if we
                                 * could go back no further. Used for pacing and slow links only */
    kn_pace_mode pace;
    kn_trace_fn trace;          /* optional, see rollback.h */
    void *trace_user;
} kn_session_config;

typedef struct {
    kn_session_config cfg;
    kn_client client;
    kn_rollback rb;
    uint32_t bad_inputs;                    /* unusable INPUT packets, should stay 0 */
    /* The last INPUT sent: what it said, how often it went out, ticks since then. */
    uint32_t sent_end, sent_ack[KN_SLOTS];
    unsigned sent_copies, sent_ago;
    /* While our link is slow: one INPUT every so many ticks, normally 1. See session.c. */
    unsigned send_every, send_every_max;
    unsigned ticks, stalled;                /* ticks and stalled ticks of the current window */
    unsigned slow_for, calm_for, calm_needed;   /* windows */
    unsigned same;                          /* round trips in a row that were nearly the same, */
    int same_least, same_most;              /* all between these two */
    uint32_t pongs_seen;
    int least_delay;                        /* best round trip to the server, -1 = none */
    uint32_t left_out;                      /* INPUTs not sent, for the log */
} kn_session;

/* Where the game waits, for the log. */
typedef struct {
    int waits_for;              /* slot whose inputs are the oldest, -1 = nobody */
    uint32_t behind;            /* frames we ran without that player's inputs */
    int unconfirmed_by;         /* slot that confirmed the fewest of our inputs, -1 = nobody */
    uint32_t unconfirmed;       /* our inputs that this player has not confirmed */
    int delay_ms;               /* last round trip to the server as measured, -1 = unknown */
    unsigned send_every;        /* 1 = normal, more: our link is slow */
    uint32_t left_out;          /* INPUTs not sent so far, repeats included */
} kn_link_info;

kn_link_info kn_session_link(const kn_session *s);

/* net->event, event_user and max_rollback are ignored: the session sets them.
 * -1 also if told_rollback is above max_rollback. */
int kn_session_init(kn_session *s, const kn_session_config *cfg, const kn_client_config *net);
void kn_session_recv(kn_session *s, const uint8_t *data, size_t len, uint32_t now_ms);
kn_frame_result kn_session_frame(kn_session *s, uint32_t now_ms, const uint16_t *keys);

#endif

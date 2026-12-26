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
    kn_pace_mode pace;
    kn_trace_fn trace;          /* optional, see rollback.h */
    void *trace_user;
} kn_session_config;

typedef struct {
    kn_session_config cfg;
    kn_client client;
    kn_rollback rb;
    uint32_t bad_inputs;                    /* unusable INPUT packets, should stay 0 */
} kn_session;

/* net->event and net->event_user are ignored; the session handles events. */
int kn_session_init(kn_session *s, const kn_session_config *cfg, const kn_client_config *net);
void kn_session_recv(kn_session *s, const uint8_t *data, size_t len, uint32_t now_ms);
kn_frame_result kn_session_frame(kn_session *s, uint32_t now_ms, const uint16_t *keys);

#endif

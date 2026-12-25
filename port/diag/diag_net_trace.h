/* Connects the rollback session's trace (net/rollback.h) to diag:
 *     session_config.trace = diag_net_trace;
 * Covers inputs, remote inputs, stalls, rollbacks, CPU switches and desync reports. HASH is left
 * out: call diag_hash yourself, with the per-region hashes. */
#ifndef KATAM_DIAG_NET_TRACE_H
#define KATAM_DIAG_NET_TRACE_H
#include "diag.h"
#include "../../net/rollback.h"

static inline void diag_net_trace(void *user, const kn_trace *ev)
{
    (void)user;
    switch (ev->type) {
    case KN_TR_REMOTE:
        diag_remote_input(ev->local_frame, ev->slot, ev->frame, ev->keys[0]);
        break;
    case KN_TR_CPU_SWITCH:
        diag_step(DIAG_S_CPU, ev->local_frame, ev->frame, ev->slot);
        diag_event(DIAG_E_CPU_SWITCH, ev->slot, (int32_t)ev->frame, 0);
        break;
    case KN_TR_STALL:
        diag_step(DIAG_S_STALL, ev->local_frame, ev->frame, ev->value);
        diag_count(DIAG_C_STALL, 1);
        break;
    case KN_TR_HOLD:
        diag_step(DIAG_S_HOLD, ev->local_frame, ev->frame, ev->value);
        break;
    case KN_TR_ROLLBACK:
        diag_step(DIAG_S_ROLLBACK, ev->local_frame, ev->frame, ev->value);
        diag_count(DIAG_C_ROLLBACK_DEPTH, ev->value);
        diag_count(DIAG_C_REPLAYED, ev->value);
        break;
    case KN_TR_FRAME:
        diag_input(ev->frame, ev->keys, ev->cpu_mask);
        diag_count(DIAG_C_PACING_US, (int32_t)((int64_t)ev->value * 16743 / 1000000));
        break;
    case KN_TR_DESYNC:
        diag_event(DIAG_E_DESYNC, (int32_t)ev->frame, ev->cpu_mask, 0);
        break;
    case KN_TR_HASH:
        break;
    }
}
#endif

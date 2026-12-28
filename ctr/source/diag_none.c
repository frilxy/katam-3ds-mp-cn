// Stand-in for port/diag: only feeds the log on the bottom screen.
#include "diag.h"
#include "logring.h"

void diag_frame_begin(uint32_t frame) { (void)frame; }
void diag_frame_end(void) {}
void diag_timer_start(enum diag_timer t) { (void)t; }
void diag_timer_stop(enum diag_timer t) { (void)t; }
void diag_count(enum diag_counter c, int32_t value) { (void)c, (void)value; }
void diag_input(uint32_t frame, const uint16_t keys[4], uint8_t cpu_mask) { (void)frame, (void)keys, (void)cpu_mask; }
void diag_remote_input(uint32_t local_frame, uint8_t slot, uint32_t frame, uint16_t keys) {
    (void)local_frame, (void)slot, (void)frame, (void)keys;
}
void diag_hash(uint32_t frame, uint64_t total, const uint32_t *regions, int region_count) {
    (void)frame, (void)total, (void)regions, (void)region_count;
}
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) { log_event(e, a, b, text); }
void diag_step(enum diag_step kind, uint32_t local_frame, uint32_t frame, int32_t value) {
    (void)kind, (void)local_frame, (void)frame, (void)value;
}
int diag_report_status(void) { return DIAG_REPORT_NONE; }
void diag_report(const char *reason) { (void)reason, log_event(DIAG_E_REPORT, 0, 0, "asked for; this build cannot save one"); }
int diag_init(const struct diag_config *config) { return (void)config, 0; }
void diag_shutdown(void) {}
void diag_session_start(const struct diag_session *session) { (void)session; }
void diag_session_end(const char *reason) { (void)reason; }
void diag_pause(int on) { (void)on; }
void diag_thread_done(void) {}
void diag_free_memory(uint32_t kb) { (void)kb; }
int diag_ready(void) { return 1; }
int diag_last_run_failed(void) { return 0; }

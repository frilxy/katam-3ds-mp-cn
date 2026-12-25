// Stand-in for port/diag: records nothing.
#include "diag.h"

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
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) { (void)e, (void)a, (void)b, (void)text; }
void diag_report(const char *reason) { (void)reason; }

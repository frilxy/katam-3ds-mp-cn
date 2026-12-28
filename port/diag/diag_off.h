/* Included by diag.h when DIAG_DISABLED is defined. Nothing here produces code. */
#define DIAG_OFF_ static __inline__ __attribute__((unused, always_inline))
DIAG_OFF_ void diag_frame_begin(uint32_t f) { (void)f; }
DIAG_OFF_ void diag_frame_end(void) {}
DIAG_OFF_ void diag_timer_start(enum diag_timer t) { (void)t; }
DIAG_OFF_ void diag_timer_stop(enum diag_timer t) { (void)t; }
DIAG_OFF_ void diag_count(enum diag_counter c, int32_t v) { (void)c; (void)v; }
DIAG_OFF_ void diag_input(uint32_t f, const uint16_t k[4], uint8_t m) { (void)f; (void)k; (void)m; }
DIAG_OFF_ void diag_remote_input(uint32_t l, uint8_t s, uint32_t f, uint16_t k)
{ (void)l; (void)s; (void)f; (void)k; }
DIAG_OFF_ void diag_hash(uint32_t f, uint64_t t, const uint32_t *r, int n)
{ (void)f; (void)t; (void)r; (void)n; }
DIAG_OFF_ void diag_event(enum diag_event e, int32_t a, int32_t b, const char *t)
{ (void)e; (void)a; (void)b; (void)t; }
DIAG_OFF_ void diag_report(const char *r) { (void)r; }
DIAG_OFF_ int diag_init(const struct diag_config *c) { (void)c; return 0; }
DIAG_OFF_ int diag_ready(void) { return 1; }
DIAG_OFF_ void diag_session_start(const struct diag_session *s) { (void)s; }
DIAG_OFF_ void diag_session_end(const char *r) { (void)r; }
DIAG_OFF_ void diag_shutdown(void) {}
DIAG_OFF_ void diag_pause(int on) { (void)on; }
DIAG_OFF_ void diag_thread_done(void) {}
DIAG_OFF_ void diag_free_memory(uint32_t kb) { (void)kb; }
static inline void diag_second_stack(const void *b, uint32_t n) { (void)b; (void)n; }
DIAG_OFF_ void diag_step(enum diag_step k, uint32_t l, uint32_t f, int32_t v)
{ (void)k; (void)l; (void)f; (void)v; }
DIAG_OFF_ int diag_report_status(void) { return DIAG_REPORT_NONE; }
DIAG_OFF_ int diag_last_run_failed(void) { return 0; }
DIAG_OFF_ void diag_link_start(void) {}
DIAG_OFF_ void diag_link_stop(void) {}
DIAG_OFF_ int diag_link_stop_within(uint32_t ms) { (void)ms; return 1; }
DIAG_OFF_ int diag_link_status(void) { return DIAG_LINK_OFF; }
DIAG_OFF_ const char *diag_link_text(void) { return ""; }
DIAG_OFF_ int32_t diag_link_number(void) { return -1; }
DIAG_OFF_ void diag_link_answer(int32_t n, int y) { (void)n; (void)y; }
DIAG_OFF_ void diag_link_forget(void) {}
DIAG_OFF_ void diag_link_online(int y) { (void)y; }
#undef DIAG_OFF_

// Which edges of the game's code ran: one byte for each guard that the compiler put in. See cover.py.
#include <stdint.h>
extern uint32_t guardsBegin[] __asm__("__start___sancov_guards");
unsigned char gCover[0x80000];
__attribute__((used, export_name("CoverMap"))) unsigned char *CoverMap(void) { return gCover; }
__attribute__((used, export_name("CoverGuards"))) uint32_t *CoverGuards(void) { return guardsBegin; }
void __sanitizer_cov_trace_pc_guard_init(uint32_t *a, uint32_t *b) { (void)a; (void)b; }
void __sanitizer_cov_trace_pc_guard(uint32_t *g) { gCover[(uint32_t)(g - guardsBegin) & 0x7FFFF] = 1; }

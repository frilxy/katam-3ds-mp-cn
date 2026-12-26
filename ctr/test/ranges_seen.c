// Which bytes of the ROM the menu's pictures are made from.
//   ranges_seen ROM DIR OUT    writes them as lines "offset size". Built with -fsanitize=thread for the menu's own
//                              files, and with the functions below in place of that library: they see every read
//   ranges_check ROM DIR       built with -DRANGES_CHECK and ASan: a read outside the table in rom_ranges.c ends the program
#include "ranges_seen.h"
#include "../source/romread.h"
#include <stdlib.h>
#include <string.h>

static uint8_t *rom;
static size_t rom_size;

#ifdef RANGES_CHECK
#include <sanitizer/asan_interface.h>

static void keep(const RomPart *p) {
    for (int i = 0; i < p->count; i++) ASAN_UNPOISON_MEMORY_REGION(rom + p->range[i].at, p->range[i].size);
}
static void watch(void) {
    ASAN_POISON_MEMORY_REGION(rom, rom_size);
    keep(&rom_plan.part[0]);
}
static uint64_t no_clock(void) { return 0; }
static void no_nap(unsigned ms) { (void)ms; }
static int finish(char **arg) {
    ASAN_UNPOISON_MEMORY_REGION(rom, rom_size);
    puts("menu pictures: nothing is read outside the table");
    RomRead r = {.plan = &rom_plan, .clock_us = no_clock, .nap = no_nap, .to = calloc(1, rom_size)};
    if (rom_open(arg[1], &r) != ROM_OK) return 1;
    rom_read(&r), rom_hash(&r);
    bool ok = r.status == ROM_OK && r.stage == ROM_AT_SOUND && !r.other && !memcmp(r.to, rom, rom_size);
    puts(ok ? "the whole ROM, in that order: right" : "FAIL the ROM is not read right");
    return !ok;
}
#else
static uint8_t *seen;

static void note(const void *p, size_t n) {
    uintptr_t at = (uintptr_t)p - (uintptr_t)rom;
    if (seen && at < rom_size) memset(seen + at, 1, n < rom_size - at ? n : rom_size - at);
}
static void watch(void) { seen = calloc(1, rom_size); }
static int finish(char **arg) {
    FILE *f = fopen(arg[3], "w");
    if (!f) return 1;
    for (size_t i = 0; i < rom_size; i++) {
        size_t from = i;
        while (i < rom_size && seen[i]) i++;
        if (i > from) fprintf(f, "%zu %zu\n", from, i - from);
    }
    return fclose(f) != 0;
}

#define READ(n) void __tsan_read##n(void *p) { note(p, n); } void __tsan_unaligned_read##n(void *p) { note(p, n); } \
    void __tsan_read_write##n(void *p) { note(p, n); } void __tsan_unaligned_read_write##n(void *p) { note(p, n); } \
    void __tsan_write##n(void *p) { (void)p; } void __tsan_unaligned_write##n(void *p) { (void)p; }
READ(1) READ(2) READ(4) READ(8) READ(16)
void __tsan_init(void) {}
void __tsan_func_entry(void *p) { (void)p; }
void __tsan_func_exit(void) {}
void *__tsan_memcpy(void *a, const void *b, size_t n) { return note(b, n), memcpy(a, b, n); }
void *__tsan_memmove(void *a, const void *b, size_t n) { return note(b, n), memmove(a, b, n); }
void *__tsan_memset(void *a, int v, size_t n) { return memset(a, v, n); }
#endif

size_t ranges_rom(void *to, size_t size, size_t n, FILE *f) {
    size_t got = fread(to, size, n, f);
    if (size * n == ROM_SIZE_MAX) rom = to, rom_size = size * got, watch();
    return got;
}

int main(int n, char **arg) {
    int result = n < 3 ? 2 : ranges_menu(3, arg);
    if (result == 2 || rom_size != ROM_SIZE_MAX) return puts("the menu did not draw with this ROM"), 1;
    if (result) puts("(the menu's own test has failed: see ui_test)");
    return finish(arg);
}

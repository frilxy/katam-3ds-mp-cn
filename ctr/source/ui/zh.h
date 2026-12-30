#pragma once
#include <stddef.h>
#include <stdint.h>

const uint16_t *zh_lookup(unsigned code);

// Reject ASCII inline, but keep only one copy of the glyphs for the whole program.
static inline const uint16_t *zh_columns(const char *s, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    if (n < 3 || p[0] < 0xe3 || p[0] > 0xef || (p[1] & 0xc0) != 0x80 || (p[2] & 0xc0) != 0x80) return NULL;
    unsigned code = ((p[0] & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    return zh_lookup(code);
}

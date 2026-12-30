#pragma once
#include <stddef.h>
#include <stdint.h>

// The menu subset contains only three-byte UTF-8 characters. Never read beyond a byte-limited label.
static inline const uint16_t *zh_columns(const char *s, size_t n) {
    static const struct { uint16_t code, col[12]; } table[] = {
#include "zh.inc"
    };
    const unsigned char *p = (const unsigned char *)s;
    if (n < 3 || p[0] < 0xe3 || p[0] > 0xef || (p[1] & 0xc0) != 0x80 || (p[2] & 0xc0) != 0x80) return NULL;
    unsigned code = ((p[0] & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    size_t lo = 0, hi = sizeof table / sizeof *table;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (table[mid].code == code) return table[mid].col;
        if (table[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

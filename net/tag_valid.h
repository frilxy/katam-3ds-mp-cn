// Nametag rules shared by the console menu and the network code. A tag is at
// most 12 bytes of UTF-8: the ASCII set from the original game, or CJK Unified
// Ideographs that the bundled 12px font can draw.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "tag_han.h"

enum {
    TAG_CHECK_OK = 0,
    TAG_CHECK_EMPTY,
    TAG_CHECK_LONG,
    TAG_CHECK_SPACE,
    TAG_CHECK_CHAR,
    TAG_CHECK_HAN,
};

static inline int tag_check(const char *s, size_t len) {
    if (len == 0) return TAG_CHECK_EMPTY;
    if (len > 12) return TAG_CHECK_LONG;
    if (s[0] == ' ' || s[len - 1] == ' ') return TAG_CHECK_SPACE;
    for (size_t i = 0; i < len;) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                            c == ' ' || c == '-' || c == '_' || c == '.';
            if (!ok) return TAG_CHECK_CHAR;
            i++;
            continue;
        }
        if (i + 2 >= len) return TAG_CHECK_CHAR;
        const unsigned char a = (unsigned char)s[i + 1], b = (unsigned char)s[i + 2];
        if ((c & 0xf0) != 0xe0 || (a & 0xc0) != 0x80 || (b & 0xc0) != 0x80) return TAG_CHECK_CHAR;
        const unsigned cp = (unsigned)(c & 0x0f) << 12 | (unsigned)(a & 0x3f) << 6 | (unsigned)(b & 0x3f);
        if (cp < 0x4e00 || cp > 0x9fff) return TAG_CHECK_CHAR;
        if (!tag_han_supported(cp)) return TAG_CHECK_HAN;
        i += 3;
    }
    return TAG_CHECK_OK;
}

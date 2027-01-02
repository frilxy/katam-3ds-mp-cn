#include "zh.h"

const uint16_t *zh_lookup_size(unsigned code, int pixels) {
    static const struct { uint16_t code, col[12]; } table[] = {
#include "zh.inc"
    };
    static const uint16_t large[][16] = {
#include "zh16.inc"
    };
    _Static_assert(sizeof large / sizeof *large == sizeof table / sizeof *table, "regenerate zh16.inc");
    size_t lo = 0, hi = sizeof table / sizeof *table;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (table[mid].code == code) return pixels == 16 ? large[mid] : table[mid].col;
        if (table[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

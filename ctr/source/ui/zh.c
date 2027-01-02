#include "zh.h"

const uint16_t *zh_lookup(unsigned code) {
    static const struct { uint16_t code, col[12]; } table[] = {
#include "zh.inc"
    };
    size_t lo = 0, hi = sizeof table / sizeof *table;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (table[mid].code == code) return table[mid].col;
        if (table[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

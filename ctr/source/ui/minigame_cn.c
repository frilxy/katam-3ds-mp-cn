#include "minigame_cn.h"
#include "zh.h"
#include <string.h>

// One-based positions of the ink pixels, independent of palette and fade.
static unsigned pattern(const uint16_t *px, int stride, int w, int h, uint16_t ink) {
    unsigned sum = 0;
    for (int y = 0; y < h; y++, px += stride)
        for (int x = 0; x < w; x++)
            if (px[x] == ink) sum += (unsigned)(y * w + x + 1);
    return sum;
}

static void label(uint16_t *px, int stride, const char *s, uint16_t ink, uint16_t edge) {
    // Draw all outlines first, so adjacent characters cannot clip each other.
    for (int pass = ink == edge; pass <= 1; pass++) {
        for (size_t i = 0, n = strlen(s); i < n; i += 3) {
            const uint16_t *g = zh_columns(s + i, n - i);
            if (!g) continue;
            for (int x = 0; x < 12; x++)
                for (int y = 0; y < 12; y++) {
                    if (!(g[x] >> y & 1)) continue;
                    uint16_t *at = px + 4 * i + x + y * stride;
                    if (pass) *at = ink;
                    else at[-1] = at[1] = at[-stride] = at[stride] = edge;
                }
        }
    }
}

// Continue the surrounding background through each run of English ink. The
// button, target and reaction symbols lie outside these spans.
static void erase(uint16_t *px, int stride, int w, int h, uint16_t ink) {
    for (int y = 0; y < h; y++, px += stride)
        for (int x = 0; x < w; x++)
            if (px[x] == ink) px[x] = px[x - 1];
}

void minigame_cn_draw(const AppPicture *p) {
    bool wide = p->width == APP_WIDE_W && p->height == APP_WIDE_H;
    if (!wide && (p->width != 240 || p->height != 160)) return;
    int stride = p->stride;
    uint16_t *base = (uint16_t *)(uintptr_t)p->pixels + (wide ? 40 * stride + 80 : 0);
    // PlaceHowTo shifts the LEVEL sprites down another 16 pixels in wide mode.
    uint16_t *bar = base + (wide ? 160 : 144) * stride;
    static const int offsets[] = {13, 89, 163};
    if (bar[3 * stride + 14] == bar[3 * stride + 13]) return;
    for (int i = 0; i < 3; i++) {
        uint16_t *word = bar + 2 * stride + offsets[i];
        if (pattern(word, stride, 38, 13, word[stride + 1]) != 44309) return;
    }

    // This pixel belongs to the right-hand sentence on all three USA pages.
    uint16_t ink = base[123 * stride + 149];
    switch (pattern(base + 112 * stride, stride, 240, 32, ink)) {
    case 2963789: // Speed Eaters
        erase(base + 114 * stride + 19, stride, 52, 24, ink);
        erase(base + 123 * stride + 137, stride, 67, 13, ink);
        label(base + 124 * stride + 44, stride, "看到", ink, ink);
        label(base + 123 * stride + 167, stride, "马上按", ink, ink);
        break;
    case 3719893: // Crackity Hack
        erase(base + 118 * stride + 36, stride, 28, 9, ink);
        erase(base + 131 * stride + 28, stride, 63, 12, ink);
        erase(base + 118 * stride + 136, stride, 52, 9, ink);
        erase(base + 130 * stride + 158, stride, 48, 12, ink);
        label(base + 116 * stride + 53, stride, "按", ink, ink);
        label(base + 130 * stride + 54, stride, "蓄力", ink, ink);
        label(base + 115 * stride + 163, stride, "瞄准", ink, ink);
        label(base + 129 * stride + 180, stride, "再按", ink, ink);
        break;
    case 2738014: // Kirby Wave Ride
        erase(base + 124 * stride + 56, stride, 26, 12, ink);
        erase(base + 116 * stride + 141, stride, 77, 24, ink);
        label(base + 123 * stride + 57, stride, "跳跃", ink, ink);
        label(base + 115 * stride + 156, stride, "抓准时机", ink, ink);
        label(base + 128 * stride + 156, stride, "跳跃加速", ink, ink);
        break;
    default:
        return;
    }

    // Retain the original numerals, stars, cursor and selected palette.
    for (int i = 0; i < 3; i++) {
        uint16_t *word = bar + 2 * stride + offsets[i];
        uint16_t colour = word[stride + 1], edge = word[0];
        for (int y = 0; y < 13; y++)
            for (int x = 0; x < 38; x++) word[y * stride + x] = bar[0];
        label(word + 9, stride, "难度", colour, edge);
    }
}

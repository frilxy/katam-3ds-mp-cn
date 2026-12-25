#include "video_conv.h"
#include "app.h"

typedef uint32_t __attribute__((may_alias)) Pair; // two pixels

static inline uint32_t convert(uint32_t p) {
    return (p & 0x001F001F) << 11 | (p & 0x03E003E0) << 1 | (p & 0x7C007C00) >> 9 | 0x00010001;
}

static uint32_t z_order(uint32_t x, uint32_t y) {
    return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}

static uint16_t *texel(uint16_t *dst, uint32_t x, uint32_t y) {
    return dst + (y / 8 * (VTEX_SIZE / 8) + x / 8) * 64 + z_order(x % 8, y % 8);
}

void video_tile(const uint16_t *src, uint16_t *dst) {
    // Pixel offset in the source of each horizontal pair of a tile, in Z order.
    static const uint16_t pair[32] = {
#define R(y) (y) * APP_FB_W
#define Q(x, y) R(y) + (x), R((y) + 1) + (x)
#define B(x, y) Q(x, y), Q((x) + 2, y), Q(x, (y) + 2), Q((x) + 2, (y) + 2)
        B(0, 0), B(4, 0), B(0, 4), B(4, 4)
#undef B
#undef Q
#undef R
    };
    for (int ty = 0; ty < APP_FB_H / 8; ty++) {
        Pair *out = (Pair *)(void *)(dst + ty * VTEX_SIZE * 8);
        const uint16_t *in = src + ty * APP_FB_W * 8;
        for (int tx = 0; tx < APP_FB_W / 8; tx++, in += 8)
            for (int i = 0; i < 32; i++) *out++ = convert(*(const Pair *)(const void *)(in + pair[i]));
    }
    for (uint32_t y = 0; y < APP_FB_H; y++) *texel(dst, APP_FB_W, y) = *texel(dst, APP_FB_W - 1, y);
    for (uint32_t x = 0; x <= APP_FB_W; x++) *texel(dst, x, APP_FB_H) = *texel(dst, x, APP_FB_H - 1);
}

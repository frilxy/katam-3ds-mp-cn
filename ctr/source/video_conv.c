#include "video_conv.h"
#include "app.h"
#include "app_wide.h"
#include <string.h>

#define INLINE static inline __attribute__((always_inline))
typedef uint32_t __attribute__((may_alias)) Pair; // two pixels

INLINE Pair convert(const uint16_t *two) {
    uint32_t p;
    memcpy(&p, two, 4);
    return (p & 0x001F001F) << 11 | (p & 0x03E003E0) << 1 | (p & 0x7C007C00) >> 9 | 0x00010001;
}

// 4x4 pixels: in Z order these are eight pairs in a row.
INLINE void quarter(const uint16_t *a, int stride, Pair *out) {
    const uint16_t *b = a + stride, *c = b + stride, *d = c + stride;
    out[0] = convert(a), out[1] = convert(b), out[2] = convert(a + 2), out[3] = convert(b + 2);
    out[4] = convert(c), out[5] = convert(d), out[6] = convert(c + 2), out[7] = convert(d + 2);
}

// w and h are multiples of 8.
INLINE void tile(const uint16_t *src, int w, int h, int stride, uint16_t *dst, int dst_w) {
    for (int y = 0; y < h; y += 8, src += stride * 8, dst += dst_w * 8) {
        const uint16_t *in = src;
        Pair *out = (Pair *)(void *)dst;
        for (int x = 0; x < w; x += 8, in += 8, out += 32) {
            quarter(in, stride, out);
            quarter(in + 4, stride, out + 8);
            quarter(in + stride * 4, stride, out + 16);
            quarter(in + stride * 4 + 4, stride, out + 24);
        }
    }
}

static uint32_t z_order(uint32_t x, uint32_t y) {
    return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}

static uint16_t *texel(uint16_t *dst, uint32_t x, uint32_t y) {
    return dst + (y / 8 * (VTEX_SIZE / 8) + x / 8) * 64 + z_order(x % 8, y % 8);
}

void video_tile(const uint16_t *src, uint16_t *dst) {
    tile(src, APP_FB_W, APP_FB_H, APP_FB_W, dst, VTEX_SIZE);
    for (uint32_t y = 0; y < APP_FB_H; y++) *texel(dst, APP_FB_W, y) = *texel(dst, APP_FB_W - 1, y);
    for (uint32_t x = 0; x <= APP_FB_W; x++) *texel(dst, x, APP_FB_H) = *texel(dst, x, APP_FB_H - 1);
}

void video_tile_wide(const uint16_t *src, int w, int h, int stride, uint16_t *dst) {
    if (w == APP_WIDE_W && h == APP_WIDE_H) tile(src, APP_WIDE_W, APP_WIDE_H, stride, dst, VTEX_WIDE_W);
    else tile(src, (w + 7) & ~7, h, stride, dst, VTEX_WIDE_W);
}

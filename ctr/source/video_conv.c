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

#ifdef __arm__
// Four rows of each tile, n tiles next to each other: what quarter() does for the left and the right half of them,
// in the order that leaves no cycle empty. All addresses are whole words. The other half of a tile is left out.
void video_half_tiles(const uint16_t *src, int stride_bytes, uint16_t *out, int n);
__asm__(".pushsection .text.video_half_tiles, \"ax\", %progbits\n"
        ".arm\n.align 5\n.global video_half_tiles\n.type video_half_tiles, %function\nvideo_half_tiles:\n"
        "push {r4-r11, lr}\n"
        "mov r11, r2\n mov r12, r3, lsl #1\n"                              // two halves for each tile
        "add r2, r0, r1, lsl #1\n add r3, r2, r1\n add r1, r0, r1\n"      // the four rows
        "ldr r9, =0x001F001F\n ldr r10, =0x00010001\n"
        // Two pixels each: red and blue change places, everything moves up one bit, and alpha is 1.
        ".macro video_two a b\n"
        "eor r8, \\a, \\a, lsr #10\n eor lr, \\b, \\b, lsr #10\n and r8, r8, r9\n and lr, lr, r9\n"
        "eor \\a, \\a, r8\n eor \\b, \\b, lr\n eor \\a, \\a, r8, lsl #10\n eor \\b, \\b, lr, lsl #10\n"
        "orr \\a, r10, \\a, lsl #1\n orr \\b, r10, \\b, lsl #1\n"
        ".endm\n"
        "1: ldmia r0!, {r4, r6}\n ldmia r1!, {r5, r7}\n video_two r4 r6\n video_two r5 r7\n stmia r11!, {r4-r7}\n"
        "ldmia r2!, {r4, r6}\n ldmia r3!, {r5, r7}\n video_two r4 r6\n video_two r5 r7\n stmia r11!, {r4-r7}\n"
        "subs r12, r12, #1\n tst r12, #1\n addeq r11, r11, #64\n cmp r12, #0\n bne 1b\n"
        "pop {r4-r11, pc}\n"
        ".purgem video_two\n.ltorg\n.size video_half_tiles, .-video_half_tiles\n.popsection\n");
#endif

// w and h are multiples of 8.
INLINE void tile(const uint16_t *src, int w, int h, int stride, uint16_t *dst, int dst_w) {
#ifdef __arm__
    if (!(((uintptr_t)src | (uintptr_t)dst) & 3) && !(stride & 1) && w > 0) {
        for (int y = 0; y < h; y += 8, src += stride * 8, dst += dst_w * 8) {
            video_half_tiles(src, stride * 2, dst, w >> 3);
            video_half_tiles(src + stride * 4, stride * 2, dst + 32, w >> 3);
        }
        return;
    }
#endif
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

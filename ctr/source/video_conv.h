// Game pictures to PICA200 textures on the processor: RGBA5551, 8x8 tiles in Z order, first row at the start of memory.
// The app normally leaves this to the graphics chip (console/picture_gx.h) and comes here only without that, or if the chip does not answer.
#pragma once
#include <stdint.h>

#define VTEX_SIZE 256
#define VTEX_WIDE_W 512
#define VTEX_WIDE_H 256

// For pictures in BGR555, red low, which a library built with COLOURS=1 draws.
// 240x160 without gaps to a 256x256 texture. The last column and row are
// repeated once so that smoothing does not mix in black.
void video_tile(const uint16_t *src, uint16_t *dst);

// Up to 400x240 to a 512x256 texture. h is a multiple of 8; w is rounded up to one,
// so stride (in pixels) must leave room for that, also in the last row.
// Only the first VTEX_WIDE_BYTES of the texture are written.
#define VTEX_WIDE_BYTES (240u * VTEX_WIDE_W * 2)
void video_tile_wide(const uint16_t *src, int w, int h, int stride, uint16_t *dst);

// The same for pictures that are drawn in the texture's colours (APP_RGBX5551); their alpha bit may be 0 or 1. Always the
// full size, stride even, src aligned to 4 bytes.
void video_order(const uint16_t *src, int stride, uint16_t *dst);
void video_order_wide(const uint16_t *src, int stride, uint16_t *dst);

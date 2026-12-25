#pragma once
#include <stdint.h>

#define VTEX_SIZE 256

// 240x160 GBA picture (BGR555, 4-byte aligned) to a 256x256 PICA200 texture:
// RGBA5551, 8x8 tiles in Z order, first row at the start of memory. The last
// column and row are repeated once so that smoothing does not mix in black.
void video_tile(const uint16_t *src, uint16_t *dst);

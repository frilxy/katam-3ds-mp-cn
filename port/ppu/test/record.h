// One recorded game frame. Files of these hold game graphics from a ROM you supply: never publish them.
#pragma once
#include <stdint.h>
typedef struct {
    uint32_t number;
    uint16_t io[160][44]; // I/O registers 0x00 to 0x57 as each line saw them
    uint16_t pal[512], oam[512];
    uint8_t vram[0x18000];
} Record;

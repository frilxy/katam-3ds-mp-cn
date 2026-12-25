#pragma once
#include <stdint.h>

// 3DS button bits to one GBA key word. The low ten bits have the same order on
// both. The Circle Pad (bits 28-31) counts as the D-Pad. Opposite directions
// cancel, because the GBA's pad cannot press both and games may misbehave.
static inline uint16_t keys_to_gba(uint32_t held) {
    uint32_t k = (held | (held >> 28) << 4) & 0x3FF;
    if ((k & 0x30) == 0x30) k &= ~0x30u;
    if ((k & 0xC0) == 0xC0) k &= ~0xC0u;
    return (uint16_t)k;
}

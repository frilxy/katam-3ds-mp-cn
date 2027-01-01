#pragma once
#include <stdint.h>

#define GAME_BUTTONS 10 // of the GBA, in the order of its key word

// Which 3DS button stands for each button of the game: button[i] is the number of its bit. The result has the bits where
// keys_to_gba() looks for them. The Circle Pad stays what it is, so there is always a way to walk.
static inline uint32_t keys_chosen(uint32_t held, const uint8_t button[GAME_BUTTONS]) {
    uint32_t k = held & 0xF0000000u;
    for (int i = 0; i < GAME_BUTTONS; i++) k |= (held >> button[i] & 1) << i;
    return k;
}

// 3DS button bits to one GBA key word. The low ten bits have the same order on
// both. The Circle Pad (bits 28-31) counts as the D-Pad. Opposite directions
// cancel, because the GBA's pad cannot press both and games may misbehave.
static inline uint16_t keys_to_gba(uint32_t held) {
    uint32_t k = (held | (held >> 28) << 4) & 0x3FF;
    if ((k & 0x30) == 0x30) k &= ~0x30u;
    if ((k & 0xC0) == 0xC0) k &= ~0xC0u;
    return (uint16_t)k;
}

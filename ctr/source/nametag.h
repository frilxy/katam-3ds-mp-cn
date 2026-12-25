#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NAMETAG_MAX 12

// 1..12 of A-Z a-z 0-9 space - _ . with no space at either end (docs/PROTOCOL.md).
// *why is a readable sentence on failure.
bool nametag_valid(const char *tag, const char **why);

typedef struct {
    float x, y, w, h;
} Rect;

// Where to draw a w x h tag for a head at GBA pixel (px, py), given the drawn
// picture. Above the head, kept wholly inside the picture.
Rect nametag_place(int px, int py, float w, float h, Rect picture);

// Red, green, blue for slots 0..3.
extern const uint8_t player_colour[4][3];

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

// Where to draw a w x h tag for a head at GBA pixel (px, py): above the head,
// kept wholly inside `drawn` and off the corners where the game shows its status.
// view: the 240x160 pixels that px and py count from. drawn: the whole picture,
// larger than view in the wide picture. Both in screen coordinates.
Rect nametag_put(int px, int py, float w, float h, Rect view, Rect drawn);
Rect nametag_place(int px, int py, float w, float h, Rect picture); // view and drawn are the same

// Red, green, blue for slots 0..3.
extern const uint8_t player_colour[4][3];

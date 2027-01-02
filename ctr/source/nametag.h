#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NAMETAG_MAX 12

// 1..12 bytes of A-Z a-z 0-9 space - _ . or supported Chinese characters with no space at either end.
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

// Red, green, blue for the name of a Kirby with that colour: 0..13 as the game counts its spray paints, 14..23 for ours
// (port/core/paints.h), anything else is the
// one that the slot has by itself. Close to the Kirby, but light enough for letters over any room.
const uint8_t *name_colour(int slot, uint8_t colour);
// The colour of letter i of n, spaces not counted, in a name that has this one: all the same but in RAINBOW's.
const uint8_t *name_letter(const uint8_t *rgb, int i, int n);
int name_letters(const char *tag); // how many characters, spaces not counted

// Ten spray paints of our own, after the 14 of the original. Colours and sheen only: nothing here is read by the game's logic.
//
// The original's paints are palettes in the ROM, by their number. Ours have no place there: numbers from 14 on must never
// reach a table of the ROM. What moves is only drawn (port/ppu/ppu_paints.c); the game itself keeps the first colours.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PAINT_OURS = 14, // the first one of ours
    PAINT_COBALT = PAINT_OURS, PAINT_MAGENTA, PAINT_LAGOON, PAINT_OLIVE, PAINT_PLUM, PAINT_MAUVE,
    PAINT_RAINBOW, PAINT_GOLD, PAINT_SILVER, PAINT_CRYSTAL,
    PAINT_END, // 24
    PAINT_COUNT = PAINT_END - PAINT_OURS,
};
static inline bool paint_is_ours(int colour) { return colour >= PAINT_OURS && colour < PAINT_END; }

// 15 bit colours as the GBA has them, by colour - PAINT_OURS. Entries 2 to 11 differ from the original's paints.
extern const uint16_t kPaintBody[PAINT_COUNT][16]; // as animation 0x15
extern const uint16_t kPaintUfo[PAINT_COUNT][16];  // as animation 0x1A0
extern const uint16_t kPaintHud[PAINT_COUNT][16];  // as sHudPalettes
extern const uint8_t kPaintName[PAINT_COUNT][3];   // for a player's name, 8 bits each
extern const uint8_t kPaintLetters[7][3];          // RAINBOW's name, letter by letter

// Letter i of n of RAINBOW's name, spaces not counted.
static inline const uint8_t *paint_letter(int i, int n) { return kPaintLetters[n < 7 ? i * 7 / n : i % 7]; }

// The cans in the Collection Room. Two share a palette: COBALT MAGENTA, LAGOON OLIVE, PLUM MAUVE, GOLD SILVER. RAINBOW and
// CRYSTAL are drawn like GOLD, and coloured by their sheen.
extern const uint16_t kPaintCans[4][16];
extern const uint8_t kPaintCanEntry[2][16]; // from the entries of the original's first can to those of the first and second one
extern const uint8_t kPaintCanFrom[4];      // the entries of the body that a can shows, in kPaintCans at the next two:
extern const uint8_t kPaintCanAt[2][4];

// A sheen that runs over the body, from the upper left to the lower right. The colours of a pixel are those of a row, and the row
// depends on where it is, seen from the middle of the Kirby (the origin of its sprite, on the screen, never mirrored).
typedef struct {
    int16_t frames, from;
    uint8_t go, per;   // moves by go / per pixels a frame
    uint8_t width, rows;
    bool around;       // the band goes on for ever; otherwise row 0 is outside of it
    const uint8_t *band;
    const uint16_t (*body)[16], (*ufo)[16]; // row 0 is that of kPaintBody and kPaintUfo
} PaintSheen;
#define PAINT_ROWS 10 // at most
const PaintSheen *paint_sheen(int colour); // NULL: it has none
int paint_sheen_from(const PaintSheen *s, uint32_t frame); // where the band begins, dx + dy
int paint_sheen_row(const PaintSheen *s, uint32_t frame, int dx, int dy);

// The 16 colours in this frame of the game. Of a paint with a sheen: row 0.
void paint_colours(int colour, uint32_t frame, bool ufo, uint16_t out[16]);

// In the game (port/patches/paints.patch). The original has loaded paint 0 into this sprite palette. For one of ours: puts its
// colours over that, the way the original loads them.
void PortPaintLoad(uint8_t palette, uint8_t colour, bool ufo);
// The number for a table in the ROM.
static inline uint8_t paint_in_rom(uint8_t colour) { return colour < PAINT_OURS ? colour : 0; }

#ifdef __cplusplus
}
#endif

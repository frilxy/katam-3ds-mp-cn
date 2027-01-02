// The typefaces of the game's own menus, one for each kind of text (see Font). They are read from the
// player's ROM; the tables only say where a letter stands. Letters that the game does not have are drawn
// here in the same style. Without a ROM there is one typeface, drawn here too.
#include "ui_int.h"
#include "zh.h"
#include "../nametag.h"
#include <string.h>

// Columns from left to right, bit 0 = top row. Capitals fill rows 0-11, rows 12-15 are below the line.
static const uint16_t own[128][10] = {
    ['!'] = {0xcff, 0xcff}, ['"'] = {0xf, 0x7, 0x0, 0x7, 0xf},
    ['%'] = {0x806, 0xe0f, 0x78f, 0x1c6, 0x60, 0x638, 0xf1e, 0xf07, 0x601},
    ['&'] = {0x3c0, 0x7ee, 0xe7f, 0xc33, 0xc7f, 0x7ce, 0x380, 0x7e0, 0xe60}, ['\''] = {0xb, 0x7},
    ['('] = {0x1f8, 0x7fe, 0xe07, 0x801}, [')'] = {0x801, 0xe07, 0x7fe, 0x1f8},
    ['*'] = {0x2a, 0x3e, 0x1c, 0x1c, 0x3e, 0x2a}, ['+'] = {0xc0, 0xc0, 0x3f0, 0x3f0, 0xc0, 0xc0},
    [','] = {0x2c00, 0x1c00}, ['-'] = {0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0}, ['.'] = {0xc00, 0xc00},
    ['/'] = {0xe00, 0xf80, 0x1e0, 0x78, 0x1f, 0x7}, ['0'] = {0x3fc, 0x7fe, 0xe07, 0xc03, 0xe07, 0x7fe, 0x3fc},
    ['1'] = {0x4, 0x6, 0xfff, 0xfff}, ['2'] = {0xe06, 0xf07, 0xf83, 0xdc3, 0xce3, 0xc7f, 0xc3e},
    ['3'] = {0x606, 0xe07, 0xc63, 0xc63, 0xc63, 0xfff, 0x79e},
    ['4'] = {0x380, 0x3e0, 0x378, 0x31e, 0x307, 0xfff, 0xfff, 0x300},
    ['5'] = {0x67f, 0xe7f, 0xc33, 0xc33, 0xc33, 0xff3, 0x7e3},
    ['6'] = {0x7fc, 0xffe, 0xc67, 0xc63, 0xc63, 0xfe3, 0x7c0}, ['7'] = {0x3, 0x3, 0xe03, 0xfc3, 0x3fb, 0x7f, 0xf},
    ['8'] = {0x79e, 0xfff, 0xc63, 0xc63, 0xc63, 0xfff, 0x79e},
    ['9'] = {0x3e, 0xc7f, 0xc63, 0xc63, 0xe63, 0x7ff, 0x3fe}, [':'] = {0xc30, 0xc30},
    ['='] = {0x330, 0x330, 0x330, 0x330, 0x330, 0x330}, ['?'] = {0x6, 0x7, 0xdc3, 0xde3, 0x73, 0x3f, 0x1e},
    ['A'] = {0xffc, 0xffe, 0xc7, 0xc3, 0xc7, 0xffe, 0xffc}, ['B'] = {0xfff, 0xfff, 0xc63, 0xc63, 0xc63, 0xfff, 0x79e},
    ['C'] = {0x7fe, 0xfff, 0xc03, 0xc03, 0xc03, 0xe07, 0x606},
    ['D'] = {0xfff, 0xfff, 0xc03, 0xc03, 0xc03, 0xe07, 0x7fe, 0x3fc},
    ['E'] = {0xfff, 0xfff, 0xc63, 0xc63, 0xc63, 0xc03}, ['F'] = {0xfff, 0xfff, 0x63, 0x63, 0x63, 0x3},
    ['G'] = {0x7fe, 0xfff, 0xc03, 0xc03, 0xcc3, 0xfc7, 0x7c6}, ['H'] = {0xfff, 0xfff, 0x60, 0x60, 0x60, 0xfff, 0xfff},
    ['I'] = {0xfff, 0xfff}, ['J'] = {0x600, 0xe00, 0xc00, 0xc00, 0xfff, 0x7ff},
    ['K'] = {0xfff, 0xfff, 0xf0, 0x3fc, 0x79e, 0xe07, 0xc03, 0x801},
    ['L'] = {0xfff, 0xfff, 0xc00, 0xc00, 0xc00, 0xc00},
    ['M'] = {0xfff, 0xfff, 0xe, 0x3c, 0xf0, 0xf0, 0x3c, 0xe, 0xfff, 0xfff},
    ['N'] = {0xfff, 0xfff, 0x1e, 0x1f8, 0x780, 0xfff, 0xfff},
    ['O'] = {0x3fc, 0x7fe, 0xe07, 0xc03, 0xc03, 0xe07, 0x7fe, 0x3fc},
    ['P'] = {0xfff, 0xfff, 0xc3, 0xc3, 0xc3, 0xff, 0x7e},
    ['Q'] = {0x3fc, 0x7fe, 0xe07, 0xd83, 0xf83, 0x707, 0xffe, 0xdfc},
    ['R'] = {0xfff, 0xfff, 0x63, 0x1e3, 0x7e3, 0xf7f, 0xc3e},
    ['S'] = {0x61e, 0xe3f, 0xc73, 0xc63, 0xc63, 0xfe7, 0x7c6}, ['T'] = {0x3, 0x3, 0x3, 0xfff, 0xfff, 0x3, 0x3, 0x3},
    ['U'] = {0x7ff, 0xfff, 0xc00, 0xc00, 0xc00, 0xfff, 0x7ff},
    ['V'] = {0xf, 0xff, 0x3f8, 0xf80, 0xf80, 0x3f8, 0xff, 0xf},
    ['W'] = {0xff, 0x3ff, 0xf00, 0xfe0, 0xf8, 0xf8, 0xfe0, 0xf00, 0x3ff, 0xff},
    ['X'] = {0xc03, 0xf0f, 0x79e, 0x1f8, 0x1f8, 0x79e, 0xf0f, 0xc03},
    ['Y'] = {0x7, 0x1f, 0x3c, 0xff0, 0xff0, 0x3c, 0x1f, 0x7},
    ['Z'] = {0xe03, 0xf83, 0xfc3, 0xce3, 0xc73, 0xc3f, 0xc1f, 0xc07},
    ['_'] = {0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000}, ['a'] = {0x790, 0xfd8, 0xcd8, 0x4d8, 0xff8, 0xff0},
    ['b'] = {0xfff, 0xfff, 0x630, 0xc18, 0xff8, 0x7f0}, ['c'] = {0x7f0, 0xff8, 0xc18, 0xc18, 0xe38, 0x630},
    ['d'] = {0x7f0, 0xff8, 0xc18, 0x630, 0xfff, 0xfff}, ['e'] = {0x7f0, 0xff8, 0xc98, 0xc98, 0xef8, 0x6f0},
    ['f'] = {0x18, 0xffe, 0xfff, 0x1b, 0x1b}, ['g'] = {0x67f0, 0x6ff8, 0x6c18, 0x6630, 0x3ff8, 0x1ff8},
    ['h'] = {0xfff, 0xfff, 0x30, 0x18, 0xff8, 0xff0}, ['i'] = {0xffb, 0xffb},
    ['j'] = {0x6000, 0x6000, 0x7ffb, 0x3ffb}, ['k'] = {0xfff, 0xfff, 0x1e0, 0x7f0, 0xf38, 0xc18, 0x808},
    ['l'] = {0x7ff, 0xfff, 0xc00}, ['m'] = {0xff8, 0xff8, 0x18, 0x18, 0xff0, 0xff0, 0x18, 0x18, 0xff8, 0xff0},
    ['n'] = {0xff8, 0xff8, 0x30, 0x18, 0xff8, 0xff0}, ['o'] = {0x7f0, 0xff8, 0xc18, 0xc18, 0xff8, 0x7f0},
    ['p'] = {0x7ff8, 0x7ff8, 0x630, 0xc18, 0xff8, 0x7f0}, ['q'] = {0x7f0, 0xff8, 0xc18, 0x630, 0x7ff8, 0x7ff8},
    ['r'] = {0xff8, 0xff8, 0x30, 0x18, 0x18}, ['s'] = {0xc70, 0xcf8, 0xcd8, 0xd98, 0xf98, 0x718},
    ['t'] = {0x18, 0x7fe, 0xffe, 0xc18, 0xc18}, ['u'] = {0x7f8, 0xff8, 0xc00, 0x600, 0xff8, 0xff8},
    ['v'] = {0xf8, 0x3f8, 0xf00, 0xf00, 0x3f8, 0xf8},
    ['w'] = {0x1f8, 0x7f8, 0xe00, 0xf80, 0x1e0, 0x1e0, 0xf80, 0xe00, 0x7f8, 0x1f8},
    ['x'] = {0xc18, 0xe38, 0x7f0, 0x1c0, 0x7f0, 0xe38, 0xc18},
    ['y'] = {0x67f8, 0x6ff8, 0x6c00, 0x6c00, 0x3ff8, 0x1ff8}, ['z'] = {0xc18, 0xf18, 0xf98, 0xcf8, 0xc78, 0xc18},
};

// Letters in the style of the game's, bit 0 = top row.
static const struct {
    uint8_t font;
    char c;
    uint16_t col[11];
} by_hand[] = {
    {FONT_ENTRY, '1', {0x304, 0x306, 0x3ff, 0x3ff, 0x3ff, 0x300, 0x300}},
    {FONT_ENTRY, '2', {0x386, 0x3c7, 0x3e7, 0x3e3, 0x373, 0x33f, 0x33f, 0x31e}},
    {FONT_ENTRY, '3', {0x186, 0x387, 0x303, 0x333, 0x333, 0x3ff, 0x3ff, 0x1ee}},
    {FONT_TITLE, 'D', {0x3ff, 0x3ff, 0x303, 0x303, 0x303, 0x186, 0x1fe, 0xfc}},
    {FONT_TITLE, 'H', {0x3ff, 0x3ff, 0x30, 0x30, 0x30, 0x3ff, 0x3ff}},
    {FONT_TITLE, 'J', {0x1c0, 0x3c0, 0x300, 0x300, 0x3ff, 0x1ff}},
    {FONT_TITLE, 'K', {0x3ff, 0x3ff, 0x78, 0xfc, 0x1ce, 0x387, 0x303}},
    {FONT_TITLE, 'O', {0xfc, 0x1fe, 0x387, 0x303, 0x303, 0x387, 0x1fe, 0xfc}},
    {FONT_TITLE, 'P', {0x3ff, 0x3ff, 0x63, 0x63, 0x63, 0x7f, 0x3e}},
    {FONT_TITLE, 'Q', {0xfc, 0x1fe, 0x387, 0x343, 0x3c3, 0x187, 0x3fe, 0x2fc}},
    {FONT_TITLE, 'V', {0x3, 0xf, 0x7c, 0x1f0, 0x380, 0x380, 0x1f0, 0x7c, 0xf, 0x3}},
    {FONT_TITLE, 'W', {0xff, 0x3ff, 0x3c0, 0xe0, 0x3c, 0x3c, 0xe0, 0x3c0, 0x3ff, 0xff}},
    {FONT_TITLE, 'X', {0x303, 0x3cf, 0x1fe, 0x78, 0x78, 0x1fe, 0x3cf, 0x303}},
    {FONT_TITLE, 'Y', {0x3, 0xf, 0x1e, 0x3f8, 0x3f8, 0x1e, 0xf, 0x3}},
    {FONT_TITLE, 'Z', {0x383, 0x3c3, 0x363, 0x333, 0x31b, 0x30f, 0x307}},
    {FONT_TITLE, '3', {0x186, 0x387, 0x333, 0x333, 0x333, 0x3ff, 0x1ce}},
    {FONT_TITLE, '?', {0x6, 0x7, 0x3, 0x373, 0x373, 0x1f, 0xe}},
    {FONT_FOOT, 'J', {0x300, 0x700, 0x400, 0x400, 0x400, 0x7ff, 0x3ff}},
    {FONT_FOOT, 'Q', {0x1fc, 0x3fe, 0x603, 0x401, 0x481, 0x581, 0x703, 0x3fe, 0x5fc}},
    {FONT_FOOT, 'Z', {0x701, 0x781, 0x4c1, 0x461, 0x431, 0x419, 0x40f, 0x407}},
    {FONT_FOOT, '0', {0x1fc, 0x3fe, 0x603, 0x401, 0x401, 0x603, 0x3fe, 0x1fc}}, {FONT_FOOT, '1', {0x2, 0x2, 0x7ff, 0x7ff}},
    {FONT_FOOT, '3', {0x302, 0x703, 0x421, 0x421, 0x421, 0x673, 0x3de, 0x18c}},
    {FONT_FOOT, '5', {0x11f, 0x31f, 0x611, 0x411, 0x411, 0x631, 0x3e1, 0x1c0}},
    {FONT_FOOT, '6', {0x1fc, 0x3fe, 0x623, 0x411, 0x411, 0x633, 0x3e2, 0x1c0}},
    {FONT_FOOT, '7', {0x1, 0x1, 0x601, 0x781, 0x1e1, 0x79, 0x1f, 0x7}},
    {FONT_FOOT, '8', {0x1c4, 0x3ee, 0x63b, 0x411, 0x411, 0x63b, 0x3ee, 0x1c4}},
    {FONT_FOOT, '9', {0x1c, 0x23e, 0x663, 0x441, 0x441, 0x623, 0x3fe, 0x1fc}}, {FONT_FOOT, ',', {0x400, 0x700, 0x300}},
    {FONT_FOOT, '\'', {0x3, 0x7}}, {FONT_FOOT, '?', {0x2, 0x3, 0x1, 0x6c1, 0x6e1, 0x33, 0x1e, 0xc}},
    {FONT_FOOT, '.', {0x600, 0x600}}, {FONT_FOOT, '/', {0x400, 0x700, 0x1c0, 0xf0, 0x38, 0xe, 0x3}},
    {FONT_BUTTON, 'B', {0x1fff, 0x1fff, 0x1ce7, 0x1ce7, 0x1fff, 0xf9e}},
    {FONT_BUTTON, 'C', {0xffe, 0x1fff, 0x1c07, 0x1c07, 0x1e0f, 0xe0e}},
    {FONT_BUTTON, 'F', {0x1fff, 0x1fff, 0xe7, 0xe7, 0xe7, 0x7}},
    {FONT_BUTTON, 'H', {0x1fff, 0x1fff, 0xe0, 0xe0, 0x1fff, 0x1fff}},
    {FONT_BUTTON, 'K', {0x1fff, 0x1fff, 0xe0, 0x3f8, 0x1f1f, 0x1c07}},
    {FONT_BUTTON, 'Q', {0xffe, 0x1fff, 0x1c07, 0xe07, 0x1fff, 0x1ffe}},
    {FONT_BUTTON, 'T', {0x7, 0x7, 0x1fff, 0x1fff, 0x7, 0x7}}, {FONT_BUTTON, 'V', {0x1ff, 0xfff, 0x1f00, 0x1f00, 0xfff, 0x1ff}},
    {FONT_BUTTON, 'W', {0x1fff, 0x1fff, 0xfc0, 0x3f8, 0xfc0, 0x1fff, 0x1fff}},
    {FONT_BUTTON, 'X', {0x1e0f, 0x1f1f, 0x1f0, 0x1f0, 0x1f1f, 0x1e0f}},
    {FONT_BUTTON, 'Z', {0x1f07, 0x1f87, 0x1de7, 0x1cf7, 0x1c3f, 0x1c1f}}, {FONT_BUTTON, '.', {0x1c00, 0x1c00}},
};

// Where the ROM has a letter: on a page of the game, or in a frame of a sprite. Those of one place stand together.
enum { PAGE = 255 };
static const struct {
    uint8_t font;
    char c;
    uint16_t from;
    uint8_t variant, x, y, w;
} in_rom[] = {
    {FONT_TEXT, 'S', 0x20, PAGE, 49, 43, 7}, {FONT_TEXT, 'w', 0x20, PAGE, 58, 43, 10}, {FONT_TEXT, 'a', 0x20, PAGE, 70, 43, 6},
    {FONT_TEXT, 'l', 0x20, PAGE, 77, 43, 3}, {FONT_TEXT, 'o', 0x20, PAGE, 86, 43, 7}, {FONT_TEXT, 'e', 0x20, PAGE, 111, 43, 6},
    {FONT_TEXT, 'n', 0x20, PAGE, 118, 43, 6}, {FONT_TEXT, 'm', 0x20, PAGE, 133, 43, 10},
    {FONT_TEXT, 'i', 0x20, PAGE, 144, 43, 3}, {FONT_TEXT, 's', 0x20, PAGE, 156, 43, 6},
    {FONT_TEXT, 'd', 0x20, PAGE, 185, 43, 6}, {FONT_TEXT, 'q', 0x20, PAGE, 36, 59, 6}, {FONT_TEXT, 'I', 0x20, PAGE, 40, 75, 2},
    {FONT_TEXT, 'f', 0x20, PAGE, 43, 75, 6}, {FONT_TEXT, 'y', 0x20, PAGE, 56, 75, 6}, {FONT_TEXT, 'u', 0x20, PAGE, 73, 75, 6},
    {FONT_TEXT, 't', 0x20, PAGE, 84, 75, 6}, {FONT_TEXT, 'r', 0x20, PAGE, 91, 75, 5}, {FONT_TEXT, 'h', 0x20, PAGE, 110, 75, 6},
    {FONT_TEXT, ',', 0x20, PAGE, 139, 75, 2}, {FONT_TEXT, 'c', 0x20, PAGE, 177, 75, 7},
    {FONT_TEXT, 'g', 0x20, PAGE, 107, 91, 7}, {FONT_TEXT, '!', 0x20, PAGE, 210, 91, 2},
    {FONT_TEXT, '\'', 0x23, PAGE, 68, 73, 2}, {FONT_TEXT, '?', 0x23, PAGE, 193, 74, 8},
    {FONT_TEXT, 'T', 0x28, PAGE, 44, 43, 8}, {FONT_TEXT, 'v', 0x28, PAGE, 145, 43, 7},
    {FONT_TEXT, 'b', 0x28, PAGE, 178, 43, 6}, {FONT_TEXT, 'R', 0x28, PAGE, 70, 75, 8}, {FONT_TEXT, 'U', 0x29, PAGE, 36, 44, 7},
    {FONT_TEXT, 'M', 0x29, PAGE, 42, 76, 10}, {FONT_TEXT, 'C', 0x2c, PAGE, 36, 43, 8}, {FONT_TEXT, 'k', 0x2c, PAGE, 61, 43, 7},
    {FONT_TEXT, '-', 0x2d, PAGE, 49, 43, 7}, {FONT_TEXT, 'L', 0x2d, PAGE, 58, 43, 7}, {FONT_TEXT, 'E', 0x2d, PAGE, 143, 59, 7},
    {FONT_TEXT, 'A', 0x2d, PAGE, 34, 91, 7}, {FONT_TEXT, 'W', 0x2e, PAGE, 31, 42, 10},
    {FONT_TEXT, 'G', 0x30, PAGE, 134, 90, 9}, {FONT_TEXT, 'H', 0x30, PAGE, 154, 90, 8},
    {FONT_TEXT, 'F', 0x31, PAGE, 45, 40, 7}, {FONT_TEXT, ':', 0x31, PAGE, 204, 55, 2}, {FONT_TEXT, 'N', 0x35, PAGE, 29, 43, 8},
    {FONT_TEXT, 'P', 0x36, PAGE, 148, 60, 7}, {FONT_TEXT, 'z', 0x37, PAGE, 190, 45, 6},
    {FONT_TEXT, 'p', 0x37, PAGE, 94, 84, 6}, {FONT_TEXT, '.', 0x37, PAGE, 185, 84, 2}, {FONT_ENTRY, 'S', 0x357, 0, 55, 5, 9},
    {FONT_ENTRY, 'T', 0x357, 0, 65, 5, 9}, {FONT_ENTRY, 'A', 0x357, 0, 75, 5, 9}, {FONT_ENTRY, 'R', 0x357, 0, 86, 5, 9},
    {FONT_ENTRY, 'G', 0x357, 0, 109, 5, 11}, {FONT_ENTRY, 'M', 0x357, 0, 132, 5, 13}, {FONT_ENTRY, 'E', 0x357, 0, 147, 5, 8},
    {FONT_ENTRY, 'U', 0x357, 1, 66, 5, 10}, {FONT_ENTRY, 'B', 0x357, 1, 78, 5, 9}, {FONT_ENTRY, '-', 0x357, 1, 89, 5, 4},
    {FONT_ENTRY, 'F', 0x357, 3, 127, 5, 8}, {FONT_ENTRY, 'I', 0x357, 3, 137, 5, 3}, {FONT_ENTRY, 'L', 0x357, 3, 142, 5, 7},
    {FONT_ENTRY, 'P', 0x357, 8, 48, 5, 9}, {FONT_ENTRY, 'D', 0x357, 8, 81, 5, 9}, {FONT_ENTRY, 'K', 0x357, 10, 37, 5, 8},
    {FONT_ENTRY, 'Y', 0x357, 10, 72, 5, 9}, {FONT_ENTRY, 'W', 0x357, 10, 87, 5, 12}, {FONT_ENTRY, 'V', 0x357, 10, 111, 5, 9},
    {FONT_ENTRY, 'O', 0x357, 11, 46, 5, 10}, {FONT_ENTRY, 'N', 0x357, 11, 90, 5, 9}, {FONT_ENTRY, 'C', 0x357, 11, 153, 5, 8},
    {FONT_ENTRY, 'H', 0x357, 9, 119, 5, 8}, {FONT_ENTRY, 'X', 0x359, 0, 97, 5, 9}, {FONT_ENTRY, 'J', 0x359, 0, 113, 5, 9},
    {FONT_ENTRY, 'Q', 0x359, 9, 130, 5, 11}, {FONT_ENTRY, 'Z', 0x35b, 2, 108, 5, 10}, {FONT_TITLE, 'F', 0x350, 3, 49, 7, 6},
    {FONT_TITLE, 'I', 0x350, 3, 57, 7, 2}, {FONT_TITLE, 'L', 0x350, 3, 61, 7, 6}, {FONT_TITLE, 'E', 0x350, 3, 68, 7, 7},
    {FONT_TITLE, 'S', 0x350, 3, 84, 7, 6}, {FONT_TITLE, 'C', 0x350, 3, 116, 7, 8}, {FONT_TITLE, 'T', 0x350, 3, 125, 7, 8},
    {FONT_TITLE, 'U', 0x350, 5, 57, 7, 7}, {FONT_TITLE, 'B', 0x350, 5, 66, 7, 8}, {FONT_TITLE, '-', 0x350, 5, 76, 7, 5},
    {FONT_TITLE, 'G', 0x350, 5, 83, 7, 8}, {FONT_TITLE, 'A', 0x350, 5, 92, 7, 10}, {FONT_TITLE, 'M', 0x350, 5, 103, 7, 9},
    {FONT_TITLE, 'N', 0x350, 6, 69, 7, 7}, {FONT_TITLE, '.', 0x350, 6, 128, 7, 2}, {FONT_TITLE, 'R', 0x350, 7, 57, 7, 7},
    {FONT_FOOT, 'C', 0xec, PAGE, 33, 3, 9}, {FONT_FOOT, 'H', 0xec, PAGE, 43, 3, 8}, {FONT_FOOT, 'O', 0xec, PAGE, 52, 3, 9},
    {FONT_FOOT, 'S', 0xec, PAGE, 72, 3, 8}, {FONT_FOOT, 'E', 0xec, PAGE, 81, 3, 7}, {FONT_FOOT, 'F', 0xec, PAGE, 114, 3, 7},
    {FONT_FOOT, 'I', 0xec, PAGE, 122, 3, 2}, {FONT_FOOT, 'L', 0xec, PAGE, 125, 3, 7}, {FONT_FOOT, 'P', 0xec, PAGE, 172, 3, 8},
    {FONT_FOOT, 'A', 0xf7, PAGE, 18, 3, 11}, {FONT_FOOT, 'D', 0xf7, PAGE, 30, 3, 8}, {FONT_FOOT, 'V', 0xf7, PAGE, 39, 3, 9},
    {FONT_FOOT, 'N', 0xf7, PAGE, 57, 3, 8}, {FONT_FOOT, 'T', 0xf7, PAGE, 66, 3, 8}, {FONT_FOOT, 'U', 0xf7, PAGE, 75, 3, 8},
    {FONT_FOOT, 'R', 0xf7, PAGE, 84, 3, 9}, {FONT_FOOT, 'W', 0xf7, PAGE, 109, 3, 14}, {FONT_FOOT, '4', 0xf7, PAGE, 153, 3, 8},
    {FONT_FOOT, 'K', 0xf7, PAGE, 169, 3, 8}, {FONT_FOOT, 'B', 0xf7, PAGE, 191, 3, 8}, {FONT_FOOT, 'Y', 0xf7, PAGE, 200, 3, 8},
    {FONT_FOOT, '!', 0xf7, PAGE, 221, 3, 2}, {FONT_FOOT, 'X', 0xf8, PAGE, 96, 3, 9}, {FONT_FOOT, '-', 0xf8, PAGE, 170, 3, 5},
    {FONT_FOOT, 'G', 0xf8, PAGE, 176, 3, 8}, {FONT_FOOT, 'M', 0xf8, PAGE, 197, 3, 9}, {FONT_FOOT, ':', 0xfc, PAGE, 111, 3, 3},
    {FONT_FOOT, '2', 0xfc, PAGE, 117, 3, 8},
    {FONT_BUTTON, 'E', 0x358, 4, 13, 8, 6}, {FONT_BUTTON, 'I', 0x358, 4, 20, 8, 2}, {FONT_BUTTON, 'N', 0x358, 4, 23, 8, 7},
    {FONT_BUTTON, 'S', 0x358, 4, 31, 8, 6}, {FONT_BUTTON, 'P', 0x358, 4, 38, 8, 6}, {FONT_BUTTON, 'L', 0x358, 4, 55, 8, 5},
    {FONT_BUTTON, 'U', 0x359, 4, 13, 8, 6}, {FONT_BUTTON, 'J', 0x359, 4, 31, 8, 5}, {FONT_BUTTON, 'O', 0x359, 4, 38, 8, 6},
    {FONT_BUTTON, 'R', 0x359, 4, 68, 8, 6}, {FONT_BUTTON, 'G', 0x35a, 4, 43, 8, 7}, {FONT_BUTTON, 'A', 0x35a, 4, 51, 8, 6},
    {FONT_BUTTON, 'D', 0x35a, 4, 58, 8, 6}, {FONT_BUTTON, 'Y', 0x357, 4, 58, 8, 7}, {FONT_BUTTON, 'M', 0x357, 4, 13, 27, 7},
    {FONT_VALUE, '0', 0x355, 3, 0, 0, 7}, {FONT_VALUE, '1', 0x355, 4, 0, 0, 7}, {FONT_VALUE, '2', 0x355, 5, 0, 0, 7},
    {FONT_VALUE, '3', 0x355, 6, 0, 0, 7}, {FONT_VALUE, '4', 0x355, 7, 0, 0, 7}, {FONT_VALUE, '5', 0x355, 8, 0, 0, 7},
    {FONT_VALUE, '6', 0x355, 9, 0, 0, 7}, {FONT_VALUE, '7', 0x355, 10, 0, 0, 7}, {FONT_VALUE, '8', 0x355, 11, 0, 0, 7},
    {FONT_VALUE, '9', 0x355, 12, 0, 0, 7}, {FONT_VALUE, '%', 0x350, 0, 192, 8, 6},
};

static const struct {
    uint8_t rows, ink, gap, space; // height of a capital, its colour in the ROM, between letters, a space
} face[] = {
    [FONT_TEXT] = {12, 7, 1, 3}, [FONT_ENTRY] = {10, 1, 2, 5}, [FONT_TITLE] = {10, 7, 2, 5}, [FONT_FOOT] = {11, 7, 1, 5},
    [FONT_BUTTON] = {13, 8, 1, 3}, [FONT_VALUE] = {7, 7, 1, 3}, [FONT_SMALL] = {7, 0, 1, 3},
};

typedef struct {
    uint8_t w;
    uint16_t col[14];
} Glyph;
static Glyph letter[FONT_SMALL][128];
static bool one_face; // for all but the smallest

static void own_letters(void) {
    memset(letter, 0, sizeof letter);
    for (int c = 0; c < 128; c++) {
        Glyph *g = &letter[FONT_TEXT][c];
        for (int i = 0; i < 10; i++)
            if ((g->col[i] = own[c][i]) != 0) g->w = (uint8_t)(i + 1);
    }
}

void font_simple(void) { own_letters(), one_face = true; }

void font_rom(void) {
    enum { W = 216, H = 48, ROWS = 16, MOST = 14, BELOW = 27 }; // BELOW: the second line of a choice has another colour
    static uint8_t px[W * H];
    own_letters();
    one_face = false;
    for (size_t i = 0; i < sizeof by_hand / sizeof *by_hand; i++) {
        Glyph *g = &letter[by_hand[i].font][(int)by_hand[i].c];
        for (int k = 0; k < 11; k++)
            if ((g->col[k] = by_hand[i].col[k]) != 0) g->w = (uint8_t)(k + 1);
    }
    bool there = false;
    for (size_t i = 0; i < sizeof in_rom / sizeof *in_rom; i++) {
        const int f = in_rom[i].font, x = in_rom[i].x, y = in_rom[i].y, rows = f == FONT_TEXT ? ROWS : face[f].rows;
        const int ink = y == BELOW ? 4 : face[f].ink;
        const bool page = in_rom[i].variant == PAGE;
        if (!i || in_rom[i].from != in_rom[i - 1].from || in_rom[i].variant != in_rom[i - 1].variant) {
            Pic p = {W, H, px};
            if (page) there = art_page_open(in_rom[i].from);
            else there = true, art_sprite(&p, in_rom[i].from, in_rom[i].variant, 0, f == FONT_BUTTON ? 4 : 0, f == FONT_BUTTON ? 24 : 0);
        }
        if (!there) continue;
        if (page) art_page_part((Box){x, y, MOST, rows}, px);
        const uint8_t *from = page ? px : px + y * W + x;
        Glyph g = {.w = in_rom[i].w};
        for (int k = 0; k < g.w; k++)
            for (int j = 0; j < rows; j++)
                if ((from[j * (page ? MOST : W) + k] & 15) == ink) g.col[k] |= (uint16_t)(1 << j);
        letter[f][(int)in_rom[i].c] = g;
    }
}

static Font face_of(Font f) { return f == FONT_COMPACT || (one_face && f != FONT_SMALL) ? FONT_TEXT : f; }
int font_ink(Font f) { return face[face_of(f)].rows; }

// All but the running text is in capitals.
static char shown(Font f, char c) { return f != FONT_TEXT && f != FONT_COMPACT && f != FONT_SMALL && c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

static const Glyph *glyph(Font f, char c) {
    const Glyph *g = &letter[face_of(f)][shown(f, c) & 127];
    return g->w ? g : &letter[FONT_TEXT][shown(f, c) & 127];
}

// Whether the typeface itself has the letter, by the tables: also without a ROM, when one typeface stands in for all.
static bool in_tables(Font f, char c) {
    if (f == FONT_TEXT || f == FONT_COMPACT) return own[c & 127][0] || own[c & 127][1];
    for (size_t i = 0; i < sizeof by_hand / sizeof *by_hand; i++)
        if (by_hand[i].font == f && by_hand[i].c == c) return true;
    for (size_t i = 0; i < sizeof in_rom / sizeof *in_rom; i++)
        if (in_rom[i].font == f && in_rom[i].c == c) return true;
    return false;
}

static int cn_size(Font f) { return f == FONT_SMALL || f == FONT_COMPACT ? 12 : 16; }

bool font_has(Font f, const char *s) {
    const uint16_t *g;
    for (; *s; s++) {
        if (zh_columns(s, 3)) { s += 2; continue; }
        if ((unsigned char)*s >= 128) return false;
        if (*s != ' ' && *s != '\n' && !(f == FONT_SMALL ? text_columns(*s, &g) > 0 : in_tables(f, shown(f, *s)))) return false;
    }
    return true;
}

// Letters of the smallest size come from the map, see map_font.c.
static int columns(Font f, char c, uint16_t col[14]) {
    if (f == FONT_SMALL) {
        const uint16_t *g;
        int n = text_columns(c, &g);
        for (int i = 0; i < n; i++) col[i] = g[i];
        return n;
    }
    if (c == ' ') return face[face_of(f)].space;
    const Glyph *g = glyph(f, c);
    memcpy(col, g->col, sizeof g->col);
    return g->w;
}

static int gap_of(Font f) { return face[face_of(f)].gap; }

static int advance(Font f, char c) {
    const uint16_t *g;
    if (f == FONT_SMALL) return text_columns(c, &g) + 1;
    return gap_of(f) + (c == ' ' ? face[face_of(f)].space : glyph(f, c)->w);
}

int font_width_n(Font f, const char *s, size_t n) {
    int w = 0;
    for (; n && *s; s++, n--) {
        if (zh_columns(s, n)) { w += cn_size(f) + gap_of(f); s += 2; n -= 2; }
        else if ((unsigned char)*s < 128) w += advance(f, *s);
    }
    return w ? w - gap_of(f) : 0;
}

int font_width(Font f, const char *s) { return font_width_n(f, s, strlen(s)); }

static int draw(PutDot *dot, Box area, Font f, int x, int y, const char *s, size_t n, uint16_t ink, const uint8_t *rgb, int edge) {
    enum { MAX = 420 };
    uint16_t body[MAX + 2] = {0}, inks[MAX + 2]; // inks: only with rgb
    int w = 0, at = 0;
    const int letters = rgb ? name_letters(s) : 0;
    bool mixed = false;
    if (f == FONT_TEXT && !rgb)
        for (size_t i = 0; i < n && s[i]; i++)
            if ((unsigned char)s[i] >= 128) { mixed = true; break; }
    const int gap = gap_of(f);
    for (; n && *s; s++, n--) {
        uint16_t col[16] = {0};
        const uint16_t *cn = zh_for_size(s, n, cn_size(f));
        if (!cn && (unsigned char)*s >= 128) continue;
        int k = cn ? cn_size(f) : columns(f, *s, col);
        if (cn) { memcpy(col, cn, (size_t)k * sizeof *cn); s += 2; n -= 2; }
        if (w + k > MAX) break;
        for (int i = 0; i < k; i++) body[1 + w + i] = mixed && !cn ? (uint16_t)(col[i] << 2) : col[i];
        if (rgb && *s != ' ') {
            const uint8_t *c = name_letter(rgb, at++, letters);
            for (int i = 0; i < k; i++) inks[1 + w + i] = RGB5(c[0] >> 3, c[1] >> 3, c[2] >> 3);
        }
        w += k + gap;
    }
    const int end = w < MAX ? w + 1 : MAX + 1;
    const int from = area.x > x - 1 ? area.x - x + 1 : 0, to = area.x + area.w - x + 1 < end ? area.x + area.w - x + 1 : end;
    for (int i = from; i < to; i++) {
        uint32_t in = (uint32_t)body[i] << 1, near = in | (uint32_t)body[i + 1] << 1 | (i ? (uint32_t)body[i - 1] << 1 : 0u);
        near |= near << 1 | near >> 1;
        for (int k = 0; k < 18; k++) {
            if (in >> k & 1) dot(x + i - 1, y + k - 1, rgb ? inks[i] : ink);
            else if (edge >= 0 && near >> k & 1) dot(x + i - 1, y + k - 1, (uint16_t)edge);
        }
    }
    return w ? w - gap : 0;
}

static int target;
static void to_target(int x, int y, uint16_t c) { put(target, x, y, c); }

static int draw_in(int tex, Font f, int x, int y, const char *s, size_t n, uint16_t ink, const uint8_t *rgb, int edge) {
    enum { ROWS = 18 }; // from one above y on
    const Box area = draw_cut((Box){x - 1, y - 1, 512, ROWS});
    if (!area.w) return font_width_n(f, s, n);
    target = tex;
    return draw(to_target, area, f, x, y, s, n, ink, rgb, edge);
}

int font_draw_n(int tex, Font f, int x, int y, const char *s, size_t n, uint16_t ink, int edge) { return draw_in(tex, f, x, y, s, n, ink, NULL, edge); }
int font_draw_name(int tex, Font f, int x, int y, const char *name, const uint8_t *rgb, int edge) { return draw_in(tex, f, x, y, name, strlen(name), 0, rgb, edge); }

int font_draw_to(PutDot *dot, Font f, int x, int y, const char *s, uint16_t ink, int edge) {
    return draw(dot, (Box){-512, 0, 1536, 0}, f, x, y, s, strlen(s), ink, NULL, edge);
}
int font_draw_name_to(PutDot *dot, Font f, int x, int y, const char *name, const uint8_t *rgb, int edge) {
    return draw(dot, (Box){-512, 0, 1536, 0}, f, x, y, name, strlen(name), 0, rgb, edge);
}

int font_draw(int tex, Font f, int x, int y, const char *s, uint16_t ink, int edge) {
    return font_draw_n(tex, f, x, y, s, strlen(s), ink, edge);
}

static size_t line_end(Font f, const char *s, size_t len, int width) {
    size_t n = 0, good = 0;
    const int gap = gap_of(f);
    for (int w = 0; n < len;) {
        bool cn = zh_columns(s + n, len - n) != NULL;
        if (cn || s[n] == ' ') good = n;
        w += cn ? cn_size(f) + gap : advance(f, s[n]);
        if (w - gap > width && n) return good ? good : n;
        n += cn ? 3 : 1;
        if (cn) good = n;
    }
    return n;
}

static int lines_of(Font f, const char *s, size_t len, int width) {
    int lines = 0;
    for (size_t n = 0; n < len; n += s[n] == ' ') n += line_end(f, s + n, len - n, width), lines++;
    return lines;
}

// What is broken into lines as one piece: up to the next line end, or only one sentence if that is wider than the line.
static size_t piece(Font f, const char *s, int width) {
    const size_t len = strcspn(s, "\n");
    if (font_width_n(f, s, len) > width)
        for (size_t n = 0; n + 1 < len; n++)
            if (strchr(".?!", s[n]) && s[n + 1] == ' ') return n + 1;
    return len;
}

// Breaks at spaces and line ends. Returns the number of lines. In a centred text a new sentence begins a new line
// unless all fits in one, and the lines get about the same length, so that no single word is left for the last one.
int font_wrap(int tex, Font f, int x, int y, int width, int pitch, int most, bool centred, const char *s, uint16_t ink) {
    int lines = 0, use = width;
    size_t len = 0;
    while (*s && lines < most) {
        if (!len) {
            len = centred ? piece(f, s, width) : strcspn(s, "\n");
            use = width;
            int n = centred && tex >= 0 ? lines_of(f, s, len, width) : 0;
            for (int step = n > 1 ? 64 : 0; step; step /= 2)
                if (use - step > width / 2 && lines_of(f, s, len, use - step) == n) use -= step;
        }
        size_t good = line_end(f, s, len, use);
        if (tex >= 0) font_draw_n(tex, f, centred ? x + (width - font_width_n(f, s, good)) / 2 : x, y + lines * pitch, s, good, ink, -1);
        lines++;
        s += good, len -= good;
        if (len && *s == ' ') s++, len--;
        else if (!len && (*s == '\n' || *s == ' ')) s++;
    }
    return lines;
}

void font_big(int tex, int x, int y, int scale, const char *s, uint16_t ink, int edge) {
    for (int pass = edge < 0; pass < 2; pass++)
        for (int at = x, i = 0; s[i]; i++) {
            const uint16_t *cn = zh_columns(s + i, 3);
            const Glyph *g = glyph(FONT_TEXT, s[i]);
            const uint16_t *cols = cn ? cn : g->col;
            int width = cn ? 12 : g->w;
            for (int c = 0; c < width; c++)
                for (int r = 0; r < 16; r++)
                    if (cols[c] >> r & 1) {
                        Box b = {at + c * scale - !pass * 2, y + r * scale - !pass * 2, scale + !pass * 4, scale + !pass * 4};
                        fill(tex, b, pass ? ink : (uint16_t)edge);
                    }
            at += (s[i] == ' ' ? 6 : width + 1) * scale;
            if (cn) i += 2;
        }
}

int font_big_width(int scale, const char *s) {
    int w = 0;
    for (; *s; s++) {
        if (zh_columns(s, 3)) { w += 13 * scale; s += 2; }
        else w += (*s == ' ' ? 6 : glyph(FONT_TEXT, *s)->w + 1) * scale;
    }
    return w ? w - scale : 0;
}

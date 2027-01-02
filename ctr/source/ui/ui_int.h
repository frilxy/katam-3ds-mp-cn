// Shared by the parts of the menu pictures.
#pragma once
#include "ui.h"
#include "../map/map_int.h" // reading the ROM, the small letters, Box

// --- ui_art.c: pictures out of the ROM, or simple ones of the same shape without it.
typedef struct { // colour numbers, 0 = nothing
    int16_t w, h;
    uint8_t *px;
} Pic;

enum { ANIM_FILE_BARS = 0x350, ANIM_CURSOR = 0x355, ANIM_MENU_BARS = 0x357, ANIM_PLAYER_BARS = 0x360 };
enum { ICON_GAME, ICON_ONLINE, ICON_SETTINGS, ICON_NOTICE, ICONS };
enum { BAR_CAP = 34, BAR_END = 8, BAR_H = 24, HEAD_CAP = 46, HEAD_END = 18, HEAD_H = 23 };

enum { KEY_A, KEY_B, KEY_X, KEY_START, KEY_SELECT, KEY_Y, KEY_L, KEY_R, KEY_ZL, KEY_ZR, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEYS };
enum { KEY_H = 16, KEY_W = 16, START_W = 44, SELECT_W = 51, SHOULDER_W = 22, Z_W = 26 }; // larger than in the game, to go with our heavier words
enum { KEY_EDGE = 1, KEY_FIELD, KEY_SOFT, KEY_WHITE, KEY_COLOURS }; // colour numbers: the letter's edge, the field, its corners, ring and letter

typedef struct {
    Pic bar;            // the left end, one column to repeat, the right end
    Pic number[4];      // dots and P1 to P4, for the left end of a bar
    Pic head[ICONS];    // the banner of a screen, built like a bar
    Pic frame;          // window for questions
    Pic box;            // window for texts
    Pic progress;       // the checkered field of a file bar
    Pic filled[10];     // what lies over it, 8 pixels more each time
    Pic key[KEYS];      // the signs of the console's buttons: ring, field, and a letter with an edge
    uint16_t key_pal[2][KEY_COLOURS]; // as in the game, and grey for a button that does nothing now
    uint16_t bar_pal[2][16]; // grey, gold
    uint16_t head_pal[16], box_pal[16], progress_pal[16];
} Art;
extern Art art;

void art_simple(void);
bool art_from_rom(const MapMemory *mem); // false: not a ROM this knows, all stays as it is
void art_rom(void); // all pieces, after art_from_rom()
bool art_page_open(unsigned index);     // a screen of the game, 240 pixels wide. False: there is none
void art_page_part(Box b, uint8_t *px); // of the one opened last
void art_sprite(Pic *to, unsigned anim, unsigned variant, int frame, int x, int y);
void art_scene(int tex, int width, int ground, int from, int to); // landscape, and clouds from `ground` on; rows from..to-1
void art_logo(bool compact);
void art_chain(int tex, int from, int to);

// --- ui_draw.c: pixels in the textures. Colours are the GBA's, 15 bits.
#define RGB5(r, g, b) ((uint16_t)((r) | (g) << 5 | (b) << 10))
enum { CLEAN_TOP = UI_TEX_COUNT, CLEAN_LOW, DRAW_COUNT }; // the empty scenes, kept in ordinary memory
#define WHITE_ RGB5(31, 31, 31)
void draw_use(uint16_t *const texels[UI_TEX_COUNT], uint16_t *spare);
void draw_only(int tex, uint16_t *to, Box b); // from now on `tex` means `to`, and only b of it is drawn
Box draw_cut(Box b); // the part of it that is drawn; w = 0: none
void put(int tex, int x, int y, uint16_t colour);
void put_row(int tex, int x, int y, const uint16_t *colour, int n); // the same for n of them, much faster
void fill(int tex, Box b, uint16_t colour);
void wipe(int tex, Box b); // to see-through
void blit(int tex, const Pic *p, Box from, int x, int y, const uint16_t *pal);
void to_tiles(uint8_t *to, const Pic *p);
void lay_tiles(int tex, Box b, const uint8_t *px, const uint16_t pal[16]);
// The same with colours for each row, and the row of a pixel by its x + y, counted from the corner, or from the right corner if turned.
void lay_tiles_rows(int tex, Box b, const uint8_t *px, const uint16_t (*pal)[16], int rows, const uint8_t *row, bool turned);
void stretch_bar(int tex, const Pic *p, int cap, int end, Box to, const uint16_t *pal);
void stretch_box(int tex, const Pic *p, int side, int top, int bottom, Box to, const uint16_t *pal);

// --- ui_font.c
// Each kind of text has one typeface, as in the game. Running text and nametags preserve case.
typedef enum {
    FONT_TEXT,   // running text in windows; names, addresses and words in the fields of a bar
    FONT_ENTRY,  // what stands on a bar: START GAME
    FONT_TITLE,  // in the banner of a page: GAME SELECT
    FONT_FOOT,   // the line at the foot of the top screen: ADVENTURE WITH 4 KIRBYS!
    FONT_BUTTON, // the choices in a box: ONE PLAYER
    FONT_VALUE,  // percentages in the fields of a bar: 100%
    FONT_SMALL,  // nametags over the game, and the START key
    FONT_COMPACT, // running text with 12-pixel Chinese for tight spaces
} Font;
void font_simple(void);
void font_rom(void); // the letters of the ROM, over the simple ones
int font_ink(Font f); // height of a capital; it begins at the y of the text
bool font_has(Font f, const char *s); // all letters of it
int font_width(Font f, const char *s);
int font_width_n(Font f, const char *s, size_t n);
int font_draw(int tex, Font f, int x, int y, const char *s, uint16_t ink, int edge); // edge: colour, or -1. Returns the width
int font_draw_n(int tex, Font f, int x, int y, const char *s, size_t n, uint16_t ink, int edge);
int font_wrap(int tex, Font f, int x, int y, int width, int pitch, int most, bool centred, const char *s, uint16_t ink); // tex -1: only counts
typedef void PutDot(int x, int y, uint16_t colour);
int font_draw_to(PutDot *dot, Font f, int x, int y, const char *s, uint16_t ink, int edge); // outside the menu textures
// A name in the colour that name_colour() gives: RAINBOW's has one for each letter.
int font_draw_name(int tex, Font f, int x, int y, const char *name, const uint8_t *rgb, int edge);
int font_draw_name_to(PutDot *dot, Font f, int x, int y, const char *name, const uint8_t *rgb, int edge);
void font_big(int tex, int x, int y, int scale, const char *s, uint16_t ink, int edge);
int font_big_width(int scale, const char *s);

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

typedef struct {
    Pic bar;            // the left end, one column to repeat, the right end
    Pic number[4];      // dots and P1 to P4, for the left end of a bar
    Pic head[ICONS];    // the banner of a screen, built like a bar
    Pic frame;          // window for questions
    Pic box;            // window for texts
    Pic progress;       // the checkered field of a file bar
    Pic filled[10];     // what lies over it, 8 pixels more each time
    uint16_t bar_pal[2][16]; // grey, gold
    uint16_t head_pal[16], box_pal[16], progress_pal[16];
} Art;
extern Art art;

void art_simple(void);
bool art_from_rom(const MapMemory *mem); // false: not a ROM this knows, all stays as it is
bool art_step(int step); // then from 0 on until false; each takes a part of a frame
bool art_page(unsigned index, uint8_t *px, int rows); // a screen of the game, 240 pixels wide
void art_sprite(Pic *to, unsigned anim, unsigned variant, int frame, int x, int y);
void art_scene(int tex, int width, int ground, int from, int to); // landscape, and clouds from `ground` on; rows from..to-1
void art_logo(int x, int y);
void art_chain(int tex, int from, int to);

// --- ui_draw.c: pixels in the textures. Colours are the GBA's, 15 bits.
#define RGB5(r, g, b) ((uint16_t)((r) | (g) << 5 | (b) << 10))
enum { CLEAN_TOP = UI_TEX_COUNT, CLEAN_LOW, DRAW_COUNT }; // the empty scenes, kept in ordinary memory
#define WHITE_ RGB5(31, 31, 31)
void draw_use(uint16_t *const texels[UI_TEX_COUNT], uint16_t *spare);
void put(int tex, int x, int y, uint16_t colour);
void fill(int tex, Box b, uint16_t colour);
void wipe(int tex, Box b); // to see-through
void shade(int tex, Box b); // half as bright
void blit(int tex, const Pic *p, Box from, int x, int y, const uint16_t *pal);
void stretch_bar(int tex, const Pic *p, int cap, int end, int x, int y, int w, const uint16_t *pal);
void stretch_box(int tex, const Pic *p, int side, int top, int bottom, Box to, const uint16_t *pal);

// --- ui_font.c
typedef enum { FONT_TEXT, FONT_BAR, FONT_SMALL } Font;
void font_simple(void);
bool font_step(bool first); // letters of the ROM, a page each time until false
int font_width(Font f, const char *s);
int font_width_n(Font f, const char *s, size_t n);
int font_draw(int tex, Font f, int x, int y, const char *s, uint16_t ink, int edge); // edge: colour, or -1. Returns the width
int font_draw_n(int tex, Font f, int x, int y, const char *s, size_t n, uint16_t ink, int edge);
int font_wrap(int tex, Font f, int x, int y, int width, int pitch, int most, bool centred, const char *s, uint16_t ink); // tex -1: only counts
typedef void PutDot(int x, int y, uint16_t colour);
int font_draw_to(PutDot *dot, Font f, int x, int y, const char *s, uint16_t ink, int edge); // outside the menu textures
void font_big(int tex, int x, int y, int scale, const char *s, uint16_t ink, int edge);
int font_big_width(int scale, const char *s);

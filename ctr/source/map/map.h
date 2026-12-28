// The live map on the bottom screen: a 320x240 layout made of the game's own map graphics.
//
// The map only looks at the game. It reads the ROM and work RAM through MapMemory, never writes
// there, and calls nothing of the game. No 3DS header is needed; console/map_draw.c shows the
// result, and the host test draws it into a picture.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAP_PLAYERS 4
#define MAP_TAG_MAX 12

typedef struct {
    const uint8_t *rom; // the game's ROM, normally at 0x08000000
    size_t rom_size;
    const uint8_t *ewram; // 256 KB, the game's 0x02000000
    const uint8_t *iwram; // 32 KB, the game's 0x03000000
} MapMemory;

// Two textures in the 3DS layout: RGBA5551, 8x8 tiles in Z order, first row at the start.
enum { MAP_TEX_BACK, MAP_TEX_ATLAS, MAP_TEX_COUNT };
#define MAP_BACK_W 256
#define MAP_BACK_H 256
#define MAP_ATLAS_W 512
#define MAP_ATLAS_H 256

typedef struct {
    bool down; // a finger or the stylus is on the screen
    int16_t x, y;
} MapInput;

typedef struct {
    uint8_t people; // bit s = slot s is a person. The others are the game's own Kirbys
    uint8_t local; // slot of this console
    const char *tag[MAP_PLAYERS]; // what to call each Kirby; NULL = no name, as with one player
    const uint8_t *colour; // of each name, see name_colour(). NULL: that of the slots
} MapPlayers;

enum { MAP_FLIP_X = 1, MAP_FLIP_Y = 2 };
#define MAP_PLAIN 0xFF // tex: no texture, just `rgba`

// Draw in order, without smoothing. Textured quads are always shown at 1:1.
typedef struct {
    int16_t x, y;
    uint16_t w, h;
    uint16_t u, v; // top left in the texture
    uint8_t tex, flip;
    uint32_t rgba; // for MAP_PLAIN: red in the low byte, alpha in the high one
} MapQuad;

#define MAP_QUADS 512
typedef struct {
    const MapQuad *quads;
    int count;
    // Texel rows written since the last map_draw_list(); from == to means none.
    uint16_t from[MAP_TEX_COUNT], to[MAP_TEX_COUNT];
} MapDrawList;

// The textures stay in use until the next map_init(). They are written by map_init() and
// map_update(), so the GPU must be done with the last frame then. False: not the known ROM.
bool map_init(const MapMemory *mem, uint16_t *back, uint16_t *atlas);
void map_reset(void); // a game was started or left

// Once per screen frame. True if the picture changed.
bool map_update(const MapInput *in, const MapPlayers *players);
MapDrawList map_draw_list(void);
int map_door_x(void); // where the button with the door begins now
bool map_leave_tapped(void); // since the last call: a finger went down and up on the button with the door

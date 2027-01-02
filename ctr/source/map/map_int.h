// Shared by the parts of the map: reading, drawing into the textures, layout.
#pragma once
#include "map.h"

#define AREAS 11 // 0 tutorial, 1-9 as on the pause map, 10 Dimension Mirror
#define NO_AREA 0xFF
#define ROOMS 0x107 // rooms on all area maps
#define AREA_ROOMS 51
#define DOORS 16 // on the world map, from 1

// --- map_rom.c: the game's memory. Anything out of range reads as 0.
void rom_use(const MapMemory *mem);
uint8_t rd8(uint32_t a);
uint16_t rd16(uint32_t a);
uint32_t rd32(uint32_t a);
const uint8_t *rom_span(uint32_t a, uint32_t len); // NULL if not all inside the ROM

typedef struct {
    uint32_t src;
    uint8_t *dst;
    uint32_t at, size;
} Lz;
bool lz_begin(Lz *z, uint32_t src, uint8_t *dst, uint32_t cap);
bool lz_step(Lz *z, uint32_t bytes); // true when complete
uint32_t rl_all(uint32_t src, uint8_t *dst, uint32_t cap); // bytes written

typedef struct {
    uint16_t anim;
    uint8_t variant;
} Anim;
Anim rd_anim(uint32_t a);
void sprite_palette(Anim a, uint16_t pal[16]);
// The colours of a small Kirby that stands still. A paint with a sheen has several rows of them, and each pixel those of its place,
// dx + dy from the origin of the sprite, as in the game at a moment that shows the paint well.
typedef struct {
    int rows;
    uint16_t pal[10][16];
    uint8_t row[128]; // by dx + dy + STILL_AT
} StillKirby;
#define STILL_AT 64
void kirby_still(uint8_t colour, bool ufo, StillKirby *k); // with that spray paint, also one of ours
// Draws the first picture of an animation, its origin at (x, y), inside the given box of the atlas.
typedef struct {
    int x, y, w, h;
} Box;
void sprite_draw(Anim a, const uint16_t *pal, Box clip, int x, int y);
void sprite_draw_still(Anim a, const StillKirby *k, Box clip, int x, int y);

// --- map_state.c: what the game knows.
#define STEADY 13 // frames until a change is shown; rollback goes back 12 at most
enum { ROOM_NORMAL, ROOM_BIG, ROOM_STAR };
enum { UNSEEN, SEEN, DONE }; // DONE: every chest opened
enum { AREA_HIDDEN, AREA_NO_MAP, AREA_MAPPED };
typedef struct {
    uint16_t id;
    uint8_t area, type, col, row; // position in 8 px tiles
} Room;
typedef struct {
    uint16_t room; // id
    uint8_t area; // NO_AREA: a room that no map has
    int16_t index; // in rooms[], or -1
    uint8_t ability, color;
    bool ufo;
} KirbyView;
typedef struct {
    uint16_t to; // room id
    int16_t index; // in rooms[], or -1
    uint8_t area;
} Exit;
#define EXITS 12

extern Room rooms[ROOMS];
extern uint16_t area_first[AREAS];
extern uint8_t area_count[AREAS];
typedef struct {
    bool playing; // a level is running
    KirbyView kirby[MAP_PLAYERS];
    uint8_t seen[ROOMS]; // UNSEEN, SEEN, DONE
    uint8_t area[AREAS]; // AREA_*
    uint16_t shards; // bit = shard found
    uint16_t doors, lines; // world map, bit d = door d visited, connected
    uint8_t exits; // out of the room of the local player
    Exit exit[EXITS];
    uint32_t version; // rises when seen, area, shards, doors or lines change
} Known;
extern Known known;

bool state_init(void);
void state_reset(void);
bool state_update(uint8_t local); // true if anything above changed
int room_find(uint16_t id);
bool area_map_found(uint8_t area);
uint16_t area_map_room(uint8_t area); // the room with the map chest, 0 = none
uint16_t area_boss_room(uint8_t area);
uint8_t area_shard(uint8_t area);
bool room_switch(int i); // what is to be found there is a large switch, no chest

// --- map_tex.c: everything that ends up in the textures.
enum { CELL_NORMAL, CELL_BIG = 3, CELL_STAR = 6, CELL_CHEST = 9, CELL_SHARD, CELL_ROOMS = 13 };
Box cell_room(int cell);
Box cell_small(int cell); // of a normal room
Box cell_shrunk(int cell); // of a star, chest or shard room
Box cell_treasure(int size); // the chest in a room: 0 = big, 1 = normal, 2 = normal at the small scale
Box cell_path(int i);
Box cell_label(int i); // 0 boss, 1 goal, 2-10 areas 1-9
Box cell_badge(int area);
Box cell_exit(int dir, bool fresh); // dir: 0 up, then clockwise in steps of 45 degrees
Box cell_head(int slot);
Box cell_tag(int slot);
Box cell_note(int line);
enum { BTN_WORLD, BTN_AREA, BTN_ZOOM, BTN_FIND, BTN_LEAVE, BTN_COUNT };
Box cell_button(int b);
Box cell_title(bool world);
Box cell_area_tag(int area); // 12 px Chinese tag in the player list, 1-9
Box cell_side(bool right); // the triangles to the other areas, at the outer end of their cell
Box cell_corner(bool chosen); // top left corner of a frame
#define HEAD_X 16 // origin of a head in its cell
#define HEAD_Y 20

int text_columns(char c, const uint16_t **cols);

typedef struct {
    uint8_t x, y, cell; // in 16 px steps
} Path;
#define PATHS 128
extern Path path[PATHS];
extern int paths;

enum { VIEW_IDLE, VIEW_AREA, VIEW_WORLD };
typedef struct {
    uint8_t kind, area;
} View;

bool tex_init(uint16_t *back, uint16_t *atlas);
void tex_view(View v); // starts to prepare a view
bool tex_step(void); // a small part of that work; true when the view is ready
void tex_world_changed(void); // doors or lines changed: draw them again
void tex_area_changed(void); // paths appear once the map is found
bool tex_animate(void); // pulses and turns. True if something changed
bool tex_heads(const KirbyView k[MAP_PLAYERS]); // draws one head that changed. True if it did
Box tex_head_box(int slot); // the visible part of cell_head(), from its corner
Box tex_title_box(bool world);
int tex_text(Box cell, const char *s, const uint8_t *rgb); // width. rgb NULL: black on white, like the map's own
void tex_dirty(MapDrawList *out);
void atlas_put(int x, int y, uint16_t bgr555);

#ifdef MAP_TEST
int room_tile_of(int c, int i);
uint8_t path_tile_of(int i, int k);
bool pulse_matches(const uint8_t *pal);
#endif

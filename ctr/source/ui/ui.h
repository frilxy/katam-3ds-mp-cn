// The menus, drawn in the style of the game's own title and game select screens.
//
// Nothing here decides anything: a UiView says what to show, and touches come back as the number
// of a row or button. No 3DS header is needed; the host test draws the result into a picture.
#pragma once
#include "../map/map.h" // MapMemory

enum { UI_TEX_TOP, UI_TEX_BOTTOM, UI_TEX_SPRITES, UI_TEX_COUNT };
extern const uint16_t ui_tex_w[UI_TEX_COUNT], ui_tex_h[UI_TEX_COUNT]; // RGBA5551, laid out like the map's
#define UI_SPARE_BYTES (2 * 2 * 512 * 256)

typedef enum {
    UI_TITLE,  // the logo; rows below
    UI_ROWS,   // a list to choose from, with `text` about it on the top screen
    UI_WINDOW, // `text` in a window, buttons below. progress >= 0: with a bar
    UI_ASK,    // the same as a question
    UI_NUMBER, // a question about `number`
    UI_LOBBY,
    UI_PLAY,   // bottom screen during a game: players if there are any, `below` or `alert`, buttons
    UI_BLACK,  // progress > 0: three dots, one of them lit
} UiKind;
typedef enum { UI_ICON_GAME, UI_ICON_ONLINE, UI_ICON_SETTINGS, UI_ICON_NOTICE } UiIcon;

#define UI_ROWS_MAX 5
#define UI_BUTTONS 2
typedef struct {
    char label[20], value[24];
} UiRow;
typedef struct {
    char key;       // A, B, S for START, or 0
    bool dim;       // cannot be used now
    char label[20]; // "" = no button
} UiButton;
typedef struct {
    bool present, cpu, local;
    bool starts; // is the one who presses START
    char tag[MAP_TAG_MAX + 1];
    int16_t ping_ms; // -1 = not known
} UiPlayer;

typedef struct { // set to 0 before filling it in: two views are compared as bytes
    UiKind kind;
    UiIcon icon;
    int rows, cursor, progress, number;
    char title[40], text[256];
    char help[72];   // one line at the foot of the top screen
    char below[160]; // in a window on the bottom screen
    char alert[200]; // something went wrong: at the foot of the top screen, in UI_PLAY instead of `below`
    UiRow row[UI_ROWS_MAX];
    UiButton button[UI_BUTTONS];
    UiPlayer player[MAP_PLAYERS];
} UiView;

// Simple pictures of its own, until the ROM has been read. The textures stay in use until the next
// ui_init(); spare is UI_SPARE_BYTES of ordinary memory.
void ui_init(uint16_t *const texels[UI_TEX_COUNT], uint16_t *spare);
// Changes to the game's art. False: not a ROM this knows. Then call ui_art_step() until it returns
// false; the old picture stays until then. mem->rom must stay in place as long.
bool ui_art_begin(const MapMemory *mem);
bool ui_art_step(void);
bool ui_art_ready(void); // the art is the game's

enum { UI_NOTHING = -1, UI_ROW = 0, UI_BUTTON = 16 }; // UI_ROW + i, UI_BUTTON + i
// Once per screen frame. Returns what was tapped: the finger went down and up on it.
int ui_update(const UiView *v, const MapInput *touch);

typedef MapQuad UiQuad; // tex is one of the above
#define UI_QUADS 16
typedef struct {
    UiQuad quads[UI_QUADS];
    int count;
} UiList;
UiList ui_list(bool bottom);
// Texel rows written since the last call; from == to means none.
void ui_dirty(uint16_t from[UI_TEX_COUNT], uint16_t to[UI_TEX_COUNT]);

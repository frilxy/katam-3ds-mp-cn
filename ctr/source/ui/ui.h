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
    UI_LOBBY,  // the players; `text` below them, or a bar with progress >= 0. Rows and buttons, or `below`
    UI_PLAY,   // bottom screen during a game: players if there are any, `below` or `alert`, buttons. Another icon: another page
    UI_BLACK,  // progress > 0: three dots, one of them lit
} UiKind;
typedef enum { UI_ICON_GAME, UI_ICON_ONLINE, UI_ICON_SETTINGS, UI_ICON_NOTICE } UiIcon;

#define UI_ROWS_MAX 6
#define UI_BUTTONS 2
typedef struct {
    char label[28], value[24];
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
    int rows, cursor, progress, number; // cursor -1: no row is chosen
    char title[40], text[256];
    char help[72];   // one line at the foot of the top screen
    char below[160]; // in a window on the bottom screen
    char alert[200]; // something went wrong: at the foot of the top screen, in UI_PLAY instead of `below`
    UiRow row[UI_ROWS_MAX];
    UiButton button[UI_BUTTONS];
    UiPlayer player[MAP_PLAYERS];
} UiView;

// The textures stay in use until the next ui_init(); spare is UI_SPARE_BYTES of ordinary memory.
void ui_init(uint16_t *const texels[UI_TEX_COUNT], uint16_t *spare);
// The look, all at once; before the first one only UI_BLACK can be shown. NULL: simple pictures of its own, for
// messages without a ROM. False: not a ROM this knows, nothing has changed. mem is not needed afterwards.
bool ui_art(const MapMemory *mem);
bool ui_art_ready(void); // the art is the game's

enum { UI_NOTHING = -1, UI_ROW = 0, UI_BUTTON = 16 }; // UI_ROW + i, UI_BUTTON + i
// Once per screen frame. Returns what was tapped: the finger went down and up on it.
int ui_update(const UiView *v, const MapInput *touch);
// UI_PLAY appears while the game runs, so ui_update() only notes what to draw. Then call ui_page_step(), a
// small part each time, until it returns false; the next picture may go on with it. The texture changes
// all at once with the last part. ui_page_ready(): false while it still shows another page; touches do not
// count until then. Of a page that stays, a changed line or button just appears a little later.
// ui_page_opened(): before ui_update(), if the bottom screen showed something else until now.
bool ui_page_step(void);
bool ui_page_ready(void);
void ui_page_opened(void);

typedef MapQuad UiQuad; // tex is one of the above
#define UI_QUADS 16
typedef struct {
    UiQuad quads[UI_QUADS];
    int count;
} UiList;
UiList ui_list(bool bottom);
// Texel rows written since the last call; from == to means none.
void ui_dirty(uint16_t from[UI_TEX_COUNT], uint16_t to[UI_TEX_COUNT]);

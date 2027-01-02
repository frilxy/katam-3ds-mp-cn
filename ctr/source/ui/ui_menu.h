// What the menus of ../menu.h look like as a UiView, and what a touch means to them.
#pragma once
#include "../menu.h"
#include "ui.h"

typedef struct {
    const Config *cfg;
    const NifLobby *lobby;
    NifState net;
    int number;          // the question about it lies over every menu; -1 = none
    bool number_early;   // it has just appeared and takes no answer yet, see LINK_WAIT_MS
    const char *link;    // state of the debug link, one sentence
    const char *version; // whole in the settings, up to the comma on the main menu
    const char *alert;   // NULL or "" = none
    const char *update;  // a newer version is out: the foot line of the main menu. NULL or "" = none
} UiState;

void ui_from_menu(UiView *v, const Menu *m, const UiState *s);
const char *ui_status_text(const char *status);
// A page of its own: a problem with the ROM, a failed save. a, b: labels of the buttons, NULL = none.
void ui_page(UiView *v, const char *title, const char *text, const char *a, const char *b);
void ui_black(UiView *v, int busy);
// Lays a question over the bottom screen of any view: Yes comes back as UI_BUTTON, No as UI_BUTTON + 1, a tap beside it as
// UI_BESIDE, which has to mean No. cursor: the answer with the star, 0 or 1.
void ui_ask(UiView *v, const char *text, const char *line, const char *yes, const char *no, int cursor);

// While the game is on the top screen, for ui_draw_bottom(). lobby NULL: single player.
typedef struct {
    const NifLobby *lobby;
    uint8_t cpu_mask;
    bool hosting;       // this console holds a local game, which ends with it
    bool saving;        // the save that is played is on this console
    bool ask;           // "Leave the current game?" is open
    int cursor;         // the answer with the star, 0 = Yes; -1: only touch answers
    const char *notice; // NULL or "" = none
    bool trouble;       // it is about a problem
    uint8_t dropped;    // it is about these players, bit by slot
    int waiting;        // the game stands still, which is told when there is no other notice: slot + 1, or -1 = the own connection is gone
} UiOver;
void ui_over(UiView *v, const UiOver *o); // what lies over the map
void ui_leave(UiView *v, const UiOver *o); // the same question as a page, where there is no map
// report: what the button says while a report is being made, or NULL. hints: two lines at most, or NULL.
void ui_players(UiView *v, const NifLobby *lobby, uint8_t cpu_mask, int ping_ms, const char *report, const char *hints, const char *alert);
// The bottom screen in the collection room, which is a part of the game. back: the bit of the 3DS button that is its B.
void ui_room(UiView *v, const NifLobby *lobby, int back, const char *alert);
// The buttons (MK_*) that a tap stands for. A tap on a row moves the cursor there first.
unsigned ui_keys(const UiView *v, int tapped, Menu *m);

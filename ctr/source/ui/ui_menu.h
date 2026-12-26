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
    const char *version; // shown in the settings only
    const char *alert;   // NULL or "" = none
} UiState;

void ui_from_menu(UiView *v, const Menu *m, const UiState *s);
// A page of its own: a problem with the ROM, a failed save. a, b: labels of the buttons, NULL = none.
void ui_page(UiView *v, const char *title, const char *text, const char *a, const char *b);
void ui_black(UiView *v, int busy);
// While the game is on the top screen, for ui_draw_bottom(). lobby NULL: single player.
void ui_leave(UiView *v, const NifLobby *lobby);
// report: what the button says while a report is being made, or NULL. hints: two lines at most, or NULL.
void ui_players(UiView *v, const NifLobby *lobby, uint8_t cpu_mask, int ping_ms, const char *report, const char *hints, const char *alert);
// The buttons (MK_*) that a tap stands for. A tap on a row moves the cursor there first.
unsigned ui_keys(const UiView *v, int tapped, Menu *m);

#include "ui_menu.h"
#include <stdio.h>
#include <string.h>

#define SET(field, ...) snprintf(v->field, sizeof v->field, __VA_ARGS__)

static void begin(UiView *v, UiKind kind, UiIcon icon, const char *title) {
    memset(v, 0, sizeof *v);
    v->kind = kind, v->icon = icon, v->progress = -1, v->number = -1;
    SET(title, "%s", title);
}

static void row(UiView *v, const char *label, const char *value) {
    if (v->rows == UI_ROWS_MAX) return;
    SET(row[v->rows].label, "%s", label);
    SET(row[v->rows].value, "%s", value);
    v->rows++;
}

static void button(UiView *v, int i, char key, const char *label, bool dim) {
    v->button[i].key = key, v->button[i].dim = dim;
    SET(button[i].label, "%s", label);
}

static void players(UiView *v, const NifLobby *l, uint8_t cpu_mask, int ping_ms, bool in_lobby) {
    for (int i = 0; i < APP_PLAYERS; i++) {
        const NifPlayer *p = &l->player[i];
        UiPlayer *u = &v->player[i];
        u->present = p->present, u->cpu = (cpu_mask >> i & 1) || (!in_lobby && !p->present); // in play nobody is waited for
        u->local = i == l->local_slot, u->starts = in_lobby && i == l->leader_slot;
        u->ping_ms = (int16_t)(u->local && ping_ms >= 0 ? ping_ms : p->ping_ms > 9999 ? 9999 : p->ping_ms);
        if (p->present) snprintf(u->tag, sizeof u->tag, "%s", p->tag);
    }
}

static void main_menu(UiView *v, int cursor) {
    static const char *const help[] = {"One player and three CPU Kirbys", "Play online with up to four players", "Nametag, picture and tests"};
    begin(v, UI_TITLE, UI_ICON_GAME, "");
    row(v, "SINGLE PLAYER", "");
    row(v, "MULTIPLAYER", "");
    row(v, "SETTINGS", "");
    SET(help, "%s", help[cursor]);
    button(v, 0, 'S', "Quit", false);
}

static void online(UiView *v, const Config *cfg, int cursor) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Multiplayer");
    row(v, cfg->server[0] ? "CONNECT" : "ENTER ADDRESS", cfg->server);
    row(v, "CHANGE ADDRESS", "");
    row(v, "BACK", "");
    SET(text, "%s", "Ask the host for their address. It looks like\n203.0.113.5\nor, with a port,\n203.0.113.5:27885");
    SET(help, "%s", cursor == 2 ? "To the first screen" : cursor == 1 || !cfg->server[0] ? "Type the address of the host" : "Join the game at this address");
}

static void lobby(UiView *v, const UiState *s) {
    const NifLobby *l = s->lobby;
    bool starting = s->net == NIF_STARTING;
    begin(v, UI_LOBBY, UI_ICON_ONLINE, "Lobby");
    players(v, l, 0, -1, true);
    if (starting) SET(help, "Sharing the save"), v->progress = l->start_percent;
    else if (l->can_start) SET(help, "Everyone here? Press START to begin");
    else if (l->leader_slot >= 0 && l->leader_slot == l->local_slot) SET(help, "Waiting for a second player");
    else if (l->leader_slot >= 0) SET(help, "Waiting for player %d to press START", l->leader_slot + 1);
    SET(below, "Server %s\nEveryone needs the same ROM and the same version.", s->cfg->server);
    button(v, 0, 'S', "Begin", !l->can_start || starting);
    button(v, 1, 'B', "Leave", false);
}

static void settings(UiView *v, const UiState *s, int cursor) {
    static const char *const text[] = {
        "The name that others see above your Kirby. Up to 12 letters and numbers.",
        NULL,
        "For testing: sends logs to a computer in your own network.",
        "Measures how far back this console can replay in time. Takes up to 90 seconds.",
        "To the first screen."};
    static const char *const picture[] = {
        [PICTURE_WIDE] = "Wide: the whole screen, one pixel for one. You see more of each room.",
        [PICTURE_BIG] = "The original's view, enlarged one and a half times.",
        [PICTURE_SMALL] = "The original's view in its original size."};
    const Config *cfg = s->cfg;
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "Settings");
    row(v, "NAMETAG", cfg->tag[0] ? cfg->tag : "not set");
    row(v, "PICTURE", picture_name[cfg->picture]);
    row(v, "DEBUG LINK", cfg->mac_link ? "on" : "off");
    row(v, "SPEED TEST", "");
    row(v, "BACK", "");
    SET(text, "%s", cursor == 1 ? picture[cfg->picture] : text[cursor]);
    SET(help, "%s", s->version ? s->version : "");
}

static void debug_link(UiView *v, const UiState *s) {
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "Debug link");
    row(v, "DEBUG LINK", s->cfg->mac_link ? "on" : "off");
    if (s->cfg->mac_link) row(v, "FORGET COMPUTER", "");
    row(v, "BACK", "");
    SET(text, "For testing: sends logs to a computer in your own network. It can only read. First start devlink.py pair there.");
    SET(help, "%s", s->link);
}

static void ui_continue(UiView *v, const char *text, const char *const label[2], const char *const value[2]) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Continue which game?");
    for (int i = 0; i < 2; i++) row(v, label[i], value[i]);
    SET(text, "%s", text);
    SET(help, "The other game is kept");
    button(v, 0, 'B', "Back", false);
}

void ui_from_menu(UiView *v, const Menu *m, const UiState *s) {
    int cursor = m->cursor;
    if (s->number >= 0) {
        begin(v, UI_NUMBER, UI_ICON_NOTICE, "Pair with this computer?");
        v->number = s->number;
        SET(text, "Does the computer show this number?");
        button(v, 0, 'A', "Yes, the same", s->number_early);
        button(v, 1, 'B', "No", s->number_early);
        return;
    }
    switch (m->screen) {
    case SCR_MAIN: case SCR_GAME: main_menu(v, cursor < 3 ? cursor : 0); break;
    case SCR_ONLINE: online(v, s->cfg, cursor); break;
    case SCR_CONNECTING:
        begin(v, UI_WINDOW, UI_ICON_ONLINE, "Connecting");
        SET(text, "Looking for the server at\n%s", s->cfg->server);
        button(v, 0, 'B', "Leave", false);
        break;
    case SCR_LOBBY: lobby(v, s); break;
    case SCR_SETTINGS: settings(v, s, cursor < 5 ? cursor : 0); break;
    case SCR_LINK: debug_link(v, s); break;
    case SCR_FORGET:
        begin(v, UI_ASK, UI_ICON_NOTICE, "Forget computer?");
        SET(text, "The console will then look for a computer again, and you will have to compare a number.");
        button(v, 0, 'A', "Forget", false);
        button(v, 1, 'B', "Keep", false);
        break;
    case SCR_CONTINUE: {
        const char *const label[2] = {m->choice[0].label, m->choice[1].label}, *const value[2] = {m->choice[0].value, m->choice[1].value};
        ui_continue(v, m->choice_text, label, value);
        break;
    }
    case SCR_MESSAGE:
        begin(v, UI_WINDOW, UI_ICON_NOTICE, "Notice");
        SET(text, "%s", m->message);
        button(v, 0, 'A', "OK", false);
        break;
    }
    v->cursor = cursor;
    if (s->alert) SET(alert, "%s", s->alert);
}

void ui_page(UiView *v, const char *title, const char *text, const char *a, const char *b) {
    begin(v, UI_WINDOW, UI_ICON_NOTICE, title);
    SET(text, "%s", text);
    if (a) button(v, 0, 'A', a, false);
    if (b) button(v, a ? 1 : 0, 'B', b, false);
}

void ui_black(UiView *v, int busy) {
    begin(v, UI_BLACK, UI_ICON_GAME, "");
    v->progress = busy;
}

void ui_leave(UiView *v, const NifLobby *l) {
    begin(v, UI_PLAY, UI_ICON_NOTICE, "");
    if (l) players(v, l, 0, -1, false);
    SET(below, "%s", l ? "Leave the online game?\nThe CPU will play your Kirby." : "Leave the game?\nIt is paused.");
    button(v, 0, 0, "Leave", false);
    button(v, 1, 0, "Stay", false);
}

void ui_players(UiView *v, const NifLobby *l, uint8_t cpu_mask, int ping_ms, const char *report, const char *hints, const char *alert) {
    begin(v, UI_PLAY, UI_ICON_ONLINE, "");
    if (l) players(v, l, cpu_mask, ping_ms, false);
    button(v, 0, 0, report ? report : "Report problem", report != NULL);
    button(v, 1, 0, "Leave game", false);
    if (hints) SET(below, "%s", hints);
    if (alert) SET(alert, "%s", alert);
}

unsigned ui_keys(const UiView *v, int tapped, Menu *m) {
    if (tapped >= UI_BUTTON && tapped < UI_BUTTON + UI_BUTTONS) {
        char key = v->button[tapped - UI_BUTTON].key;
        return key == 'A' ? MK_A : key == 'B' ? MK_B : key == 'S' ? MK_START : 0;
    }
    if (tapped < UI_ROW || tapped >= UI_ROW + v->rows) return 0;
    m->cursor = tapped - UI_ROW;
    return MK_A;
}

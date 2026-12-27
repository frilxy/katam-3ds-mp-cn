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
    static const char *const help[] = {"One player and three CPU Kirbys", "Play online with up to four players", "Name, picture and tests"};
    begin(v, UI_TITLE, UI_ICON_GAME, "");
    row(v, "SINGLE PLAYER", "");
    row(v, "MULTIPLAYER", "");
    row(v, "SETTINGS", "");
    SET(help, "%s", help[cursor]);
    button(v, 0, 'S', "Quit", false);
}

static void online(UiView *v, const Config *cfg, int cursor) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Multiplayer");
    row(v, cfg->server[0] ? "JOIN" : "ENTER ADDRESS", cfg->server);
    if (cfg->server[0]) row(v, "EDIT ADDRESS", "");
    row(v, "BACK", "");
    SET(text, "%s", "Ask the host for their address,\nfor example 203.0.113.5\nor 203.0.113.5:27885");
    SET(help, "%s", cursor == v->rows - 1 ? "Back to the first screen" : cursor == 1 || !cfg->server[0] ? "Type the address of the host" : "Join the game at this address");
}

static void menu_rows_of(UiView *v, const Menu *m, const Config *cfg);

static void lobby(UiView *v, const Menu *m, const UiState *s) {
    const NifLobby *l = s->lobby;
    bool starting = s->net == NIF_STARTING, unchosen = m->host && m->games && m->game_now < 0;
    begin(v, UI_LOBBY, UI_ICON_ONLINE, "Lobby");
    players(v, l, 0, -1, true);
    if (starting) SET(help, "Sharing the save"), v->progress = l->start_percent;
    else if (l->can_start && unchosen) SET(help, "Choose a game first");
    else if (l->can_start) SET(help, "Everyone here? Press START to begin");
    else if (l->leader_slot >= 0 && l->leader_slot == l->local_slot) SET(help, "Waiting for a second player");
    else if (l->leader_slot >= 0) SET(help, "Waiting for player %d to press START", l->leader_slot + 1);
    if (m->host) {
        menu_rows_of(v, m, s->cfg);
        menu_game_text(m, v->text, sizeof v->text);
    } else {
        if (l->leader_slot >= 0 && l->player[l->leader_slot].present)
            SET(text, "%s's game will be played.\nYour own save is not changed.", l->player[l->leader_slot].tag);
        SET(below, "Server %s\nEveryone needs the same ROM and the same version.", s->cfg->server);
    }
    button(v, 0, 'S', "Begin", !l->can_start || unchosen || starting);
    button(v, 1, 'B', "Leave", false);
}

static void settings(UiView *v, const UiState *s, int cursor) {
    static const char *const text[] = {
        "The name that others see above your Kirby. Up to 12 letters and numbers.",
        NULL,
        "Puts the multiplayer game into one of your three single player files, to go on playing alone.",
        "For testing: sends logs to a computer in your own network.",
        "Measures how far back this console can replay in time. Takes up to two minutes.",
        "An unofficial fan project. It contains no game data."};
    static const char *const picture[] = {
        [PICTURE_WIDE] = "Wide: the whole screen, one pixel for one. You see more of each room.",
        [PICTURE_BIG] = "The original's view, enlarged one and a half times.",
        [PICTURE_SMALL] = "The original's view in its original size."};
    const Config *cfg = s->cfg;
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "Settings");
    row(v, "NAME", cfg->tag[0] ? cfg->tag : "not set");
    row(v, "PICTURE", picture_name[cfg->picture]);
    row(v, "COPY SAVE", "");
    row(v, "DEBUG", cfg->mac_link ? "on" : "off");
    row(v, "SPEED TEST", "");
    row(v, "BACK", "");
    SET(text, "%s", cursor == 1 ? picture[cfg->picture] : text[cursor]);
    SET(help, "%s", s->version ? s->version : "");
}

static void debug_link(UiView *v, const UiState *s, int cursor) {
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "Debug");
    row(v, "DEBUG LINK", s->cfg->mac_link ? "on" : "off");
    if (s->cfg->mac_link) row(v, "FORGET COMPUTER", "");
    row(v, "BACK", "");
    SET(text, "%s\n\nFor testing: sends logs to a computer in your own network. It can only read. First start devlink.py pair there.", s->link);
    SET(help, "%s", cursor == v->rows - 1 ? "Back to the settings" : cursor ? "Pair with another computer" : "Send logs to a computer");
}

// The labels are those of the menu itself.
static void menu_rows_of(UiView *v, const Menu *m, const Config *cfg) {
    for (int i = 0, n = menu_rows(m, cfg); i < n; i++) {
        char label[sizeof v->row[0].label], value[sizeof v->row[0].value] = "";
        menu_row_text(m, cfg, i, label, sizeof label);
        if (m->screen == SCR_COPY && i < 3) menu_file_text(&m->saves.single.file[i], value, sizeof value);
        if (m->screen == SCR_LOBBY && m->game[i].from != GAME_NEW) {
            const SaveLook *l = m->game[i].from == GAME_OWN ? &m->saves.own : &m->saves.group;
            menu_file_text(m->game[i].from == GAME_SINGLE ? &m->saves.single.file[m->game[i].file] : &l->file[l->file_now], value, sizeof value);
        }
        row(v, label, value);
    }
}

static void copy_page(UiView *v, const Menu *m, const Config *cfg) {
    bool sure = m->screen == SCR_COPY_SURE;
    begin(v, UI_ROWS, sure ? UI_ICON_NOTICE : UI_ICON_SETTINGS, sure ? "Are you sure?" : "Copy save");
    menu_rows_of(v, m, cfg);
    menu_copy_text(m, v->text, sizeof v->text);
}

void ui_from_menu(UiView *v, const Menu *m, const UiState *s) {
    int cursor = m->cursor;
    if (s->number >= 0) {
        begin(v, UI_NUMBER, UI_ICON_NOTICE, "Pair with this computer?");
        v->number = s->number;
        SET(text, "Does the computer show this number?");
        button(v, 0, 'A', "Yes", s->number_early);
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
    case SCR_LOBBY: lobby(v, m, s); cursor = m->host ? m->game_now : 0; break;
    case SCR_SETTINGS: settings(v, s, cursor < 6 ? cursor : 0); break;
    case SCR_LINK: debug_link(v, s, cursor); break;
    case SCR_FORGET:
        begin(v, UI_ASK, UI_ICON_NOTICE, "Forget computer?");
        SET(text, "The console will then look for a computer again, and you will have to compare a number.");
        button(v, 0, 'A', "Forget", false);
        button(v, 1, 'B', "Keep", false);
        break;
    case SCR_COPY: case SCR_COPY_SURE: copy_page(v, m, s->cfg); break;
    case SCR_COPYING:
        begin(v, UI_WINDOW, UI_ICON_SETTINGS, "Copy save");
        SET(text, "Copying. Please do not switch off.");
        break;
    case SCR_MESSAGE:
        begin(v, UI_WINDOW, m->done ? UI_ICON_SETTINGS : UI_ICON_NOTICE, m->done ? "Done" : "Notice"); // a copy, from the settings
        SET(text, "%s", m->message);
        button(v, 0, 'A', "OK", false);
        break;
    }
    v->cursor = cursor;
    if (s->alert) SET(alert, "%s", s->alert);
    if (v->kind == UI_LOBBY && v->alert[0]) v->text[0] = 0; // they share the place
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
    if (m->screen == SCR_LOBBY) { // a tap only chooses
        m->game_now = tapped - UI_ROW;
        return MK_TAP;
    }
    m->cursor = tapped - UI_ROW;
    return MK_A;
}

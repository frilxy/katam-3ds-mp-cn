#include "ui_menu.h"
#include "../dropped.h"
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
        u->cpu = (cpu_mask >> i & 1) || (!in_lobby && !p->present); // in play nobody is waited for
        u->present = p->present && !u->cpu; // who dropped out keeps the name, in grey
        u->local = i == l->local_slot, u->starts = in_lobby && i == l->leader_slot;
        u->ping_ms = (int16_t)(u->local && ping_ms >= 0 ? ping_ms : p->ping_ms > 9999 ? 9999 : p->ping_ms);
        if (p->present) snprintf(u->tag, sizeof u->tag, "%s", p->tag);
    }
}

static void main_menu(UiView *v, const char *version) {
    begin(v, UI_TITLE, UI_ICON_GAME, "");
    if (version) SET(title, "%.*s", (int)strcspn(version, ","), version); // without the build
    row(v, "SINGLE PLAYER", "");
    row(v, "MULTIPLAYER", "");
    row(v, "SETTINGS", "");
    button(v, 0, 'S', "Quit", false);
}

static void multi(UiView *v, int cursor) {
    static const char *const text[] = {"One of you has to run the server.", "For players in the same room. No internet needed.", ""};
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Multiplayer");
    row(v, "INTERNET", "");
    row(v, "LOCAL PLAY", "");
    row(v, "BACK", "");
    SET(text, "%s", text[cursor]);
}

static void local(UiView *v, int cursor) {
    static const char *const text[] = {"You pick the save, the others join.", "Play on someone else's save.", ""};
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Local play");
    row(v, "HOST A GAME", "");
    row(v, "JOIN A GAME", "");
    row(v, "BACK", "");
    SET(text, "%s", text[cursor]);
}

static void nearby(UiView *v, const Menu *m) {
    char value[sizeof v->row[0].value];
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Games nearby");
    for (int i = 0; i < m->nears; i++) {
        row(v, m->near[i].tag, menu_near_value(&m->near[i], value, sizeof value));
        v->row[i].name = true;
        v->row[i].dim = m->near[i].fit != NIF_NEAR_FITS;
    }
    row(v, "BACK", "");
    menu_near_text(m, v->text, sizeof v->text);
}

static void connecting(UiView *v, const Menu *m, const Config *cfg) {
    begin(v, UI_WINDOW, UI_ICON_ONLINE, "Connecting");
    if (m->way == NIF_LOCAL_HOST) SET(text, "Opening the lobby...");
    else if (m->way == NIF_LOCAL_JOIN) SET(text, "Joining %s's game...", m->near_tag);
    else SET(text, "Looking for %s...", cfg->server);
    button(v, 0, 'B', "Cancel", false);
}

static void online(UiView *v, const Config *cfg, int cursor) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "Internet");
    row(v, cfg->server[0] ? "JOIN" : "ENTER ADDRESS", cfg->server);
    if (cfg->server[0]) row(v, "EDIT ADDRESS", "");
    row(v, "BACK", "");
    if (cursor == v->rows - 2) SET(text, "Ask the host for the address."); // to enter or to edit it
}

static void save_row(UiView *v, const char *name, const SaveEntry *e) { // e NULL: not a save
    char value[sizeof v->row[0].value] = "";
    if (e && e->damaged) snprintf(value, sizeof value, "Damaged");
    else if (e) snprintf(value, sizeof value, "%d%%", e->percent);
    row(v, name, value);
    v->row[v->rows - 1].name = e != NULL;
}

// The same about a save wherever it is: the box and the bar stay in their place from page to page.
static void save_text(UiView *v, const SaveEntry *e, bool played) { // played: also when and by whom
    char line[24 + sizeof e->who + 24] = "";
    if (!e) return;
    if (e->damaged) {
        SET(text, "%s\fThis save is damaged.", e->name);
        return;
    }
    if (played) {
        char date[24];
        menu_date(e->when, date, sizeof date);
        const char *with = date[0] ? " with " : "With ";
        snprintf(line, sizeof line, "%s%s%s", date, e->who[0] ? with : "", e->who);
        if (e->who[0] && !ui_fits(line))
            snprintf(line, sizeof line, "%s%s%.*s and others", date, with, (int)strcspn(e->who, ","), e->who);
        if (!ui_fits(line)) snprintf(line, sizeof line, "%s", date);
    }
    SET(text, "%s\fTreasure chests: %d of %d\nMirror shards: %d of %d%s%s", e->name, e->chests, KATAM_CHESTS, e->shards, KATAM_SHARDS, line[0] ? "\f" : "", line);
    v->progress = e->percent;
}

static void saves(UiView *v, const Menu *m) {
    begin(v, UI_ROWS, UI_ICON_GAME, "Saves");
    button(v, 0, 'X', "Edit", !menu_save(m, m->cursor));
    button(v, 1, 'B', "Back", false);
    if (!m->list) return; // for a moment
    for (int i = m->first; i <= m->list->count && v->rows < MENU_LIST_ROWS; i++) save_row(v, i ? m->list->entry[i - 1].name : "NEW SAVE", menu_save(m, i));
    v->row[0].dim = !m->first && (m->list->unreadable || !m->list->next_id);
    v->first = m->first, v->total = 1 + m->list->count;
    save_text(v, menu_save(m, m->cursor), true);
    if (m->list->unreadable) SET(alert, "Can't read the SD card.");
    else if (m->list->incomplete) SET(alert, "SD card full. Not all saves can be shown.");
}

static void save_edit(UiView *v, const Menu *m) {
    const SaveEntry *e = menu_save_by(m, m->save_edit);
    begin(v, UI_ROWS, UI_ICON_GAME, "Edit save");
    row(v, "RENAME", "");
    row(v, "COPY", "");
    row(v, "DELETE", "");
    row(v, "BACK", "");
    v->row[0].dim = v->row[1].dim = !e || e->damaged;
    save_text(v, e, false);
    if (!m->ask_delete || !e) return;
    char line[sizeof v->question.line];
    if (e->damaged) snprintf(line, sizeof line, "%s", e->name);
    else snprintf(line, sizeof line, "%s, %d%%", e->name, e->percent);
    ui_ask(v, "Delete this save for good?", line, "Yes", "No", m->ask_cursor);
}

static void lobby(UiView *v, const Menu *m, const UiState *s) {
    const NifLobby *l = s->lobby;
    bool starting = s->net == NIF_STARTING, unchosen = m->host && !m->save_id;
    begin(v, UI_LOBBY, UI_ICON_ONLINE, "Lobby");
    players(v, l, 0, -1, true);
    if (starting) SET(help, "Loading"), v->progress = l->start_percent;
    else if (l->can_start && unchosen) SET(help, "Choose a save");
    else if (l->can_start) SET(help, "Ready to start");
    else if (l->leader_slot >= 0 && l->leader_slot == l->local_slot) SET(help, "Waiting for players");
    else if (l->leader_slot >= 0) SET(help, "Waiting for %s to start", l->player[l->leader_slot].tag);
    if (m->host) {
        const SaveEntry *e = menu_chosen(m);
        save_row(v, e ? e->name : unchosen ? "CHOOSE SAVE" : "NEW SAVE", e);
    } else {
        if (l->leader_slot >= 0 && l->player[l->leader_slot].present)
            SET(text, "Playing on %s's save.", l->player[l->leader_slot].tag);
        if (m->way == NIF_INTERNET) SET(below, "Server: %s", s->cfg->server);
    }
    button(v, 0, 'S', "Begin", !l->can_start || starting);
    button(v, 1, 'B', "Leave", false);
}

static void settings(UiView *v, const UiState *s, int cursor) {
    static const char *const text[] = {
        "Shown above your Kirby in multiplayer.",
        NULL,
        "Only for testing.",
        "Checks if this console is fast enough for online play. Takes about two minutes.",
        "Unofficial fan project. Contains no game data."};
    static const char *const picture[] = {
        [PICTURE_WIDE] = "Fills the screen and shows more of the room.",
        [PICTURE_BIG] = "The original view, enlarged.",
        [PICTURE_SMALL] = "The original view and size."};
    const Config *cfg = s->cfg;
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "Settings");
    row(v, "NAME", cfg->tag[0] ? cfg->tag : "Not set");
    row(v, "PICTURE", picture_name[cfg->picture]);
    row(v, "DEBUG", cfg->mac_link ? "On" : "Off");
    row(v, "SPEED TEST", "");
    row(v, "BACK", "");
    SET(text, "%s", cursor == 1 ? picture[cfg->picture] : text[cursor]);
    SET(help, "%s", s->version ? s->version : "");
}

static void debug_link(UiView *v, const UiState *s, int cursor) {
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "Debug");
    row(v, "DEBUG LINK", s->cfg->mac_link ? "On" : "Off");
    if (s->cfg->mac_link) row(v, "FORGET COMPUTER", "");
    row(v, "WIRELESS TEST", "");
    row(v, "BACK", "");
    const bool test = cursor == v->rows - 2;
    if (test) SET(text, "Start it on two consoles.");
    else if (!strcmp(s->link, "Off") || !strncmp(s->link, "Looking for", 11)) SET(text, "Sends logs to your computer.\nRun devlink.py pair there first.");
    else SET(text, "%s", s->link);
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
    case SCR_MAIN: case SCR_GAME: main_menu(v, s->version); break;
    case SCR_MULTI: multi(v, cursor < 3 ? cursor : 0); break;
    case SCR_ONLINE: online(v, s->cfg, cursor); break;
    case SCR_LOCAL: local(v, cursor < 3 ? cursor : 0); break;
    case SCR_NEAR: nearby(v, m); break;
    case SCR_CONNECTING: connecting(v, m, s->cfg); break;
    case SCR_LOBBY: lobby(v, m, s); cursor = 0; break;
    case SCR_SETTINGS: settings(v, s, cursor < 5 ? cursor : 0); break;
    case SCR_LINK: debug_link(v, s, cursor); break;
    case SCR_FORGET:
        begin(v, UI_ASK, UI_ICON_NOTICE, "Forget computer?");
        SET(text, "You'll have to pair again.");
        button(v, 0, 'A', "Forget", false);
        button(v, 1, 'B', "Keep", false);
        break;
    case SCR_SAVES: saves(v, m); cursor -= m->first; break;
    case SCR_SAVE_EDIT: save_edit(v, m); break;
    case SCR_MESSAGE:
        begin(v, UI_WINDOW, UI_ICON_NOTICE, "Notice");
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

void ui_ask(UiView *v, const char *text, const char *line, const char *yes, const char *no, int cursor) {
    v->ask = true;
    v->question.cursor = cursor;
    SET(question.text, "%s", text);
    SET(question.line, "%s", line);
    SET(question.answer[0].label, "%s", yes);
    SET(question.answer[1].label, "%s", no);
}

// What leaving means, in one line. The save may get another design: then only this changes.
static const char *leaving(const UiOver *o) {
    const uint8_t here = o->lobby ? people_here(o->lobby, o->cpu_mask) : 0;
    if (!(here & (here - 1))) return "Unsaved progress will be lost."; // nobody else plays
    return o->hosting ? "This ends the game for everyone." : o->saving ? "The others can still play, but not save." : "The CPU takes over your Kirby.";
}

#define LEAVE_QUESTION "Leave the current game?"

void ui_over(UiView *v, const UiOver *o) {
    begin(v, UI_OVER, UI_ICON_NOTICE, "");
    ui_ask(v, LEAVE_QUESTION, leaving(o), "Yes", "No", o->cursor);
    v->ask = o->ask;
    if (o->waiting < 0) SET(below, "Reconnecting...");
    if (o->waiting > 0 && o->lobby) {
        const int i = o->waiting - 1;
        SET(before, "Waiting for");
        SET(player[i].tag, "%s", o->lobby->player[i].tag);
        SET(news[i], "...");
    }
    if (o->waiting) return;
    if (!o->notice || !*o->notice) return;
    if (o->trouble) SET(alert, "%s", o->notice);
    else if (!o->dropped) SET(below, "%s", o->notice);
    for (int i = 0; i < APP_PLAYERS && o->dropped && o->lobby; i++) {
        const NifPlayer *p = &o->lobby->player[i];
        if (!(o->dropped >> i & 1)) continue;
        SET(player[i].tag, "%s", p->tag);
        SET(news[i], "%s", p->gone == NIF_LEFT ? "left." : "dropped out.");
    }
}

void ui_leave(UiView *v, const UiOver *o) {
    begin(v, UI_PLAY, UI_ICON_NOTICE, "");
    if (o->lobby) players(v, o->lobby, o->cpu_mask, -1, false);
    SET(below, LEAVE_QUESTION "\n%s", leaving(o));
    button(v, 0, 0, "Yes", false);
    button(v, 1, 0, "No", false);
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
    if (v->ask) { // delete a save?
        if (tapped == UI_BUTTON) m->ask_cursor = 0;
        return tapped == UI_BUTTON ? MK_A : tapped == UI_BUTTON + 1 || tapped == UI_BESIDE ? MK_B : 0;
    }
    if (tapped >= UI_BUTTON && tapped < UI_BUTTON + UI_BUTTONS) {
        char key = v->button[tapped - UI_BUTTON].key;
        return key == 'A' ? MK_A : key == 'B' ? MK_B : key == 'S' ? MK_START : key == 'X' ? MK_X : 0;
    }
    if (tapped < UI_ROW || tapped >= UI_ROW + v->rows) return 0;
    if (m->screen == SCR_SAVES && m->cursor != m->first + tapped - UI_ROW) { // the first tap chooses, the second one plays
        m->cursor = m->first + tapped - UI_ROW;
        return MK_TAP;
    }
    if (m->screen == SCR_SAVES) return MK_A;
    m->cursor = tapped - UI_ROW;
    m->near_chosen = true;
    return MK_A;
}

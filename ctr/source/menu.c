#include "menu.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void go(Menu *m, Screen s) {
    m->screen = s;
    m->cursor = 0;
}

// To the screen before this one, on the row that led here.
static void go_back(Menu *m) {
    static const struct { Screen to; int row; } from[] = {
        [SCR_MULTI] = {SCR_MAIN, 1}, [SCR_ONLINE] = {SCR_MULTI, 0}, [SCR_LOCAL] = {SCR_MULTI, 1}, [SCR_NEAR] = {SCR_LOCAL, 1},
        [SCR_SETTINGS] = {SCR_MAIN, 2}, [SCR_BUTTONS] = {SCR_SETTINGS, 2}, [SCR_LINK] = {SCR_SETTINGS, 3}, [SCR_FORGET] = {SCR_LINK, 1},
        [SCR_CREDITS] = {SCR_SETTINGS, 5}};
    int row = from[m->screen].row;
    go(m, from[m->screen].to);
    m->cursor = row;
}

void menu_init(Menu *m) { memset(m, 0, sizeof *m); }

void menu_message(Menu *m, Screen back_to, const char *text) {
    m->back_row = m->screen == back_to ? m->cursor : 0;
    snprintf(m->message, sizeof m->message, "%s", text);
    m->back_to = back_to;
    go(m, SCR_MESSAGE);
}

// Where a session was chosen.
static Screen origin(const Menu *m) { return m->way == NIF_LOCAL_HOST ? SCR_LOCAL : m->way == NIF_LOCAL_JOIN ? SCR_NEAR : SCR_ONLINE; }

static void to_near(Menu *m) { // a new look around
    go(m, SCR_NEAR);
    m->nears = -1;
    m->near_chosen = false;
}

static void to_origin(Menu *m) {
    if (origin(m) == SCR_NEAR) to_near(m);
    else go(m, origin(m));
}

static unsigned to_saves(Menu *m, SavesFor what) { // the list, read again: the card may have changed
    go(m, SCR_SAVES);
    m->saves_for = what;
    m->list = NULL;
    m->first = 0;
    m->save_busy = m->ask_delete = false;
    return ACT_LOOK;
}

void menu_room_over(Menu *m) { go(m, SCR_LOBBY); }

unsigned menu_game_over(Menu *m, bool online, const char *why) {
    if (!online) m->list = NULL; // out of date
    if (why) menu_message(m, online ? origin(m) : SCR_SAVES, why);
    else if (online) to_origin(m);
    else return to_saves(m, SAVES_PLAY);
    return 0;
}

int menu_rows(const Menu *m, const Config *cfg) {
    switch (m->screen) {
    case SCR_MAIN: case SCR_MULTI: case SCR_LOCAL: return 3;
    case SCR_NEAR: return (m->nears > 0 ? m->nears : 0) + 1;
    case SCR_ONLINE: return cfg->server[0] ? 3 : 2; // nothing to edit without an address
    case SCR_SETTINGS: return 6; // and B, as in the list of saves
    case SCR_BUTTONS: return GAME_BUTTONS;
    case SCR_LOBBY: return m->host ? 1 : 0;
    case SCR_LINK: return cfg->mac_link ? 4 : 3;
    case SCR_SAVES: return m->list ? 1 + m->list->count : 0;
    case SCR_SAVE_EDIT: return 4;
    default: return 0;
    }
}

void menu_row_text(const Menu *m, const Config *cfg, int row, char *out, size_t size) {
    static const char *const main_rows[] = {"Single Player", "Multiplayer", "Settings"}, *const multi_rows[] = {"Internet", "Local play"},
                      *const local_rows[] = {"Host a game", "Join a game"};
    out[0] = 0;
    if (row < 0 || row >= menu_rows(m, cfg)) return;
    static const char *const edit_rows[] = {"Rename", "Copy", "Delete"};
    if (m->screen == SCR_LOBBY || m->screen == SCR_SAVES) {
        const SaveEntry *e = m->screen == SCR_LOBBY ? menu_chosen(m) : menu_save(m, row);
        snprintf(out, size, "%s", e ? e->name : m->screen == SCR_LOBBY && !m->save_id ? "Choose save" : "New save");
    } else if (m->screen == SCR_SAVE_EDIT && row < 3) {
        snprintf(out, size, "%s", edit_rows[row]);
    } else if (m->screen == SCR_MAIN) {
        snprintf(out, size, "%s", main_rows[row]);
    } else if (m->screen == SCR_BUTTONS) {
        const int which = buttons_in_row(row);
        snprintf(out, size, "%s: %s", buttons_label(which), buttons_name(cfg->button[which]));
    } else if (m->screen == SCR_SETTINGS) {
        if (row == 0) snprintf(out, size, "Nametag: %s", cfg->tag[0] ? cfg->tag : "(not set)");
        else if (row == 1) snprintf(out, size, "Picture: %s", picture_name[cfg->picture]);
        else if (row == 3) snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
        else snprintf(out, size, "%s", row == 2 ? "Buttons" : row == 4 ? "Speed test" : "Credits");
    } else if (row == menu_rows(m, cfg) - 1) {
        snprintf(out, size, "Back");
    } else if (m->screen == SCR_MULTI || m->screen == SCR_LOCAL) {
        snprintf(out, size, "%s", (m->screen == SCR_MULTI ? multi_rows : local_rows)[row]);
    } else if (m->screen == SCR_NEAR) {
        snprintf(out, size, "%s", m->near[row].tag);
    } else if (m->screen == SCR_ONLINE) {
        if (row == 1) snprintf(out, size, "Edit address");
        else if (cfg->server[0]) snprintf(out, size, "Connect to %s", cfg->server);
        else snprintf(out, size, "Enter address");
    } else if (m->screen == SCR_LINK) {
        if (row == 0) snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
        else snprintf(out, size, row == 1 && cfg->mac_link ? "Forget this computer" : "Wireless test");
    }
}

// --- Games nearby ----------------------------------------------------------------------

bool menu_near(Menu *m, const NifNear *games, int count) {
    if (m->screen != SCR_NEAR) return false;
    const bool on_game = m->cursor < m->nears;
    const uint32_t id = on_game ? m->near[m->cursor].id : 0;
    if (count > NIF_NEAR_MAX) count = NIF_NEAR_MAX;
    m->nears = count;
    for (int i = 0; i < count; i++) m->near[i] = games[i];
    if (count <= 0) m->near_chosen = false; // the first one to appear is a new choice
    m->cursor = count > 0 ? count : 0;      // Back, also if the chosen game is gone: another one must not take its place
    for (int i = count - 1; i >= 0; i--)
        if (m->near_chosen ? on_game && games[i].id == id : games[i].fit == NIF_NEAR_FITS) m->cursor = i;
    return on_game != (m->cursor < m->nears) || (on_game && m->near[m->cursor].id != id);
}

const char *menu_near_value(const NifNear *n, char *out, size_t size) {
    static const char *const why[] = {[NIF_NEAR_ROM] = "不匹配", [NIF_NEAR_BUILD] = "不匹配", [NIF_NEAR_FULL] = "已满", [NIF_NEAR_STARTED] = "游戏中"};
    if (n->fit == NIF_NEAR_FITS) snprintf(out, size, "%d/%d", n->players, APP_PLAYERS);
    else snprintf(out, size, "%s", why[n->fit]);
    return out;
}

void menu_near_text(const Menu *m, char *out, size_t size) {
    static const char *const why[] = {
        [NIF_NEAR_ROM] = "%s 的 ROM 不同。",
        [NIF_NEAR_BUILD] = "%s 的版本不同。"};
    if (m->nears <= 0) {
        snprintf(out, size, "正在搜索附近的房间...");
    } else if (m->cursor >= m->nears) {
        out[0] = 0;
    } else {
        const NifNear *n = &m->near[m->cursor];
        if (n->fit == NIF_NEAR_ROM || n->fit == NIF_NEAR_BUILD) snprintf(out, size, why[n->fit], n->tag);
        else out[0] = 0; // the row says it all
    }
}

// --- Saves -----------------------------------------------------------------------------

const SaveEntry *menu_save(const Menu *m, int row) { return m->list && row > 0 && row <= m->list->count ? &m->list->entry[row - 1] : NULL; }

const SaveEntry *menu_save_by(const Menu *m, int id) { return menu_save(m, m->list ? savelist_find(m->list, id) + 1 : 0); }

const SaveEntry *menu_chosen(const Menu *m) { return m->save_id > 0 ? &m->save : NULL; }

bool menu_in_lobby(const Menu *m) {
    const Screen s = m->screen == SCR_MESSAGE ? m->back_to : m->screen;
    return s == SCR_CONNECTING || s == SCR_LOBBY || ((s == SCR_SAVES || s == SCR_SAVE_EDIT) && m->saves_for == SAVES_LOBBY);
}

void menu_date(int64_t when, char *out, size_t size) {
    const time_t t = (time_t)when;
    const struct tm *d = when > 0 ? gmtime(&t) : NULL; // the console's clock has no time zone
    out[0] = 0;
    if (d) snprintf(out, size, "%04d-%02d-%02d", d->tm_year + 1900, d->tm_mon + 1, d->tm_mday);
}

static int last_first(const Menu *m) { // the list at its end
    const int rows = m->screen == SCR_BUTTONS ? GAME_BUTTONS : m->list ? 1 + m->list->count : 0;
    return rows > MENU_LIST_ROWS ? rows - MENU_LIST_ROWS : 0;
}

static void keep_in_sight(Menu *m) { // the star, and no empty rows at the end
    if (m->cursor < m->first) m->first = m->cursor;
    if (m->cursor >= m->first + MENU_LIST_ROWS) m->first = m->cursor - MENU_LIST_ROWS + 1;
    if (m->first > last_first(m)) m->first = last_first(m);
}

void menu_scroll(Menu *m, int by) { // the star stays on the page
    if ((m->screen != SCR_SAVES && m->screen != SCR_BUTTONS) || !by || m->save_busy || m->choosing) return;
    m->first = m->first + by < 0 ? 0 : m->first + by > last_first(m) ? last_first(m) : m->first + by;
    if (m->cursor < m->first) m->cursor = m->first;
    if (m->cursor >= m->first + MENU_LIST_ROWS) m->cursor = m->first + MENU_LIST_ROWS - 1;
}

static void star_on(Menu *m, int id, int otherwise) {
    const int at = savelist_find(m->list, id);
    m->cursor = at >= 0 ? at + 1 : otherwise < m->list->count ? otherwise : m->list->count;
    keep_in_sight(m);
}

// Where the star begins: on the save played last, before a lobby on the last one that was played together. A new game that
// was left before it was saved is not in the list, so it is the new one again.
static int first_star(const Menu *m) {
    if (m->unborn) return 0;
    for (int i = 0; m->saves_for != SAVES_PLAY && i < m->list->count; i++)
        if (m->list->entry[i].who[0]) return i + 1;
    return 1;
}

void menu_saves(Menu *m, const SaveList *l) {
    const bool first = !m->list;
    m->list = l;
    m->save_busy = false;
    if (m->save_id > 0 && menu_save_by(m, m->save_id)) m->save = *menu_save_by(m, m->save_id);
    else if (m->save_id > 0) m->save_id = 0; // deleted
    if (m->screen == SCR_SAVES) star_on(m, m->saves_for == SAVES_LOBBY ? m->save_id : 0, first ? first_star(m) : m->cursor);
    if (m->screen == SCR_SAVES) m->unborn = false;
}

void menu_save_done(Menu *m, const SaveList *l, SaveResult r, int made) {
    const bool here = m->screen == SCR_SAVE_EDIT && m->save_busy;
    menu_saves(m, l);
    if (!here) return; // the lobby has ended meanwhile
    if (r == SAVE_DONE && m->save_do == SAVE_RENAME) return;
    go(m, SCR_SAVES);
    star_on(m, m->save_do == SAVE_COPY && r == SAVE_DONE ? made : m->save_edit, m->list_row);
    if (r != SAVE_DONE)
        menu_message(m, SCR_SAVES, r == SAVE_NOT_READ ? "无法读取 SD 卡。" : r == SAVE_IS_DAMAGED ? "此存档已损坏。" : "无法写入 SD 卡，请检查剩余空间。");
}

static unsigned save_do(Menu *m, SaveDo what) {
    // The list may have refreshed while editing or confirming a deletion.
    // Never queue an operation against an ID absent from the current list.
    if (!menu_save_by(m, m->save_edit)) {
        m->ask_delete = false;
        go(m, SCR_SAVES);
        if (m->list) star_on(m, 0, m->list_row);
        menu_message(m, SCR_SAVES, "此存档已不存在。");
        return 0;
    }
    m->save_do = what;
    m->save_busy = true;
    m->ask_delete = false;
    return ACT_SAVE;
}

static unsigned connect_by(Menu *m, NifWay way) {
    m->way = way;
    m->ask_leave = false;
    if (way != NIF_LOCAL_HOST) m->save_id = 0; // nothing is chosen by itself: a group must not end up in the wrong save
    go(m, SCR_CONNECTING);
    return ACT_CONNECT;
}

static unsigned save_chosen(Menu *m) {
    const SaveEntry *e = menu_save(m, m->cursor);
    if (e ? e->damaged : m->list->unreadable || !m->list->next_id) return 0; // the page says why
    m->save_id = e ? e->id : SAVE_NEW;
    if (e) m->save = *e;
    if (m->saves_for == SAVES_HOST) return connect_by(m, NIF_LOCAL_HOST);
    go(m, m->saves_for == SAVES_PLAY ? SCR_GAME : SCR_LOBBY);
    return m->saves_for == SAVES_PLAY ? ACT_PLAY_SINGLE : 0;
}

// --- Buttons ---------------------------------------------------------------------------

static unsigned choose(Menu *m, Config *cfg) {
    int row = m->cursor;
    bool last = row == menu_rows(m, cfg) - 1;
    switch (m->screen) {
    case SCR_MAIN:
        if (row == 0) return to_saves(m, SAVES_PLAY);
        go(m, row == 1 ? SCR_MULTI : SCR_SETTINGS);
        return 0;
    case SCR_MULTI:
        if (last) go_back(m);
        else go(m, row == 0 ? SCR_ONLINE : SCR_LOCAL);
        return 0;
    case SCR_ONLINE: case SCR_LOCAL:
        if (last) {
            go_back(m);
            return 0;
        }
        if (m->screen == SCR_ONLINE && (row == 1 || !cfg->server[0])) return ACT_ASK_SERVER;
        if (!cfg->tag[0]) {
            m->go_on_after_tag = true;
            return ACT_ASK_TAG;
        }
        if (m->screen == SCR_ONLINE) return connect_by(m, NIF_INTERNET);
        if (row == 0) return to_saves(m, SAVES_HOST);
        to_near(m);
        return 0;
    case SCR_NEAR:
        if (last) {
            go_back(m);
            return 0;
        }
        if (m->near[row].fit != NIF_NEAR_FITS) return 0; // the text says why
        m->near_id = m->near[row].id;
        memcpy(m->near_tag, m->near[row].tag, sizeof m->near_tag);
        return connect_by(m, NIF_LOCAL_JOIN);
    case SCR_SETTINGS:
        if (row == 0) return ACT_ASK_TAG;
        if (row == 1) {
            cfg->picture = picture_next(cfg->picture);
            return ACT_SAVE_CONFIG;
        }
        if (row == 4) return ACT_SPEED_TEST;
        go(m, row == 2 ? SCR_BUTTONS : row == 3 ? SCR_LINK : SCR_CREDITS);
        if (row == 2) m->first = 0;
        return 0;
    case SCR_BUTTONS:
        m->choosing = true;
        return 0;
    case SCR_LINK:
        if (row == 0) {
            cfg->mac_link = !cfg->mac_link;
            return ACT_SAVE_CONFIG | ACT_LINK;
        }
        if (last) go_back(m);
        else if (row == 2 || !cfg->mac_link) return ACT_WIRELESS_TEST;
        else go(m, SCR_FORGET);
        return 0;
    case SCR_SAVES:
        return save_chosen(m);
    case SCR_SAVE_EDIT:
        if (last) {
            go(m, SCR_SAVES);
            star_on(m, m->save_edit, m->list_row);
        } else if (row == 2) {
            m->ask_delete = true, m->ask_cursor = 1;
        } else if (!menu_save_by(m, m->save_edit) || menu_save_by(m, m->save_edit)->damaged) {
            return 0; // greyed out
        } else if (row == 0 && m->saves_for == SAVES_LOBBY) {
            return 0; // greyed out: the keyboard is a program of its own, and the console leaves the session for it
        } else {
            return row == 0 ? ACT_ASK_NAME : save_do(m, SAVE_COPY);
        }
        return 0;
    default:
        return 0;
    }
}

// Yes or No to a question, by the star or by B. 1 = Yes, 0 = No, -1 = not answered yet.
static int answer(Menu *m, unsigned keys) {
    if (keys & (MK_LEFT | MK_RIGHT)) m->ask_cursor = !(keys & MK_LEFT);
    if (keys & MK_B || (keys & MK_A && m->ask_cursor)) return 0;
    return keys & MK_A ? 1 : -1;
}

// The list of saves and the page about one, also while a lobby is open behind them.
static unsigned saves_update(Menu *m, Config *cfg, unsigned keys) {
    const int rows = menu_rows(m, cfg);
    if (m->save_busy) return 0;
    if (m->ask_delete) {
        const int yes = answer(m, keys);
        if (yes == 1) return save_do(m, SAVE_DELETE);
        if (yes == 0) m->ask_delete = false;
        return 0;
    }
    if (keys & MK_B) {
        if (m->screen == SCR_SAVE_EDIT) go(m, SCR_SAVES), star_on(m, m->save_edit, m->list_row);
        else if (m->saves_for == SAVES_LOBBY) go(m, SCR_LOBBY);
        else go(m, m->saves_for == SAVES_HOST ? SCR_LOCAL : SCR_MAIN);
        return 0;
    }
    if (!rows) return 0;
    if (keys & MK_UP) m->cursor = (m->cursor + rows - 1) % rows;
    if (keys & MK_DOWN) m->cursor = (m->cursor + 1) % rows;
    if (m->screen == SCR_SAVES) keep_in_sight(m);
    if (keys & MK_A) return choose(m, cfg);
    if (keys & MK_X && m->screen == SCR_SAVES && menu_save(m, m->cursor)) {
        m->save_edit = menu_save(m, m->cursor)->id, m->list_row = m->cursor;
        go(m, SCR_SAVE_EDIT);
    }
    return 0;
}

static unsigned message_update(Menu *m, unsigned keys) {
    const int row = m->back_row;
    if (!(keys & (MK_A | MK_B))) return 0;
    if (m->back_to == SCR_NEAR) {
        to_near(m);
    } else if (m->back_to == SCR_SAVES && !m->list) {
        return to_saves(m, SAVES_PLAY); // after a game
    } else {
        go(m, m->back_to);
        m->cursor = row;
        if (m->screen == SCR_SAVES) keep_in_sight(m);
    }
    return 0;
}

unsigned menu_update(Menu *m, Config *cfg, unsigned keys, NifState net, bool can_start, const char *net_error) {
    const bool on_saves = m->screen == SCR_SAVES || m->screen == SCR_SAVE_EDIT;
    if (menu_in_lobby(m)) {
        const bool behind = m->screen != SCR_CONNECTING && m->screen != SCR_LOBBY; // the list, or a message about it
        if (net == NIF_ERROR || net == NIF_OFF) {
            m->ask_leave = false;
            menu_message(m, origin(m), net == NIF_ERROR ? net_error : "游戏已结束。");
            return ACT_LEAVE;
        }
        if (net == NIF_PLAYING) {
            m->ask_leave = false;
            go(m, SCR_GAME);
            return ACT_PLAY_ONLINE;
        }
        if (behind && net == NIF_LOBBY && m->host) return on_saves ? saves_update(m, cfg, keys) : message_update(m, keys);
        if (behind) {
            go(m, net == NIF_CONNECTING ? SCR_CONNECTING : SCR_LOBBY);
            return 0;
        }
        if (m->ask_leave) {
            const int yes = answer(m, keys);
            if (yes >= 0) m->ask_leave = false;
            if (yes != 1) return 0;
            to_origin(m);
            return ACT_LEAVE;
        }
        if (keys & MK_B) {
            if (m->way == NIF_LOCAL_HOST && m->guests && net != NIF_CONNECTING) { // it ends for them too
                m->ask_leave = true, m->ask_cursor = 1;
                return 0;
            }
            to_origin(m);
            return ACT_LEAVE;
        }
        m->screen = net == NIF_CONNECTING ? SCR_CONNECTING : SCR_LOBBY;
        if (net == NIF_LOBBY && keys & MK_SELECT && m->room) {
            go(m, SCR_ROOM);
            return ACT_ROOM;
        }
        if (net != NIF_LOBBY || !m->host) return 0;
        if (keys & MK_A || (keys & MK_START && !m->save_id)) return to_saves(m, SAVES_LOBBY);
        return keys & MK_START && can_start ? ACT_REQUEST_START : 0;
    }
    if (on_saves) return saves_update(m, cfg, keys);
    if (m->screen == SCR_MESSAGE) return message_update(m, keys);
    if (m->screen == SCR_FORGET) {
        if (keys & (MK_A | MK_B)) go_back(m);
        return keys & MK_A && !(keys & MK_B) ? ACT_FORGET : 0;
    }
    if (m->screen == SCR_CREDITS) {
        if (keys & (MK_A | MK_B)) go_back(m);
        return 0;
    }
    if (m->choosing) { // whatever it is, also A and B
        if (keys & MK_TAP) m->choosing = false; // a finger: leave it as it was
        else if (buttons_choose(cfg->button, buttons_in_row(m->cursor), m->pressed)) m->choosing = false;
        else return 0;
        return keys & MK_TAP ? 0 : ACT_SAVE_CONFIG;
    }
    int rows = menu_rows(m, cfg);
    if (!rows) return 0;
    if (keys & MK_UP) m->cursor = (m->cursor + rows - 1) % rows;
    if (keys & MK_DOWN) m->cursor = (m->cursor + 1) % rows;
    if (keys & (MK_UP | MK_DOWN)) m->near_chosen = true;
    if (m->screen == SCR_BUTTONS) keep_in_sight(m);
    if (m->screen == SCR_BUTTONS && keys & MK_X && !buttons_are_default(cfg->button)) {
        buttons_defaults(cfg->button);
        return ACT_SAVE_CONFIG;
    }
    if (keys & MK_A) return choose(m, cfg);
    if (m->screen == SCR_MAIN) return keys & MK_START ? ACT_EXIT : 0;
    if (keys & MK_B) go_back(m);
    return 0;
}

unsigned menu_text(Menu *m, Config *cfg, TextKind kind, const char *text) {
    bool go_on = kind == TEXT_TAG && m->go_on_after_tag;
    const bool first = !cfg->server[0];
    const char *why = "";
    NetAddr a;
    m->go_on_after_tag = false;
    if (!text) return 0;
    if (kind == TEXT_NAME) {
        if (m->screen != SCR_SAVE_EDIT || m->save_busy) return 0; // the lobby has ended behind the keyboard
        if (!savelist_name_ok(text, &why)) {
            menu_message(m, SCR_SAVE_EDIT, why);
            return 0;
        }
        snprintf(m->save_name, sizeof m->save_name, "%s", text);
        return save_do(m, SAVE_RENAME);
    }
    bool ok = kind == TEXT_TAG ? nametag_valid(text, &why) : netaddr_parse(text, &a, &why);
    if (!ok) {
        menu_message(m, m->screen, why);
        return 0;
    }
    if (kind == TEXT_SERVER) {
        netaddr_format(&a, cfg->server);
        m->cursor = 0; // on "Connect", and the first address is typed for nothing else
        go_on = first && m->screen == SCR_ONLINE;
    } else {
        strcpy(cfg->tag, text);
    }
    return ACT_SAVE_CONFIG | (go_on ? choose(m, cfg) : 0);
}

int menu_sound(const Menu *was, const Menu *now, const Config *cfg, unsigned keys, unsigned actions) {
    bool rows = menu_rows(was, cfg) > 0, moved = was->screen != now->screen;
    if (actions & (ACT_PLAY_SINGLE | ACT_PLAY_ONLINE)) return MENU_START;
    if (moved && now->screen == SCR_MESSAGE) return -1; // an error has its own, whoever shows it
    if (actions & ACT_EXIT) return MENU_BACK;
    if (was->choosing != now->choosing) return now->choosing || actions ? MENU_OK : MENU_BACK;
    if (keys & MK_B && moved) return MENU_BACK;
    if (keys & MK_A && (moved || actions)) {
        bool back = rows && moved && !actions && was->screen != SCR_MAIN && was->screen != SCR_SAVES && was->screen != SCR_LOBBY && was->screen != SCR_SETTINGS && was->cursor == menu_rows(was, cfg) - 1;
        return back ? MENU_BACK : MENU_OK;
    }
    if (keys & MK_X && (moved || actions)) return MENU_OK;
    if (was->ask_delete != now->ask_delete) return now->ask_delete ? MENU_OK : MENU_BACK;
    if (was->ask_leave != now->ask_leave) return now->ask_leave ? MENU_OK : MENU_BACK;
    if (keys & MK_A && (was->screen == SCR_NEAR || was->screen == SCR_SAVES || was->screen == SCR_SAVE_EDIT) && !was->save_busy) return MENU_ERROR; // greyed out
    if (keys & (MK_START | MK_SELECT) && was->screen == SCR_LOBBY) return actions ? MENU_OK : MENU_ERROR;
    if (!rows || moved) return -1;
    return keys & MK_TAP || was->cursor != now->cursor || was->ask_cursor != now->ask_cursor ? MENU_CURSOR : -1;
}

void link_question_init(LinkQuestion *q) { *q = (LinkQuestion){.number = -1, .answered = -1}; }

LinkAnswer link_question(LinkQuestion *q, int number, uint64_t now_ms, unsigned keys) {
    if (number < 0) q->answered = -1;
    if (number == q->answered) number = -1; // the link has not noticed yet
    if (number != q->number) {
        q->number = number;
        q->since = now_ms;
    }
    if (number < 0) return LINK_NO_QUESTION;
    if (now_ms - q->since < LINK_WAIT_MS || !(keys & (MK_A | MK_B))) return LINK_ASKING;
    q->answered = number;
    return keys & MK_B ? LINK_NO : LINK_YES;
}

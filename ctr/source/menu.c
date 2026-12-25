#include "menu.h"
#include "link_if.h"
#include <stdio.h>
#include <string.h>

static void go(Menu *m, Screen s) {
    m->screen = s;
    m->cursor = 0;
}

void menu_init(Menu *m) { memset(m, 0, sizeof *m); }

void menu_message(Menu *m, Screen back_to, const char *text) {
    snprintf(m->message, sizeof m->message, "%s", text);
    m->back_to = back_to;
    go(m, SCR_MESSAGE);
}

void menu_game_over(Menu *m, bool online, const char *why) {
    Screen s = online ? SCR_ONLINE : SCR_MAIN;
    if (why) menu_message(m, s, why);
    else go(m, s);
}

bool menu_shows_link;

// Which setting a row holds: 0 nametag, 1 picture, 2 debug link, 3 speed test.
static int setting(int row) { return row >= 2 && !menu_shows_link ? row + 1 : row; }

int menu_rows(const Menu *m) {
    switch (m->screen) {
    case SCR_MAIN: case SCR_ONLINE: case SCR_LINK: return 3;
    case SCR_SETTINGS: return menu_shows_link ? 5 : 4;
    default: return 0;
    }
}

void menu_row_text(const Menu *m, const Config *cfg, int row, char *out, size_t size) {
    static const char *const main_rows[] = {"Single Player", "Multiplayer", "Settings"};
    out[0] = 0;
    if (row < 0 || row >= menu_rows(m)) return;
    if (m->screen == SCR_MAIN) {
        snprintf(out, size, "%s", main_rows[row]);
    } else if (row == menu_rows(m) - 1) {
        snprintf(out, size, "Back");
    } else if (m->screen == SCR_ONLINE) {
        if (row == 1) snprintf(out, size, "Change server address");
        else if (cfg->server[0]) snprintf(out, size, "Connect to %s", cfg->server);
        else snprintf(out, size, "Enter server address");
    } else if (m->screen == SCR_LINK) {
        if (row == 0) snprintf(out, size, "Send logs to a Mac: %s", cfg->mac_link ? "on" : "off");
        else snprintf(out, size, "Pair with a Mac");
    } else if (setting(row) == 0) {
        snprintf(out, size, "Nametag: %s", cfg->tag[0] ? cfg->tag : "(not set)");
    } else if (setting(row) == 1) {
        snprintf(out, size, "Picture: %s", picture_name[cfg->picture]);
    } else if (setting(row) == 3) {
        snprintf(out, size, "Speed test");
    } else {
        snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
    }
}

static unsigned choose(Menu *m, Config *cfg) {
    int row = m->cursor;
    bool last = row == menu_rows(m) - 1;
    switch (m->screen) {
    case SCR_MAIN:
        if (row == 0) {
            go(m, SCR_GAME);
            return ACT_PLAY_SINGLE;
        }
        go(m, row == 1 ? SCR_ONLINE : SCR_SETTINGS);
        return 0;
    case SCR_ONLINE:
        if (last) {
            go(m, SCR_MAIN);
            return 0;
        }
        if (row == 1 || !cfg->server[0]) return ACT_ASK_SERVER;
        if (!cfg->tag[0]) {
            m->connect_after_tag = true;
            return ACT_ASK_TAG;
        }
        go(m, SCR_CONNECTING);
        return ACT_CONNECT;
    case SCR_SETTINGS:
        if (row == 0) return ACT_ASK_TAG;
        if (row == 1) {
            cfg->picture = picture_next(cfg->picture);
            return ACT_SAVE_CONFIG;
        }
        if (!last && setting(row) == 3) return ACT_SPEED_TEST;
        go(m, last ? SCR_MAIN : SCR_LINK);
        return 0;
    case SCR_LINK:
        if (row == 0) {
            cfg->mac_link = !cfg->mac_link;
            return ACT_SAVE_CONFIG | ACT_LINK;
        }
        if (row == 1) return ACT_ASK_CODE;
        go(m, SCR_SETTINGS);
        return 0;
    default:
        return 0;
    }
}

unsigned menu_update(Menu *m, Config *cfg, unsigned keys, NifState net, bool can_start, const char *net_error) {
    if (m->screen == SCR_CONNECTING || m->screen == SCR_LOBBY) {
        if (keys & MK_B) {
            go(m, SCR_ONLINE);
            return ACT_LEAVE;
        }
        if (net == NIF_ERROR || net == NIF_OFF) {
            menu_message(m, SCR_ONLINE, net == NIF_ERROR ? net_error : "The connection was closed.");
            return ACT_LEAVE;
        }
        if (net == NIF_PLAYING) {
            go(m, SCR_GAME);
            return ACT_PLAY_ONLINE;
        }
        m->screen = net == NIF_CONNECTING ? SCR_CONNECTING : SCR_LOBBY;
        return net == NIF_LOBBY && can_start && (keys & MK_START) ? ACT_REQUEST_START : 0;
    }
    if (m->screen == SCR_MESSAGE) {
        if (keys & (MK_A | MK_B)) go(m, m->back_to);
        return 0;
    }
    int rows = menu_rows(m);
    if (!rows) return 0;
    if (keys & MK_UP) m->cursor = (m->cursor + rows - 1) % rows;
    if (keys & MK_DOWN) m->cursor = (m->cursor + 1) % rows;
    if (keys & MK_A) return choose(m, cfg);
    if (m->screen == SCR_MAIN) return keys & MK_START ? ACT_EXIT : 0;
    if (keys & MK_B) go(m, m->screen == SCR_LINK ? SCR_SETTINGS : SCR_MAIN);
    return 0;
}

static bool code_ok(const char *s) {
    size_t n = 0;
    for (; s[n]; n++) {
        char c = s[n];
        if (n >= LINK_CODE_MAX) return false;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return n >= LINK_CODE_MIN;
}

unsigned menu_text(Menu *m, Config *cfg, TextKind kind, const char *text) {
    bool connect = kind == TEXT_TAG && m->connect_after_tag;
    const char *why = "That is not a pairing code. Type it exactly as the Mac shows it.";
    NetAddr a;
    m->connect_after_tag = false;
    if (!text) return 0;
    bool ok = kind == TEXT_TAG ? nametag_valid(text, &why) : kind == TEXT_SERVER ? netaddr_parse(text, &a, &why) : code_ok(text);
    if (!ok) {
        menu_message(m, m->screen, why);
        return 0;
    }
    if (kind == TEXT_CODE) { // pairing turns the link on
        cfg->mac_link = true;
        return ACT_SAVE_CONFIG | ACT_LINK | ACT_PAIR;
    }
    if (kind == TEXT_SERVER) {
        netaddr_format(&a, cfg->server);
        m->cursor = 0; // on "Connect"
    } else {
        strcpy(cfg->tag, text);
    }
    if (connect) go(m, SCR_CONNECTING);
    return ACT_SAVE_CONFIG | (connect ? ACT_CONNECT : 0);
}

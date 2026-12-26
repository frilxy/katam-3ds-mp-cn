#include "menu.h"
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

void menu_ask_continue(Menu *m) { go(m, SCR_CONTINUE); }

void menu_game_over(Menu *m, bool online, const char *why) {
    Screen s = online ? SCR_ONLINE : SCR_MAIN;
    if (why) menu_message(m, s, why);
    else go(m, s);
}

int menu_rows(const Menu *m, const Config *cfg) {
    switch (m->screen) {
    case SCR_MAIN: case SCR_ONLINE: return 3;
    case SCR_SETTINGS: return 5;
    case SCR_LINK: return cfg->mac_link ? 3 : 2;
    case SCR_CONTINUE: return 2;
    default: return 0;
    }
}

void menu_row_text(const Menu *m, const Config *cfg, int row, char *out, size_t size) {
    static const char *const main_rows[] = {"Single Player", "Multiplayer", "Settings"};
    out[0] = 0;
    if (row < 0 || row >= menu_rows(m, cfg)) return;
    if (m->screen == SCR_CONTINUE) {
        snprintf(out, size, "%s%s%s", m->choice[row].label, m->choice[row].value[0] ? ": " : "", m->choice[row].value);
    } else if (m->screen == SCR_MAIN) {
        snprintf(out, size, "%s", main_rows[row]);
    } else if (row == menu_rows(m, cfg) - 1) {
        snprintf(out, size, "Back");
    } else if (m->screen == SCR_ONLINE) {
        if (row == 1) snprintf(out, size, "Change server address");
        else if (cfg->server[0]) snprintf(out, size, "Connect to %s", cfg->server);
        else snprintf(out, size, "Enter server address");
    } else if (m->screen == SCR_LINK) {
        if (row == 0) snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
        else snprintf(out, size, "Forget this computer");
    } else if (row == 0) {
        snprintf(out, size, "Nametag: %s", cfg->tag[0] ? cfg->tag : "(not set)");
    } else if (row == 1) {
        snprintf(out, size, "Picture: %s", picture_name[cfg->picture]);
    } else if (row == 3) {
        snprintf(out, size, "Speed test");
    } else {
        snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
    }
}

static unsigned choose(Menu *m, Config *cfg) {
    int row = m->cursor;
    bool last = row == menu_rows(m, cfg) - 1;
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
        if (!last && row == 3) return ACT_SPEED_TEST;
        go(m, last ? SCR_MAIN : SCR_LINK);
        return 0;
    case SCR_LINK:
        if (row == 0) {
            cfg->mac_link = !cfg->mac_link;
            return ACT_SAVE_CONFIG | ACT_LINK;
        }
        go(m, last ? SCR_SETTINGS : SCR_FORGET);
        return 0;
    default:
        return 0;
    }
}

unsigned menu_update(Menu *m, Config *cfg, unsigned keys, NifState net, bool can_start, const char *net_error) {
    if (m->screen == SCR_CONTINUE) {
        if (net != NIF_LOBBY || !can_start) { // somebody left, or the connection is gone
            go(m, SCR_LOBBY);
        } else {
            if (keys & (MK_UP | MK_DOWN)) m->cursor ^= 1;
            if (keys & MK_B) go(m, SCR_LOBBY);
            else if (keys & MK_A) {
                m->chosen = m->cursor;
                go(m, SCR_LOBBY);
                return ACT_CONTINUE;
            }
            return 0;
        }
    }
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
    if (m->screen == SCR_FORGET) {
        if (keys & (MK_A | MK_B)) go(m, SCR_LINK);
        return keys & MK_A && !(keys & MK_B) ? ACT_FORGET : 0;
    }
    int rows = menu_rows(m, cfg);
    if (!rows) return 0;
    if (keys & MK_UP) m->cursor = (m->cursor + rows - 1) % rows;
    if (keys & MK_DOWN) m->cursor = (m->cursor + 1) % rows;
    if (keys & MK_A) return choose(m, cfg);
    if (m->screen == SCR_MAIN) return keys & MK_START ? ACT_EXIT : 0;
    if (keys & MK_B) go(m, m->screen == SCR_LINK ? SCR_SETTINGS : SCR_MAIN);
    return 0;
}

unsigned menu_text(Menu *m, Config *cfg, TextKind kind, const char *text) {
    bool connect = kind == TEXT_TAG && m->connect_after_tag;
    const char *why = "";
    NetAddr a;
    m->connect_after_tag = false;
    if (!text) return 0;
    bool ok = kind == TEXT_TAG ? nametag_valid(text, &why) : netaddr_parse(text, &a, &why);
    if (!ok) {
        menu_message(m, m->screen, why);
        return 0;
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

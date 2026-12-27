#include "menu.h"
#include <stdio.h>
#include <string.h>

static void go(Menu *m, Screen s) {
    m->screen = s;
    m->cursor = 0;
}

// To the screen before this one, on the row that led here.
static void go_back(Menu *m) {
    static const struct { Screen to; int row; } from[] = {
        [SCR_ONLINE] = {SCR_MAIN, 1}, [SCR_SETTINGS] = {SCR_MAIN, 2}, [SCR_COPY] = {SCR_SETTINGS, 2}, [SCR_LINK] = {SCR_SETTINGS, 3}, [SCR_FORGET] = {SCR_LINK, 1}};
    int row = from[m->screen].row;
    go(m, from[m->screen].to);
    m->cursor = row;
}

void menu_init(Menu *m) { memset(m, 0, sizeof *m); }

void menu_message(Menu *m, Screen back_to, const char *text) {
    m->back_row = m->screen == back_to ? m->cursor : 0;
    m->done = false;
    snprintf(m->message, sizeof m->message, "%s", text);
    m->back_to = back_to;
    go(m, SCR_MESSAGE);
}

void menu_game_over(Menu *m, bool online, const char *why) {
    Screen s = online ? SCR_ONLINE : SCR_MAIN;
    if (why) menu_message(m, s, why);
    else go(m, s);
}

int menu_rows(const Menu *m, const Config *cfg) {
    switch (m->screen) {
    case SCR_MAIN: return 3;
    case SCR_ONLINE: return cfg->server[0] ? 3 : 2; // nothing to edit without an address
    case SCR_SETTINGS: return 6;
    case SCR_LOBBY: return m->host ? m->games : 0;
    case SCR_LINK: return cfg->mac_link ? 3 : 2;
    case SCR_COPY: return 4; // the files, and back
    case SCR_COPY_SURE: return 2;
    default: return 0;
    }
}

void menu_row_text(const Menu *m, const Config *cfg, int row, char *out, size_t size) {
    static const char *const main_rows[] = {"Single Player", "Multiplayer", "Settings"};
    out[0] = 0;
    if (row < 0 || row >= menu_rows(m, cfg)) return;
    if (m->screen == SCR_LOBBY) {
        GameSource g = m->game[row].from;
        bool both = m->games > 1 && m->game[1].from == GAME_GROUP;
        if (g == GAME_SINGLE) snprintf(out, size, "My file %d", m->game[row].file + 1);
        else snprintf(out, size, "%s", g == GAME_NEW ? "New game" : !both ? "Multiplayer" : g == GAME_OWN ? "You hosted" : "You joined");
    } else if (m->screen == SCR_COPY && row < 3) {
        snprintf(out, size, "File %d", row + 1);
    } else if (m->screen == SCR_COPY_SURE) {
        if (row == 0) snprintf(out, size, "Cancel");
        else snprintf(out, size, m->saves.single.file[m->copy_file].used ? "Replace file %d" : "Copy to file %d", m->copy_file + 1);
    } else if (m->screen == SCR_MAIN) {
        snprintf(out, size, "%s", main_rows[row]);
    } else if (row == menu_rows(m, cfg) - 1) {
        snprintf(out, size, "Back");
    } else if (m->screen == SCR_ONLINE) {
        if (row == 1) snprintf(out, size, "Edit address");
        else if (cfg->server[0]) snprintf(out, size, "Connect to %s", cfg->server);
        else snprintf(out, size, "Enter address");
    } else if (m->screen == SCR_LINK) {
        if (row == 0) snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
        else snprintf(out, size, "Forget this computer");
    } else if (row == 0) {
        snprintf(out, size, "Nametag: %s", cfg->tag[0] ? cfg->tag : "(not set)");
    } else if (row == 1) {
        snprintf(out, size, "Picture: %s", picture_name[cfg->picture]);
    } else if (row == 2) {
        snprintf(out, size, "Copy save");
    } else if (row == 4) {
        snprintf(out, size, "Speed test");
    } else {
        snprintf(out, size, "Debug link: %s", cfg->mac_link ? "on" : "off");
    }
}

// --- Saves -----------------------------------------------------------------------------

static bool playable(const Menu *m, int file) { return m->saves.single.file[file].valid && m->saves.single.file[file].used; }

void menu_file_text(const KatamSaveFile *f, char *out, size_t size) {
    if (!f->used) snprintf(out, size, "empty");
    else if (!f->valid) snprintf(out, size, "damaged");
    else snprintf(out, size, "%d%%", f->percent);
}

static const SaveLook *online_save(const Menu *m, GameSource g) { return g == GAME_GROUP ? &m->saves.group : &m->saves.own; }

static void copy_open(Menu *m) {
    const Saves *s = &m->saves;
    m->copy_wanted = false;
    if (s->last < 0) {
        menu_message(m, SCR_SETTINGS, s->own.unreadable || s->group.unreadable ? "The multiplayer save could not be read. Check the SD card."
                                      : s->own.damaged || s->group.damaged ? "The multiplayer save is damaged and cannot be copied. Nothing was changed."
                                      : "There is no multiplayer save on this console yet. Play online first.");
    } else if (s->single.unreadable || s->single.damaged) {
        menu_message(m, SCR_SETTINGS, s->single.unreadable ? "Your single player save could not be read. Nothing was changed. Check the SD card."
                                                           : "Your single player save is damaged. Nothing was changed.");
    } else {
        go(m, SCR_COPY);
        while (m->cursor < 3 && s->single.file[m->cursor].used) m->cursor++;
        m->cursor %= 3; // an empty one, where nothing can get lost, else the first
    }
}

void menu_saves(Menu *m, const Saves *s) {
    m->saves = *s;
    m->saves_known = true;
    // The games for the lobby. Of two online saves the one that goes on from the other is enough.
    bool own = s->own.there, group = s->group.there, unsure = own && group && s->order == SAVE_UNKNOWN;
    if (own && group && !unsure) own = s->order != SAVE_SHARED_NEWER, group = !own;
    m->games = 0;
    if (own) m->game[m->games++].from = GAME_OWN;
    if (group) m->game[m->games++].from = GAME_GROUP;
    m->game_now = 0;
    for (int i = 0, best = -1; i < 3; i++) {
        if (!playable(m, i)) continue;
        if (!own && !group && s->single.file[i].percent > best) best = s->single.file[i].percent, m->game_now = m->games; // the one that got furthest
        m->game[m->games].file = i;
        m->game[m->games++].from = GAME_SINGLE;
    }
    m->game[m->games++].from = GAME_NEW;
    bool lost = s->own.unreadable || s->own.damaged || s->group.unreadable || s->group.damaged;
    if ((unsure && !s->refused) || (!own && !group && lost) || m->game_failed) m->game_now = -1;
    if (m->copy_wanted && m->screen == SCR_SETTINGS) copy_open(m);
}

void menu_game_text(const Menu *m, char *out, size_t size) {
    const Saves *s = &m->saves;
    out[0] = 0;
    if (!m->saves_known) return;
    if (m->game_now < 0) {
        const char *t = m->game_failed ? "The game could not be started. Choose a game."
                        : s->own.there && s->group.there ? "There are two multiplayer games. Which one do you want to continue?"
                        : s->own.unreadable || s->group.unreadable ? "The multiplayer save could not be read. Check the SD card, or choose a game."
                        : "The multiplayer save is damaged. Choose another game. The damaged save will be kept.";
        snprintf(out, size, "%s", t);
        return;
    }
    GameSource g = m->game[m->game_now].from;
    if (g == GAME_NEW) {
        snprintf(out, size, "A new game from the beginning.%s", m->games > 1 ? " Your other games are kept." : "");
    } else if (g == GAME_SINGLE) {
        snprintf(out, size, "A copy of your file %d will be played. Your own save is not changed.", m->game[m->game_now].file + 1);
    } else {
        const char *names = online_save(m, g)->info.names;
        if (names[0]) snprintf(out, size, "Played with %s.", names);
        else snprintf(out, size, "Continue the multiplayer game.");
    }
}

void menu_copy_text(const Menu *m, char *out, size_t size) {
    out[0] = 0;
    if (m->saves.last < 0) return;
    const SaveLook *from = online_save(m, (GameSource)m->saves.last);
    const char *names = from->info.names;
    const KatamSaveFile *to = &m->saves.single.file[m->copy_file];
    int percent = from->file[from->file_now].percent, n = m->copy_file + 1;
    char now[12];
    if (m->screen == SCR_COPY) {
        snprintf(out, size, "The multiplayer game%s%s: %d%%\n\nWhich single player file should it be copied to?", names[0] ? " with " : "", names, percent);
    } else if (!to->used) {
        snprintf(out, size, "File %d is empty, so nothing will be overwritten. The multiplayer game (%d%%) will be copied to it.\n\nYour other files are not changed.", n, percent);
    } else {
        menu_file_text(to, now, sizeof now);
        snprintf(out, size, "Your single player file %d (%s) will be replaced by the multiplayer game (%d%%).\n\nYour other files are not changed. "
                            "A copy of the old save stays on the SD card.", n, now, percent);
    }
}

void menu_copied(Menu *m, CopyResult r, const char *kept) {
    static const char *const bad[] = {
        [COPY_NO_SOURCE] = "The multiplayer save could not be read. Nothing was changed. Check the SD card.",
        [COPY_UNREADABLE] = "Your single player save could not be read. Nothing was changed. Check the SD card.",
        [COPY_DAMAGED] = "Your single player save is damaged. Nothing was changed.",
        [COPY_NOT_KEPT] = "Your old save could not be kept, so nothing was changed. The SD card may be full or locked.",
        [COPY_NOT_WRITTEN] = "The save could not be written. Your single player save was not changed. The SD card may be full or locked."};
    char text[sizeof m->message];
    const char *name = strrchr(kept, '/');
    name = name ? name + 1 : kept;
    if (r == COPY_DONE) snprintf(text, sizeof text, "File %d of your single player save is now the multiplayer game.%s%s", m->copy_file + 1,
                                 name[0] ? "\n\nThe old save stays on the SD card:\n" : "", name);
    else snprintf(text, sizeof text, "%s", bad[r]);
    menu_message(m, SCR_SETTINGS, text);
    m->back_row = 2;
    m->done = r == COPY_DONE;
}

static unsigned look(Menu *m) {
    m->saves_known = m->copy_wanted = false;
    m->games = 0;
    m->game_failed = false;
    return ACT_LOOK;
}

// --- Buttons ---------------------------------------------------------------------------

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
        return row == 1 ? 0 : look(m);
    case SCR_ONLINE:
        if (last) {
            go_back(m);
            return 0;
        }
        if (row == 1 || !cfg->server[0]) return ACT_ASK_SERVER;
        if (!cfg->tag[0]) {
            m->connect_after_tag = true;
            return ACT_ASK_TAG;
        }
        go(m, SCR_CONNECTING);
        return ACT_CONNECT | look(m);
    case SCR_SETTINGS:
        if (row == 0) return ACT_ASK_TAG;
        if (row == 1) {
            cfg->picture = picture_next(cfg->picture);
            return ACT_SAVE_CONFIG;
        }
        if (row == 2) {
            m->copy_wanted = true;
            if (m->saves_known) copy_open(m);
            return 0;
        }
        if (row == 4) return ACT_SPEED_TEST;
        if (last) go_back(m);
        else go(m, SCR_LINK);
        return 0;
    case SCR_LINK:
        if (row == 0) {
            cfg->mac_link = !cfg->mac_link;
            return ACT_SAVE_CONFIG | ACT_LINK;
        }
        if (last) go_back(m);
        else go(m, SCR_FORGET);
        return 0;
    case SCR_COPY:
        if (last) {
            go_back(m);
            return 0;
        }
        m->copy_file = row;
        go(m, SCR_COPY_SURE); // on "Cancel"
        return 0;
    case SCR_COPY_SURE:
        if (row == 0) {
            go(m, SCR_COPY);
            m->cursor = m->copy_file;
            return 0;
        }
        go(m, SCR_COPYING);
        return ACT_COPY;
    default:
        return 0;
    }
}

// The player who starts chooses the game. True: with this one.
static bool choose_game(Menu *m, unsigned keys) {
    if (!m->host || !m->games) return false;
    if (keys & MK_UP) m->game_now = m->game_now <= 0 ? m->games - 1 : m->game_now - 1;
    if (keys & MK_DOWN) m->game_now = (m->game_now + 1) % m->games;
    return keys & MK_START && m->game_now >= 0;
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
        return net == NIF_LOBBY && choose_game(m, keys) && can_start ? ACT_REQUEST_START : 0;
    }
    if (m->screen == SCR_MESSAGE) {
        if (keys & (MK_A | MK_B)) {
            go(m, m->back_to);
            m->cursor = m->back_row;
            if (m->back_to == SCR_SETTINGS) return look(m);
        }
        return 0;
    }
    if (m->screen == SCR_FORGET) {
        if (keys & (MK_A | MK_B)) go_back(m);
        return keys & MK_A && !(keys & MK_B) ? ACT_FORGET : 0;
    }
    int rows = menu_rows(m, cfg);
    if (!rows) return 0;
    if (keys) m->copy_wanted = false;
    if (keys & MK_UP) m->cursor = (m->cursor + rows - 1) % rows;
    if (keys & MK_DOWN) m->cursor = (m->cursor + 1) % rows;
    if (keys & MK_A) return choose(m, cfg);
    if (m->screen == SCR_MAIN) return keys & MK_START ? ACT_EXIT : 0;
    if (keys & MK_B && m->screen == SCR_COPY_SURE) {
        go(m, SCR_COPY);
        m->cursor = m->copy_file;
    } else if (keys & MK_B) {
        go_back(m);
    }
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
    return ACT_SAVE_CONFIG | (connect ? ACT_CONNECT | look(m) : 0);
}

int menu_sound(const Menu *was, const Menu *now, const Config *cfg, unsigned keys, unsigned actions) {
    bool rows = menu_rows(was, cfg) > 0, moved = was->screen != now->screen;
    if (actions & (ACT_PLAY_SINGLE | ACT_PLAY_ONLINE)) return MENU_START;
    if (moved && now->screen == SCR_MESSAGE) return -1; // an error has its own, whoever shows it
    if (actions & ACT_EXIT) return MENU_BACK;
    if (keys & MK_B && moved) return MENU_BACK;
    if (keys & MK_A && (moved || actions)) {
        bool back = rows && moved && !(actions & ~ACT_LOOK) && was->screen != SCR_MAIN && was->cursor == menu_rows(was, cfg) - 1;
        if (was->screen == SCR_COPY_SURE) back = !was->cursor;
        return back ? MENU_BACK : MENU_OK;
    }
    if (keys & MK_START && was->screen == SCR_LOBBY) return actions ? MENU_OK : MENU_ERROR;
    if (!rows || moved) return -1;
    return keys & MK_TAP || was->cursor != now->cursor || was->game_now != now->game_now ? MENU_CURSOR : -1;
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

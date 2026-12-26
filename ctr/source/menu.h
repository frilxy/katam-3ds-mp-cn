// The menus as a state machine: buttons and network state in, actions out.
#pragma once
#include "config.h"
#include "net_if.h"

typedef enum { SCR_MAIN, SCR_ONLINE, SCR_CONNECTING, SCR_LOBBY, SCR_SETTINGS, SCR_LINK, SCR_FORGET, SCR_CONTINUE, SCR_MESSAGE, SCR_GAME } Screen;

enum { MK_UP = 1, MK_DOWN = 2, MK_A = 4, MK_B = 8, MK_START = 16 }; // newly pressed

enum { // actions, may be combined; carry out in this order
    ACT_SAVE_CONFIG = 1,
    ACT_LEAVE = 2,
    ACT_ASK_SERVER = 4, // open the keyboard, then call menu_text()
    ACT_ASK_TAG = 8,
    ACT_CONNECT = 16, // to cfg->server
    ACT_REQUEST_START = 32,
    ACT_PLAY_SINGLE = 64,
    ACT_PLAY_ONLINE = 128,
    ACT_EXIT = 256,
    ACT_LINK = 1024, // cfg->mac_link may have changed: start or stop the link
    ACT_FORGET = 2048, // the paired computer
    ACT_SPEED_TEST = 4096,
    ACT_CONTINUE = 8192, // start the game with choice[chosen]
};

typedef enum { TEXT_SERVER, TEXT_TAG } TextKind;

typedef struct {
    Screen screen, back_to; // back_to: where SCR_MESSAGE returns
    int cursor;
    bool connect_after_tag;
    char message[200];
    // SCR_CONTINUE, in the lobby: which save to start with
    struct { char label[20], value[24]; } choice[2];
    char choice_text[200];
    int chosen;
} Menu;

void menu_init(Menu *m);
int menu_rows(const Menu *m, const Config *cfg); // selectable rows on this screen
void menu_row_text(const Menu *m, const Config *cfg, int row, char *out, size_t size);
unsigned menu_update(Menu *m, Config *cfg, unsigned keys, NifState net, bool can_start, const char *net_error);
// Keyboard result for ACT_ASK_SERVER or _TAG. text NULL = cancelled.
unsigned menu_text(Menu *m, Config *cfg, TextKind kind, const char *text);
void menu_message(Menu *m, Screen back_to, const char *text);
void menu_ask_continue(Menu *m); // choice and choice_text are filled in
void menu_game_over(Menu *m, bool online, const char *why); // why NULL: the player chose to leave

// The number that a computer shows too, before the console trusts it. It lies over every menu.
#define LINK_WAIT_MS 500 // buttons pressed this soon were not meant for it
typedef struct {
    int number, answered; // -1 = none
    uint64_t since;
} LinkQuestion;

typedef enum { LINK_NO_QUESTION, LINK_ASKING, LINK_YES, LINK_NO } LinkAnswer;

void link_question_init(LinkQuestion *q);
// For each picture, with link_number() and the time. After LINK_YES or LINK_NO, q->number is the one that was
// answered. Unless the result is LINK_NO_QUESTION, the buttons belong to the question.
LinkAnswer link_question(LinkQuestion *q, int number, uint64_t now_ms, unsigned keys);

// The menus as a state machine: buttons and network state in, actions out.
#pragma once
#include "app.h"
#include "config.h"
#include "net_if.h"
#include "savelist.h"

typedef enum { SCR_MAIN, SCR_MULTI, SCR_ONLINE, SCR_LOCAL, SCR_NEAR, // SCR_NEAR: the games nearby
               SCR_CONNECTING, SCR_LOBBY, SCR_SETTINGS, SCR_LINK, SCR_FORGET, SCR_SAVES, SCR_SAVE_EDIT, SCR_MESSAGE, SCR_GAME,
               SCR_ROOM, // the collection room, from the lobby. The menu is not asked while it is open
               SCR_CREDITS, SCR_BUTTONS } Screen;

enum { MK_UP = 1, MK_DOWN = 2, MK_A = 4, MK_B = 8, MK_START = 16, // newly pressed
       MK_TAP = 32, // a tap has just moved the choice in the list of saves, or ended the choosing of a button
       MK_X = 64, MK_SELECT = 512, MK_LEFT = 128, MK_RIGHT = 256 }; // left and right: between Yes and No

enum { // actions, may be combined; carry out in this order
    ACT_SAVE_CONFIG = 1,
    ACT_LEAVE = 2,
    ACT_ASK_SERVER = 4, // open the keyboard, then call menu_text()
    ACT_ASK_TAG = 8,
    ACT_CONNECT = 16, // the way of m->way: to cfg->server, as a host, or to the game m->near_id
    ACT_REQUEST_START = 32,
    ACT_PLAY_SINGLE = 64,
    ACT_PLAY_ONLINE = 128,
    ACT_EXIT = 256,
    ACT_LINK = 1024, // cfg->mac_link may have changed: start or stop the link
    ACT_FORGET = 2048, // the paired computer
    ACT_SPEED_TEST = 4096,
    ACT_WIRELESS_TEST = 32768,
    ACT_LOOK = 8192, // savelist_look(), then menu_saves()
    ACT_ASK_NAME = 16384, // for the save save_edit
    ACT_ROOM = 131072, // open the collection room; when it closes, menu_room_over()
    ACT_SAVE = 65536, // carry out save_do on save_edit, look at the list again, then menu_save_done()
};

typedef enum { TEXT_SERVER, TEXT_TAG, TEXT_NAME } TextKind;
typedef enum { SAVES_PLAY, SAVES_HOST, SAVES_LOBBY } SavesFor; // what a save is chosen for. HOST: before the lobby opens
typedef enum { SAVE_RENAME, SAVE_COPY, SAVE_DELETE } SaveDo;
#define SAVE_NEW (-1) // as save_id: one that is not on the card yet

typedef struct {
    Screen screen, back_to; // back_to: where SCR_MESSAGE returns
    int cursor, back_row;
    bool go_on_after_tag; // with the chosen row
    NifWay way; // of the session
    // Local wireless
    NifNear near[NIF_NEAR_MAX];
    int nears;        // -1: the first look around is not finished
    bool near_chosen; // the player has moved the cursor
    uint32_t near_id;
    char near_tag[NIF_TAG_MAX + 1];
    char message[240];
    // The list of saves: its first row is a new one
    const SaveList *list; // NULL = not known yet
    SavesFor saves_for;
    int first, list_row; // the row at the top of the page, also on SCR_BUTTONS; the one that led to the page about it
    int save_id;    // the chosen one, for playing; 0 = none, SAVE_NEW
    SaveEntry save;  // what the list says about it
    int save_edit;  // the one that page is about
    char save_name[SAVE_NAME_MAX + 1]; // for SAVE_RENAME
    SaveDo save_do;
    bool save_busy; // the card is at work: buttons do not count
    bool ask_delete;
    bool ask_leave; // the lobby of a local host, which ends for the guests too
    int ask_cursor; // of either question: 0 = Yes
    bool unborn;    // the new save that was just played has never been written
    bool host;      // this player starts, and has the save that is played. Set it before each menu_update()
    bool room;      // the collection room can be opened. Set it as well
    bool guests;    // others are in the lobby. Set it as well
    // SCR_BUTTONS
    bool choosing;    // the next button pressed is for the chosen row
    uint32_t pressed; // 3DS buttons newly pressed, only looked at then. Set it as well
} Menu;

void menu_init(Menu *m);
int menu_rows(const Menu *m, const Config *cfg); // selectable rows on this screen
void menu_row_text(const Menu *m, const Config *cfg, int row, char *out, size_t size);
unsigned menu_update(Menu *m, Config *cfg, unsigned keys, NifState net, bool can_start, const char *net_error);
// Keyboard result for ACT_ASK_SERVER, _TAG or _NAME. text NULL = cancelled.
unsigned menu_text(Menu *m, Config *cfg, TextKind kind, const char *text);
void menu_message(Menu *m, Screen back_to, const char *text);
// For each picture of SCR_NEAR: what nif_scan_list() says. True: the star stands on something else now, so a button pressed
// in this picture was not meant for it.
bool menu_near(Menu *m, const NifNear *games, int count);
void menu_near_text(const Menu *m, char *out, size_t size); // about the chosen game
const char *menu_near_value(const NifNear *n, char *out, size_t size);
#define MENU_LIST_ROWS 6
void menu_saves(Menu *m, const SaveList *l); // the answer to ACT_LOOK
void menu_save_done(Menu *m, const SaveList *l, SaveResult r, int made); // to ACT_SAVE. made: the number of the copy
void menu_scroll(Menu *m, int by); // a finger has moved the list by so many rows
const SaveEntry *menu_save(const Menu *m, int row); // of the list. NULL: a new one, or no such row
const SaveEntry *menu_save_by(const Menu *m, int id); // or NULL
const SaveEntry *menu_chosen(const Menu *m); // the save that will be played, NULL: a new one, or none is chosen
bool menu_in_lobby(const Menu *m); // a session is open, also behind the list of saves
void menu_date(int64_t when, char *out, size_t size); // "27 Dec 2026", "" if not known
// The sound for one menu_update(): was = the menu before it. -1: none.
int menu_sound(const Menu *was, const Menu *now, const Config *cfg, unsigned keys, unsigned actions);
void menu_room_over(Menu *m); // back to the lobby
unsigned menu_game_over(Menu *m, bool online, const char *why); // why NULL: the player chose to leave. Returns actions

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

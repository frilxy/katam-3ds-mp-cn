// The buttons a player has chosen for the game. The menus of the app always keep their own.
#pragma once
#include "keys.h"
#include <stdbool.h>
#include <stddef.h>

#define BUTTONS_ALL 0xCFFFu // the 3DS buttons that can be chosen: libctru's KEY_* bits, without touch and the sticks
#define BUTTONS_TEXT_MAX 64

void buttons_defaults(uint8_t button[GAME_BUTTONS]);
bool buttons_are_default(const uint8_t button[GAME_BUTTONS]);
// The lowest of the pressed bits is for this button of the game from now on. If another one had it, the two change places,
// so none is ever without. False: nothing that can be chosen.
bool buttons_choose(uint8_t button[GAME_BUTTONS], int which, uint32_t pressed);
const char *buttons_name(int bit); // "A", "START", "Up"
int buttons_in_row(int row);       // the list on the screen: which button of the game a row is about
const char *buttons_label(int which); // what it does in the game
// For the settings file: the names in the order of the key word. Anything that is not ten different buttons is refused whole.
void buttons_format(const uint8_t button[GAME_BUTTONS], char out[BUTTONS_TEXT_MAX]);
bool buttons_parse(uint8_t button[GAME_BUTTONS], const char *text);

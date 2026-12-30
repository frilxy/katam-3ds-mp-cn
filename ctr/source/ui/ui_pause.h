// Who has paused, on the pause screens of everybody else.
//
// On these three screens (area map, world map, help) the original shows B QUIT only to the player who
// pressed START, and leaves its place empty for the others. There the name stands, in the letters of that
// screen. It is drawn into the finished picture, in the game's own pixels and with the colours that its
// palettes have in this frame, so it is enlarged and fades like everything around it.
#pragma once
#include "../app.h"
#include "../app_wide.h"

void pause_init(void); // when a game begins, after ui_art(): takes the letters and the Kirby from the ROM
// On all consoles, before the optional online name below.
void pause_help_draw(const AppPicture *p);
// Between app_picture() and the upload of a new picture. tag: the name of who paused.
void pause_draw(const AppPicture *p, const AppPause *who, const char *tag);

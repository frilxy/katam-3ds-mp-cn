// Small things laid over a picture that something else has drawn. The menus are in ui_draw.h.
#pragma once

void draw_notice(float y, const char *notice); // on the bottom screen; NULL draws nothing
void draw_shade(float width, float black); // over what this screen shows so far, 0 to 1

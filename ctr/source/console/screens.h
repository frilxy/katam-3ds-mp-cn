// Drawing of the menus. No decisions are made here; see ../menu.h.
#pragma once
#include "../link_if.h"
#include "../menu.h"

// Between video_begin() and video_end().
void draw_menu(const Menu *m, const Config *cfg, const NifLobby *lobby, NifState net, LinkState link, const char *about,
               const char *notice);
void draw_players(const NifLobby *lobby, float y, uint8_t cpu_mask, int ping_ms); // bottom screen, in play
void draw_notice(float y, const char *notice); // on the bottom screen; NULL draws nothing
void draw_plain(const char *title, const char *body, const char *keys); // a whole frame of its own
void draw_progress(const char *title, float done); // likewise, 0..1

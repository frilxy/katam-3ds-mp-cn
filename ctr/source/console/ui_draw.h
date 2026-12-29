// Shows source/ui on both screens.
#pragma once
#include "../picture.h"
#include "../ui/ui_menu.h"
#include "../ui/ui_tag.h"

// Once, before the first picture. Takes 704 KB of linear memory and 512 KB of the heap. Until one of the next two
// was called only UI_BLACK can be shown. False: no memory; the other calls then do nothing.
bool ui_draw_init(void);
void ui_draw_exit(void); // the GPU must be done with the last frame

// The look of the menus, all at once: behind black. The ROM may still be read, as long as what is in rom_ranges.c
// is there; nothing of it is needed later. False: not a ROM this knows.
bool ui_draw_art(const uint8_t *rom, size_t rom_size);
void ui_draw_simple(void); // from the next picture on; without a ROM, for messages

// Between video_begin() and video_end(). black: 0 to 1, laid over the picture.
// They return what was tapped, for ui_keys().
int ui_draw(const UiView *v, const MapInput *touch, float black); // both screens
// Only the bottom one, for UI_PLAY. `again`: it showed something else before, or black is changing.
// A new page takes some pictures to draw. Until then this draws nothing and returns UI_NOTHING.
int ui_draw_bottom(const UiView *v, const MapInput *touch, bool again, float black);
// UI_OVER, each picture before the map is drawn. It draws a small part ahead of time, a larger one while something
// waits to be seen. shown: ui_draw_over_show() has something to lay over the map.
int ui_draw_over(const UiView *v, const MapInput *touch, bool *shown);
void ui_draw_over_show(void);
bool ui_draw_bottom_ready(void); // false: the page of the last ui_draw_bottom() is not complete, show what was there

// On the top screen, after video_show_picture(). tag: NULL or "" = none.
// With place.drawn.w = 0 it only prepares the names; from the lobby on, that spares the first game picture.
void ui_draw_tags(const char *const tag[4], const uint8_t colour[4], const TagHead head[4], PicturePlace place);

// After ui_draw_tags(), while the game stands still: for whom, or -1 if this console has lost its connection.
void ui_draw_waiting(int who, PicturePlace place);

typedef struct {
    float worst_us;      // CPU time of one call
    float worst_play_us; // the same for the bottom screen in play
} UiTimes;
UiTimes ui_draw_times(void);

// Shows source/ui on both screens.
#pragma once
#include "../picture.h"
#include "../ui/ui_menu.h"
#include "../ui/ui_tag.h"

// Once, before the first menu picture. Takes 704 KB of linear memory and 512 KB of the heap, and draws
// the simple art. False: no memory; the other calls then do nothing.
bool ui_draw_init(void);
void ui_draw_exit(void); // the GPU must be done with the last frame

// Changes to the game's art. Returns at once; ui_draw() reads it in small steps, and all of the
// rest before a UI_BLACK. The ROM must stay where it is until ui_draw_art_ready().
// False: not a ROM this knows, the simple art stays.
bool ui_draw_art(const uint8_t *rom, size_t rom_size);
bool ui_draw_art_ready(void);

// Between video_begin() and video_end(). black: 0 to 1, laid over the picture.
// They return what was tapped, for ui_keys().
int ui_draw(const UiView *v, const MapInput *touch, float black); // both screens
// Only the bottom one, for UI_PLAY. `again`: it showed something else before, or black is changing.
int ui_draw_bottom(const UiView *v, const MapInput *touch, bool again, float black);

// On the top screen, after video_show_picture(). tag: NULL or "" = none.
// With place.drawn.w = 0 it only prepares the names; from the lobby on, that spares the first game picture.
void ui_draw_tags(const char *const tag[4], const TagHead head[4], PicturePlace place);

typedef struct {
    float worst_us, worst_step_us; // CPU time of one call, without and with only the reading of the art
    uint32_t steps;
} UiTimes;
UiTimes ui_draw_times(void);

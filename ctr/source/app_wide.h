// The wide view: the game drawn at 400x240 in original pixel size instead of
// 240x160 enlarged. It only reads the game: state, snapshots, checksums and
// timing are the same with it on or off.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define APP_WIDE_W 400
#define APP_WIDE_H 240

typedef enum {
    APP_WIDE_OK,        // the picture is wide
    APP_WIDE_OFF,       // switched off
    APP_WIDE_ROOM,      // the room is too small
    APP_WIDE_SCREEN,    // title, menu, cutscene, sub-game: made for 240x160
    APP_WIDE_TROUBLE,   // something unexpected; the classic picture is always right
} AppWideReason;

typedef struct {
    const uint16_t *pixels; // BGR555, red low, as app_framebuffer()
    int width, height;      // 400x240 or 240x160
    int stride;             // in pixels
    int left, top;          // where the original 240x160 view starts inside this picture
    AppWideReason reason;
} AppPicture;

void app_wide_set(bool on);            // takes effect with the next drawn frame
void app_picture(AppPicture *out);     // the last drawn frame; never fails

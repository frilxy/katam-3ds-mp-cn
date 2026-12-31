// The wide view: the game drawn at 400x240 in original pixel size instead of
// 240x160 enlarged. Drawing only reads the game. But offline this setting also
// says by which picture objects come to life, from the next room on
// (port/core/wide_rule.h). Online that is always the wide one, on every console.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define APP_WIDE_W 400
#define APP_WIDE_H 240

typedef enum {
    APP_WIDE_OK,        // the picture is wide: in every room and on every screen
    APP_WIDE_OFF,       // switched off in the settings: the classic picture
    // The game does not give these any more, only stand-ins for it do. The numbers are those of WideReason in port/ppu.
    APP_WIDE_ROOM, APP_WIDE_SCREEN, APP_WIDE_TROUBLE,
} AppWideReason;

typedef enum {
    APP_BGR555,   // the GBA's order, red low
    APP_RGBX5551, // the texture's order, red high; the lowest bit means nothing
} AppColours;

typedef struct {
    const uint16_t *pixels;
    int width, height;      // 400x240 or 240x160
    int stride;             // in pixels
    int left, top;          // where the original 240x160 view starts inside this picture
    AppWideReason reason;
    int colours;            // AppColours. Not an enum here: the game library has enums of four bytes, the app of one
    bool for_chip;          // lies in the memory of app_picture_memory(), ready for console/picture_gx.h
} AppPicture;

static inline uint16_t app_bgr555(const AppPicture *p, uint16_t c) { // one pixel of it in the GBA's order
    return p->colours == APP_BGR555 ? c : (uint16_t)(c >> 11 | (c >> 1 & 0x3E0) | (c << 9 & 0x7C00));
}

void app_wide_set(bool on);            // takes effect with the next drawn frame
void app_picture(AppPicture *out);     // the last drawn frame; never fails

// Draws into this memory from now on: 512x240 pixels for the wide picture and 256x176 for the classic one, kept as long as
// the program runs. before() is called ahead of every drawing into it and has to wait until nobody reads it any more.
// Before the first frame. Weak: NULL in older game libraries.
void app_picture_memory(uint16_t *wide, uint16_t *classic, void (*before)(void)) __attribute__((weak));

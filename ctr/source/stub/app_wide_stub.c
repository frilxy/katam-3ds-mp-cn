// The wide view of the test pattern in app_stub.c: a one-pixel checkerboard
// with the classic picture in the middle, so that filtering or an offset of a
// single pixel shows. While the first ball is near the left wall the "room" is
// too small for the wide view.
#include "app_wide_stub.h"
#include "../app.h"
#include <string.h>

#define LEFT ((APP_WIDE_W - APP_FB_W) / 2)
#define TOP ((APP_WIDE_H - APP_FB_H) / 2)

static uint16_t wide[APP_WIDE_W * APP_WIDE_H] __attribute__((aligned(4)));
static bool on;
static AppWideReason reason = APP_WIDE_OFF;

void app_wide_set(bool now) { on = now; }

void app_wide_stub_draw(void) {
    AppPlayerPos p = {0};
    app_player_pos(0, &p);
    reason = !on ? APP_WIDE_OFF : p.x < 24 ? APP_WIDE_ROOM : APP_WIDE_OK;
    if (reason != APP_WIDE_OK) return;
    for (int y = 0; y < APP_WIDE_H; y++)
        for (int x = 0; x < APP_WIDE_W; x++) {
            bool edge = x == 0 || y == 0 || x == APP_WIDE_W - 1 || y == APP_WIDE_H - 1;
            wide[y * APP_WIDE_W + x] = edge ? 0x7FFF : (x ^ y) & 1 ? 0x2108 : 0x4210;
        }
    for (int y = 0; y < APP_FB_H; y++)
        memcpy(wide + (y + TOP) * APP_WIDE_W + LEFT, app_framebuffer() + y * APP_FB_W, APP_FB_W * sizeof *wide);
}

void app_picture(AppPicture *out) {
    if (reason == APP_WIDE_OK) *out = (AppPicture){wide, APP_WIDE_W, APP_WIDE_H, APP_WIDE_W, LEFT, TOP, reason, APP_BGR555, false};
    else *out = (AppPicture){app_framebuffer(), APP_FB_W, APP_FB_H, APP_FB_W, 0, 0, reason, APP_BGR555, false};
}

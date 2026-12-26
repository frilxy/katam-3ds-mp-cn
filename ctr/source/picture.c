#include "picture.h"
#include "app.h"
#include <string.h>

#define SCREEN_W 400
#define SCREEN_H 240

const char *const picture_name[PICTURE_SIZES] = {"Wide", "Classic 1.5x", "Classic 1x"};
const char *const picture_key[PICTURE_SIZES] = {"wide", "classic_1.5x", "classic_1x"};

PictureSize picture_next(PictureSize now) { return (PictureSize)(((unsigned)now + 1) % PICTURE_SIZES); }

void picture_parse(PictureSize *out, const char *key) {
    for (int i = 0; i < PICTURE_SIZES; i++)
        if (!strcmp(key, picture_key[i])) *out = (PictureSize)i;
}

PicturePlace picture_place(const AppPicture *p, PictureSize want, const PicturePlace *last) {
    bool big = p->width == APP_FB_W && want != PICTURE_SMALL;
    // Just switched to wide, but this frame was drawn before that: do not enlarge
    // it for the one refresh until the first wide frame.
    if (want == PICTURE_WIDE && last->drawn.w == APP_FB_W) big = false;
    float s = big ? 1.5f : 1.0f;
    float w = (float)p->width * s, h = (float)p->height * s;
    PicturePlace r = {.drawn = {(SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h}, .enlarged = big};
    r.view = (Rect){r.drawn.x + (float)p->left * s, r.drawn.y + (float)p->top * s, APP_FB_W * s, APP_FB_H * s};
    r.seen = r.drawn;
    return r;
}

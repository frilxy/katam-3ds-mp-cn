// How large the game picture is drawn, and where. The picture itself says if it
// is wide; the setting only says what is wanted, so size and content of a frame
// can never disagree.
#pragma once
#include "app_wide.h"
#include "nametag.h"

typedef enum {
    PICTURE_WIDE,  // 400x240, one to one. In small rooms a smaller wide picture enlarged 1.5 times;
                   // where the game has none: as PICTURE_BIG
    PICTURE_BIG,   // 240x160 enlarged 1.5 times
    PICTURE_SMALL, // 240x160, one to one
    PICTURE_SIZES
} PictureSize;

extern const char *const picture_name[PICTURE_SIZES]; // for people
extern const char *const picture_key[PICTURE_SIZES];  // for config.txt

PictureSize picture_next(PictureSize now);
void picture_parse(PictureSize *out, const char *key); // unknown: *out stays

typedef struct {
    Rect drawn;  // the whole picture on the top screen; it may reach over the edges a little
    Rect seen;   // the part of it that is on the screen
    Rect view;   // the part of it that the original shows; positions in GBA pixels count from here
    bool enlarged; // 1.5 times
} PicturePlace;

// last: what was returned for the frame before; {0} at the start of a game.
PicturePlace picture_place(const AppPicture *p, PictureSize want, const PicturePlace *last);

// What this frame looks like, for people. want is the setting.
const char *picture_label(const AppPicture *p, PictureSize want);

#include "nametag.h"
#include "app.h"
#include "../../net/tag_valid.h"
#include <string.h>
#ifdef REAL_GAME
#include "../../port/core/paints.h"
#else
#include "../../port/core/paints.inc" // else it is part of the game
#endif

const uint8_t *name_colour(int slot, uint8_t colour) {
    // The first four are what the slots have without a paint. The dark ones (grey, blue, brown) are lighter than the Kirby.
    static const uint8_t rgb[][3] = {
        {255, 150, 190}, {255, 220, 70}, {255, 95, 80}, {110, 220, 110}, {255, 255, 255}, {150, 150, 160}, {130, 210, 255},
        {110, 150, 255}, {195, 145, 255}, {50, 225, 175}, {255, 160, 50}, {215, 150, 115}, {255, 105, 215}, {205, 205, 215}};
    if (paint_is_ours(colour)) return kPaintName[colour - PAINT_OURS];
    return rgb[colour < sizeof rgb / sizeof *rgb ? colour : slot & 3];
}

const uint8_t *name_letter(const uint8_t *rgb, int i, int n) {
    return rgb == kPaintName[PAINT_RAINBOW - PAINT_OURS] ? paint_letter(i, n) : rgb;
}

int name_letters(const char *tag) {
    int n = 0;
    for (const char *s = tag; *s;) {
        const unsigned char c = (unsigned char)*s;
        if (c < 0x80) {
            n += c != ' ';
            s++;
        } else if ((c & 0xf0) == 0xe0 && s[1] && s[2]) {
            n++, s += 3;
        } else {
            n++, s++;
        }
    }
    return n;
}

bool nametag_valid(const char *tag, const char **why) {
    switch (tag_check(tag, strlen(tag))) {
    case TAG_CHECK_OK: *why = ""; return true;
    case TAG_CHECK_EMPTY: *why = "Enter a name."; break;
    case TAG_CHECK_LONG: *why = "Up to 4 Chinese characters or 12 English characters."; break;
    case TAG_CHECK_SPACE: *why = "No spaces at the start or end."; break;
    case TAG_CHECK_HAN: *why = "This Chinese character is not supported."; break;
    case TAG_CHECK_CHAR: *why = "Only letters, numbers, Chinese characters and - _ ."; break;
    default: *why = "This name is not allowed."; break;
    }
    return false;
}

static float clamp(float v, float lo, float hi) { return v > hi ? (hi < lo ? lo : hi) : v < lo ? lo : v; }

// What the game shows on top of everything, in GBA pixels from the nearest
// corner of the picture: phone and battery; lives and health; area name or boss.
static const struct { bool right, bottom; float w, h; } status[] = {
    {false, false, 34, 18}, {false, true, 134, 16}, {true, true, 84, 18}};

Rect nametag_put(int px, int py, float w, float h, Rect view, Rect drawn) {
    const float gap = 2;
    float sx = view.w / APP_FB_W, sy = view.h / APP_FB_H;
    Rect r = {view.x + ((float)px + 0.5f) * sx - w / 2, view.y + (float)py * sy - gap - h, w, h};
    float right = drawn.x + drawn.w, low = drawn.y + drawn.h;
    r.x = clamp(r.x, drawn.x, right - w);
    r.y = clamp(r.y, drawn.y, low - h);
    for (size_t i = 0; i < sizeof status / sizeof *status; i++) {
        float sw = status[i].w * sx, sh = status[i].h * sy;
        if (status[i].right ? r.x + w <= right - sw : r.x >= drawn.x + sw) continue;
        if (status[i].bottom) r.y = clamp(r.y, drawn.y, low - sh - h);
        else r.y = clamp(r.y, drawn.y + sh, low - h);
    }
    return r;
}

Rect nametag_place(int px, int py, float w, float h, Rect pic) { return nametag_put(px, py, w, h, pic, pic); }

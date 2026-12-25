#include "nametag.h"
#include "app.h"
#include <string.h>

// Pink, yellow, red, green: the game's four Kirbys. The order is an
// assumption.
const uint8_t player_colour[4][3] = {{255, 150, 190}, {255, 220, 70}, {255, 95, 80}, {110, 220, 110}};

bool nametag_valid(const char *tag, const char **why) {
    size_t n = 0;
    for (; tag[n]; n++) {
        char c = tag[n];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' ||
                  c == '_' || c == '.';
        if (n >= NAMETAG_MAX) {
            *why = "The nametag can be at most 12 characters.";
            return false;
        }
        if (!ok) {
            *why = "Use only A-Z, a-z, 0-9, space, and - _ . in the nametag.";
            return false;
        }
    }
    if (n == 0) {
        *why = "The nametag needs at least 1 character.";
        return false;
    }
    if (tag[0] == ' ' || tag[n - 1] == ' ') {
        *why = "The nametag cannot start or end with a space.";
        return false;
    }
    *why = "";
    return true;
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

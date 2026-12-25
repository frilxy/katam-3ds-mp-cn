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

Rect nametag_place(int px, int py, float w, float h, Rect pic) {
    const float gap = 2;
    float sx = pic.w / APP_FB_W, sy = pic.h / APP_FB_H;
    Rect r = {pic.x + ((float)px + 0.5f) * sx - w / 2, pic.y + (float)py * sy - gap - h, w, h};
    r.x = clamp(r.x, pic.x, pic.x + pic.w - w);
    r.y = clamp(r.y, pic.y, pic.y + pic.h - h);
    return r;
}

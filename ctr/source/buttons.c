#include "buttons.h"
#include <stdio.h>
#include <string.h>

enum { BITS = 16 };
static const char *const name[BITS] = {"A", "B", "SELECT", "START", "Right", "Left", "Up", "Down",
                                       "R", "L", "X", "Y", NULL, NULL, "ZL", "ZR"};
static const char *const key[BITS] = {"a", "b", "select", "start", "right", "left", "up", "down", "r", "l", "x", "y", NULL, NULL, "zl", "zr"};
static const char *const label[GAME_BUTTONS] = {"Jump", "Inhale", "Drop ability", "Pause", "Right", "Left", "Up", "Down", "Phone", "Warp star"};
static const uint8_t in_row[GAME_BUTTONS] = {0, 1, 2, 3, 9, 8, 6, 7, 5, 4};

void buttons_defaults(uint8_t button[GAME_BUTTONS]) {
    for (int i = 0; i < GAME_BUTTONS; i++) button[i] = (uint8_t)i;
}

bool buttons_are_default(const uint8_t button[GAME_BUTTONS]) {
    for (int i = 0; i < GAME_BUTTONS; i++)
        if (button[i] != i) return false;
    return true;
}

bool buttons_choose(uint8_t button[GAME_BUTTONS], int which, uint32_t pressed) {
    uint8_t bit = 0;
    pressed &= BUTTONS_ALL;
    if (!pressed) return false;
    while (!(pressed >> bit & 1)) bit++;
    for (int i = 0; i < GAME_BUTTONS; i++)
        if (button[i] == bit) button[i] = button[which];
    button[which] = bit;
    return true;
}

const char *buttons_name(int bit) { return name[bit]; }
int buttons_in_row(int row) { return in_row[row]; }
const char *buttons_label(int which) { return label[which]; }

void buttons_format(const uint8_t button[GAME_BUTTONS], char out[BUTTONS_TEXT_MAX]) {
    size_t n = 0;
    for (int i = 0; i < GAME_BUTTONS; i++) n += (size_t)snprintf(out + n, BUTTONS_TEXT_MAX - n, "%s%s", i ? "," : "", key[button[i]]);
}

bool buttons_parse(uint8_t button[GAME_BUTTONS], const char *text) {
    uint8_t read[GAME_BUTTONS];
    uint32_t seen = 0;
    for (int i = 0; i < GAME_BUTTONS; i++) {
        const size_t n = strcspn(text, ",");
        int bit = 0;
        while (bit < BITS && !(key[bit] && strlen(key[bit]) == n && !memcmp(key[bit], text, n))) bit++;
        if (bit == BITS || seen >> bit & 1 || text[n] != (i < GAME_BUTTONS - 1 ? ',' : 0)) return false;
        seen |= 1u << bit;
        read[i] = (uint8_t)bit;
        text += n + 1;
    }
    memcpy(button, read, sizeof read);
    return true;
}

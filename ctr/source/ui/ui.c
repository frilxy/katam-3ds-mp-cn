#include "ui_int.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { TOP = UI_TEX_TOP, LOW = UI_TEX_BOTTOM, SPR = UI_TEX_SPRITES };
enum { TOP_W = 400, LOW_W = 320, H = 240, FOOT_Y = 216, GROUND = 176, LOW_GROUND = 200, FEET = 206 };
enum { WALK_SHOTS = 10, STAR_SHOTS = 5, SHOT_STAND = 40, SHOT_STAR = 44, CELL = 32 };
#define PALE RGB5(27, 27, 28)
#define ALARM RGB5(23, 3, 4)
#define SUN RGB5(31, 27, 8)

static uint16_t *const *tex;
static uint16_t *spare;
static bool rom_art;
static UiView now;
static bool drawn; // a picture is in the textures
static bool redo;  // it is not the one of `now`
static int loading; // step of ui_art_step(), 0 = none. Until the last one the old picture stays
static uint32_t frame;
static int held; // what the finger is on
static bool was_down;
static uint16_t dirty_from[UI_TEX_COUNT], dirty_to[UI_TEX_COUNT];

static struct {
    int x, dir, wait;
} walker[MAP_PLAYERS];
static uint32_t seed;

static uint32_t chance(uint32_t n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
}

// --- Pictures that move ------------------------------------------------------------

static Box cell(int i) { return (Box){i % 8 * CELL, i / 8 * CELL, CELL, CELL}; }

static void draw_star(Box c) { // the cursor without a ROM
    for (int y = 0; y < 16; y++) {
        static const uint8_t half[16] = {1, 1, 2, 2, 3, 8, 7, 6, 5, 4, 5, 5, 6, 6, 4, 2};
        for (int x = -half[y]; x < half[y]; x++) {
            bool notch = y > 11 && (x < 0 ? -x : x + 1) < (y - 11) * 2 - 1;
            if (!notch) put(SPR, c.x + 16 + x, c.y + 8 + y, x == -half[y] || x == half[y] - 1 || !y ? RGB5(31, 21, 4) : WHITE_);
        }
    }
}

static void put_shot(int at, unsigned anim, unsigned variant, int shot, int x, int y, const uint16_t *pal) {
    static uint8_t px[CELL * CELL];
    Pic p = {CELL, CELL, px};
    wipe(SPR, cell(at));
    art_sprite(&p, anim, variant, shot, x, y);
    blit(SPR, &p, (Box){0, 0, CELL, CELL}, cell(at).x, cell(at).y, pal);
}

static void draw_kirby(int s) { // only from the ROM
    uint16_t pal[16] = {0};
    sprite_palette((Anim){0x15, (uint8_t)s}, pal);
    for (int i = 0; i < WALK_SHOTS; i++) put_shot(s * WALK_SHOTS + i, 1, 0, i, 16, 20, pal);
    put_shot(SHOT_STAND + s, 0, 0, 0, 16, 20, pal);
}

static void draw_cursor(void) {
    uint16_t pal[16] = {0};
    if (rom_art) sprite_palette((Anim){ANIM_CURSOR, 2}, pal);
    for (int i = 0; i < STAR_SHOTS; i++) {
        if (rom_art) put_shot(SHOT_STAR + i, ANIM_CURSOR, 2, i, 0, 0, pal);
        else wipe(SPR, cell(SHOT_STAR + i)), draw_star(cell(SHOT_STAR + i));
    }
}

static int step_of_walk(uint32_t t) {
    static const uint8_t wait[WALK_SHOTS] = {4, 8, 4, 2, 2, 4, 8, 4, 2, 2}; // the game's own timing
    int i = 0;
    for (t %= 40; t >= wait[i]; t -= wait[i++]) {}
    return i;
}

// --- Parts --------------------------------------------------------------------------

static void foot(const char *s) {
    if (!*s) return;
    fill(TOP, (Box){0, FOOT_Y, TOP_W, H - FOOT_Y}, art.head_pal[1]);
    Font f = font_width(FONT_TEXT, s) <= TOP_W - 16 ? FONT_TEXT : FONT_SMALL;
    font_draw(TOP, f, (TOP_W - font_width(f, s)) / 2, f == FONT_TEXT ? FOOT_Y + 4 : FOOT_Y + 8, s, WHITE_, -1);
}

static void head(UiIcon icon, const char *s) {
    char caps[28];
    int i = 0;
    for (; s[i] && i < 27; i++) caps[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
    caps[i] = 0;
    int w = HEAD_CAP + 2 + font_width(FONT_TEXT, caps) + 2 + HEAD_END;
    art_chain(TOP, w - HEAD_END, TOP_W);
    stretch_bar(TOP, &art.head[icon], HEAD_CAP, HEAD_END, 0, 0, w, art.head_pal);
    font_draw(TOP, FONT_TEXT, HEAD_CAP + 2, 6, caps, WHITE_, -1);
}

static void inset(int t, Box b, const uint16_t *pal) {
    fill(t, b, pal[5]);
    fill(t, (Box){b.x + 1, b.y + 1, b.w - 2, b.h - 2}, pal[1]);
    fill(t, (Box){b.x + 1, b.y + b.h - 2, b.w - 2, 1}, pal[9]);
}

static void value_text(int t, Box b, const char *s, uint16_t ink, bool right) {
    Font f = font_width(FONT_TEXT, s) <= b.w - 8 ? FONT_TEXT : FONT_SMALL;
    size_t n = strlen(s);
    while (n && font_width_n(f, s, n) > b.w - 8) n--; // a very long address
    font_draw_n(t, f, right ? b.x + b.w - 4 - font_width_n(f, s, n) : b.x + 5, f == FONT_TEXT ? b.y + 2 : b.y + 6, s, n, ink, -1);
}

static uint16_t bar_ink(bool gold) { return gold ? art.bar_pal[1][1] : RGB5(9, 9, 10); }

static void bar(int t, int x, int y, int w, bool gold, const char *label, const char *value) {
    const uint16_t *pal = art.bar_pal[gold];
    stretch_bar(t, &art.bar, BAR_CAP, BAR_END, x, y, w, pal);
    font_draw(t, FONT_BAR, x + BAR_CAP + 6, y + 5, label, bar_ink(gold), gold ? pal[7] : PALE);
    if (!*value) return;
    int from = x + BAR_CAP + 6 + font_width(FONT_BAR, label) + 10, room = x + w - 12 - from;
    int want = font_width(FONT_TEXT, value) + 12;
    if (want < 72) want = 72;
    if (want > room) want = room;
    Box b = {x + w - 12 - want, y + 3, want, 18};
    inset(t, b, pal);
    value_text(t, b, value, gold ? WHITE_ : PALE, false);
}

static int lines_height(int lines) { return 16 + lines * 16; }

static void text_box(int t, Box b, const char *s, uint16_t ink) {
    int lines = font_wrap(-1, FONT_TEXT, 0, 0, b.w - 28, 16, 12, true, s, 0), h = lines_height(lines);
    if (h < b.h) b.y += (b.h - h) / 2;
    b.h = h;
    stretch_box(t, &art.box, 10, 14, 6, b, art.box_pal);
    font_wrap(t, FONT_TEXT, b.x + 14, b.y + 10, b.w - 28, 16, 12, true, s, ink);
}

static void window(int t, Box b) {
    static uint16_t pal[16];
    memcpy(pal, art.bar_pal[1], sizeof pal);
    if (!rom_art) pal[3] = RGB5(31, 24, 4), pal[1] = RGB5(0, 10, 23);
    stretch_box(t, &art.frame, 12, 30, 33, b, pal);
}

static void disc(int t, int x, int y, char key, bool dim) {
    static const uint8_t in[15] = {5, 3, 2, 1, 1, 0, 0, 0, 0, 0, 1, 1, 2, 3, 5};
    uint16_t gold = dim ? RGB5(20, 20, 20) : art.box_pal[2], ink = art.box_pal[6];
    int w = key == 'S' ? 42 : 15;
    for (int j = 0; j < 15; j++) fill(t, (Box){x + in[j], y + j, w - 2 * in[j], 1}, gold);
    const char s[2] = {key, 0};
    if (key == 'S') font_draw(t, FONT_SMALL, x + (43 - font_width(FONT_SMALL, "START")) / 2, y + 4, "START", ink, -1);
    else font_draw(t, FONT_TEXT, x + (16 - font_width(FONT_TEXT, s)) / 2, y + 2, s, ink, -1);
}

static void player_bar(int t, int i, const UiPlayer *p, int x, int y, int w) {
    const uint16_t *pal = art.bar_pal[p->present];
    stretch_bar(t, &art.bar, BAR_CAP, BAR_END, x, y, w, pal);
    if (art.number[i].w) {
        uint16_t own[16];
        memcpy(own, pal, sizeof own);
        if (!p->present) own[1] = bar_ink(false), own[7] = PALE;
        blit(t, &art.number[i], (Box){0, 0, 33, 13}, x + 22, y + 5, own);
    } else {
        char s[3] = {'P', (char)('1' + i), 0};
        font_draw(t, FONT_TEXT, x + 34, y + 5, s, bar_ink(p->present), p->present ? pal[7] : PALE);
    }
    Box name = {x + 62, y + 3, w - 62 - 74, 18}, ping = {x + w - 68, y + 3, 56, 18};
    char s[24];
    inset(t, name, pal);
    inset(t, ping, pal);
    const char *shown = p->present ? p->tag : p->cpu ? "CPU" : "waiting...";
    value_text(t, name, shown, !p->present ? PALE : p->local ? SUN : WHITE_, false);
    int right = name.x + name.w - 4;
    if (p->present && p->starts) disc(t, right -= 42, y + 5, 'S', false), right -= 5;
    // Your own name is yellow; the word is there too if the name leaves room for it.
    if (p->present && p->local && name.x + 5 + font_width(FONT_TEXT, shown) + 8 + font_width(FONT_TEXT, "you") <= right)
        font_draw(t, FONT_TEXT, right - font_width(FONT_TEXT, "you"), name.y + 2, "you", SUN, -1);
    if (!p->present) return;
    if (p->cpu) snprintf(s, sizeof s, "CPU");
    else if (p->ping_ms >= 0) snprintf(s, sizeof s, "%d ms", p->ping_ms > 9999 ? 9999 : p->ping_ms);
    else snprintf(s, sizeof s, "-");
    value_text(t, ping, s, WHITE_, true);
}

// --- Rows and buttons on the bottom screen --------------------------------------------

static Box row_box(int i) {
    int free = H - 8 - (now.button[0].label[0] ? 40 : 0) - (now.below[0] ? 60 : 0), pitch = now.rows <= 3 ? 48 : 38;
    int from = 8 + (free - 8 - pitch * now.rows) / 2;
    return (Box){32, from + i * pitch, 280, pitch};
}

static Box button_box(int i) {
    int n = (now.button[0].label[0] != 0) + (now.button[1].label[0] != 0);
    if (now.kind == UI_TITLE) return (Box){LOW_W - 8 - 112, H - 8 - 32, 112, 32};
    bool only = n == 1;
    return (Box){only ? 86 : 8 + i * 156, H - 8 - 44, 148, 44};
}

static void button(int i) {
    const UiButton *b = &now.button[i];
    Box at = button_box(i);
    if (!b->label[0]) return;
    int key = b->key == 'S' ? 50 : b->key ? 23 : 0, w = key + font_width(FONT_TEXT, b->label);
    uint16_t pal[16];
    memcpy(pal, art.box_pal, sizeof pal);
    if (b->dim) pal[1] = RGB5(11, 11, 12), pal[2] = RGB5(20, 20, 20);
    if (held == UI_BUTTON + i && !b->dim) pal[1] = RGB5(31, 22, 0), pal[2] = WHITE_;
    stretch_box(LOW, &art.box, 10, 14, 6, at, pal);
    int x = at.x + (at.w - w) / 2, y = at.y + (at.h - 12) / 2;
    if (key) disc(LOW, x, y - 2, b->key, b->dim);
    font_draw(LOW, FONT_TEXT, x + key, y, b->label, b->dim ? RGB5(22, 22, 22) : WHITE_, -1);
}

// --- Whole screens ---------------------------------------------------------------------

static void restore(int t) {
    memcpy(tex[t], spare + (t == LOW ? 512 * 256 : 0), 2 * 512 * 256);
    dirty_from[t] = 0, dirty_to[t] = 256;
}

static void progress_bar(int y, int percent) {
    enum { W = 82 };
    int x = (TOP_W - 184) / 2;
    const uint16_t *pal = art.bar_pal[1];
    char s[8];
    if (percent > 100) percent = 100;
    snprintf(s, sizeof s, "%d%%", percent);
    stretch_bar(TOP, &art.bar, BAR_CAP, BAR_END, x, y, 184, pal);
    blit(TOP, &art.progress, (Box){0, 0, W, 18}, x + 40, y + 3, pal);
    int full = percent / 10;
    if (full) blit(TOP, &art.filled[full - 1], (Box){0, 0, art.filled[full - 1].w, 18}, x + 40, y + 3, art.progress_pal);
    inset(TOP, (Box){x + 126, y + 3, 46, 18}, pal);
    value_text(TOP, (Box){x + 126, y + 3, 46, 18}, s, WHITE_, true);
}

static void draw_screen(void);

static void draw_top(void) {
    draw_screen();
    if (!now.alert[0] || now.kind == UI_BLACK) return;
    uint16_t pal[16];
    int lines = font_wrap(-1, FONT_TEXT, 0, 0, 292, 16, 5, true, now.alert, 0), h = lines_height(lines);
    Box b = {40, FOOT_Y - 4 - h, 320, h}; // where the Kirbys walk, over no control
    memcpy(pal, art.box_pal, sizeof pal);
    pal[1] = ALARM;
    stretch_box(TOP, &art.box, 10, 14, 6, b, pal);
    font_wrap(TOP, FONT_TEXT, b.x + 14, b.y + 10, b.w - 28, 16, 5, true, now.alert, WHITE_);
}

static void draw_screen(void) {
    if (now.kind == UI_BLACK) {
        fill(TOP, (Box){0, 0, TOP_W, H}, 0);
        for (int i = 0; now.progress > 0 && i < 3; i++)
            fill(TOP, (Box){186 + i * 12, 118, 4, 4}, i == now.progress % 3 ? SUN : RGB5(7, 7, 9));
        dirty_from[TOP] = 0, dirty_to[TOP] = 256;
        return;
    }
    restore(TOP);
    foot(now.help);
    if (now.kind == UI_TITLE) {
        art_logo(80, 12);
        return;
    }
    head(now.icon, now.title);
    if (now.kind == UI_LOBBY) {
        for (int i = 0; i < MAP_PLAYERS; i++) player_bar(TOP, i, &now.player[i], 48, 32 + i * 32, 336);
        if (now.progress >= 0) progress_bar(166, now.progress);
        return;
    }
    if (now.kind == UI_NUMBER) {
        char s[12];
        snprintf(s, sizeof s, "%03d %03d", now.number / 1000 % 1000, now.number % 1000);
        window(TOP, (Box){40, 36, 320, 132});
        font_wrap(TOP, FONT_TEXT, 60, 52, 280, 16, 2, true, now.text, WHITE_);
        font_big(TOP, (TOP_W - font_big_width(5, s)) / 2, 84, 5, s, SUN, art.bar_pal[1][5]);
        return;
    }
    if (now.kind == UI_ASK) {
        int lines = font_wrap(-1, FONT_TEXT, 0, 0, 268, 18, 7, true, now.text, 0), h = lines * 18 + 32 < 72 ? 72 : lines * 18 + 32;
        window(TOP, (Box){48, 32 + (140 - h) / 2, 304, h});
        font_wrap(TOP, FONT_TEXT, 66, 32 + (140 - lines * 18) / 2 + 3, 268, 18, 7, true, now.text, WHITE_);
        return;
    }
    if (now.text[0]) text_box(TOP, (Box){40, 32, 320, now.progress >= 0 ? 100 : 140}, now.text, WHITE_);
    if (now.progress >= 0) progress_bar(144, now.progress);
}

static void draw_row(int i) {
    Box b = row_box(i);
    bool on = held >= UI_ROW && held < UI_BUTTON ? held == i : i == now.cursor;
    bar(LOW, b.x, b.y + (b.h - BAR_H) / 2, b.w, on, now.row[i].label, now.row[i].value);
}

static void draw_player(int i) { player_bar(LOW, i, &now.player[i], 32, 8 + i * 28, 280); }

static bool anyone(const UiView *v) {
    bool any = false;
    for (int i = 0; i < MAP_PLAYERS; i++) any |= v->player[i].present || v->player[i].cpu;
    return any;
}

// Between the players and the buttons of UI_PLAY: a problem, else a question or a hint.
static const Box middle = {8, 120, 304, 64};
static void draw_middle(void) {
    const char *s = now.alert[0] ? now.alert : now.below;
    if (!*s) return;
    uint16_t pal[16];
    memcpy(pal, art.box_pal, sizeof pal);
    if (now.alert[0]) pal[1] = ALARM;
    bool small = font_wrap(-1, FONT_TEXT, 0, 0, middle.w - 28, 16, 9, true, s, 0) > 3;
    int lines = font_wrap(-1, small ? FONT_SMALL : FONT_TEXT, 0, 0, middle.w - 28, 12, 4, true, s, 0), h = small ? 16 + lines * 12 : lines_height(lines);
    Box b = {middle.x, middle.y + (middle.h - h) / 2, middle.w, h};
    stretch_box(LOW, &art.box, 10, 14, 6, b, pal);
    font_wrap(LOW, small ? FONT_SMALL : FONT_TEXT, b.x + 14, b.y + 10, b.w - 28, small ? 12 : 16, 4, true, s, WHITE_);
}

static void draw_low(void) {
    if (now.kind == UI_BLACK) {
        fill(LOW, (Box){0, 0, LOW_W, H}, 0);
        dirty_from[LOW] = 0, dirty_to[LOW] = 256;
        return;
    }
    restore(LOW);
    if (now.kind == UI_PLAY) {
        for (int i = 0; i < MAP_PLAYERS && anyone(&now); i++) draw_player(i);
        draw_middle();
        for (int i = 0; i < UI_BUTTONS; i++) button(i);
        return;
    }
    for (int i = 0; i < now.rows; i++) draw_row(i);
    for (int i = 0; i < UI_BUTTONS; i++) button(i);
    if (now.below[0]) {
        int bottom = now.button[0].label[0] ? H - 8 - 44 - 8 : H - 8, lines = font_wrap(-1, FONT_TEXT, 0, 0, 276, 16, 9, true, now.below, 0);
        int h = lines_height(lines), top = now.rows ? row_box(now.rows - 1).y + row_box(0).h : 8;
        text_box(LOW, (Box){8, top + (bottom - top - h) / 2, 304, h}, now.below, WHITE_);
    }
}

// --- Small changes, so that a new ping or a press costs little while the game runs -------

static void clean(Box b) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++) {
            int at = (y / 8 * 64 + x / 8) * 64 + spread[x & 7] + 2 * spread[y & 7];
            tex[LOW][at] = spare[512 * 256 + at];
        }
    if (dirty_from[LOW] == dirty_to[LOW]) dirty_from[LOW] = (uint16_t)b.y, dirty_to[LOW] = (uint16_t)(b.y + b.h);
    if (b.y < dirty_from[LOW]) dirty_from[LOW] = (uint16_t)b.y;
    if (b.y + b.h > dirty_to[LOW]) dirty_to[LOW] = (uint16_t)(b.y + b.h);
}

static void redraw(int choice) {
    if (choice == UI_NOTHING) return;
    if (choice >= UI_BUTTON) {
        clean(button_box(choice - UI_BUTTON));
        button(choice - UI_BUTTON);
        return;
    }
    for (int i = 0; i < now.rows; i++) clean(row_box(i)), draw_row(i); // the cursor's row changes too
}

// From one UI_PLAY to the next only what differs is drawn. False: everything must be.
static bool draw_changes(const UiView *v) {
    if (!drawn || loading || v->kind != UI_PLAY || now.kind != UI_PLAY || anyone(v) != anyone(&now)) return false;
    const UiView old = now;
    now = *v;
    for (int i = 0; i < MAP_PLAYERS && anyone(v); i++) {
        if (!memcmp(&v->player[i], &old.player[i], sizeof(UiPlayer))) continue;
        clean((Box){32, 8 + i * 28, 280, BAR_H});
        draw_player(i);
    }
    if (strcmp(v->alert, old.alert) || strcmp(v->below, old.below)) clean(middle), draw_middle();
    for (int i = 0; i < UI_BUTTONS; i++) {
        if (!memcmp(&v->button[i], &old.button[i], sizeof(UiButton))) continue;
        if (held == UI_BUTTON + i) held = UI_NOTHING; // it is another button now
        clean(button_box(i));
        button(i);
    }
    return true;
}

// --- Interface -----------------------------------------------------------------------

static void scene(bool low, int from, int to) {
    art_scene(low ? CLEAN_LOW : CLEAN_TOP, low ? LOW_W : TOP_W, low ? LOW_GROUND : GROUND, from, to);
}

void ui_init(uint16_t *const texels[UI_TEX_COUNT], uint16_t *spare_bytes) {
    static uint16_t *t[UI_TEX_COUNT];
    memcpy(t, texels, sizeof t);
    tex = t, spare = spare_bytes;
    memset(spare, 0, UI_SPARE_BYTES);
    draw_use(texels, spare);
    rom_art = false, loading = 0;
    art_simple();
    font_simple();
    scene(false, 0, H), scene(true, 0, H);
    draw_cursor();
    for (int i = 0; i < UI_TEX_COUNT; i++) dirty_from[i] = 0, dirty_to[i] = ui_tex_h[i];
    drawn = false;
    held = UI_NOTHING, was_down = true;
    if (!seed) {
        seed = 7;
        for (int i = 0; i < MAP_PLAYERS; i++) walker[i].x = 70 + i * 80, walker[i].dir = i % 2 ? 1 : -1, walker[i].wait = 40 * i;
    }
}

bool ui_art_begin(const MapMemory *mem) {
    if (rom_art || loading) return true;
    if (!art_from_rom(mem)) return false;
    loading = 1;
    return true;
}

bool ui_art_ready(void) { return rom_art; }

bool ui_art_step(void) {
    enum { PIECES = 1, LETTERS = 100, SCENES = 200, SPRITES = 300, BAND = 20 }; // values of `loading`
    if (!loading) return false;
    if (loading < LETTERS) {
        loading = art_step(loading - PIECES) ? loading + 1 : LETTERS;
    } else if (loading < SCENES) {
        loading = font_step(loading == LETTERS) ? LETTERS + 1 : SCENES;
    } else if (loading < SPRITES) {
        int i = loading - SCENES, n = H / BAND;
        scene(i >= n, i % n * BAND, (i % n + 1) * BAND);
        loading = i + 1 < 2 * n ? loading + 1 : SPRITES;
    } else if (loading < SPRITES + MAP_PLAYERS) {
        draw_kirby(loading++ - SPRITES); // not on the screen yet
    } else {
        rom_art = true, loading = 0;
        draw_cursor();
        dirty_from[SPR] = 0, dirty_to[SPR] = 256;
        redo = true;
    }
    return loading != 0;
}

static bool in_box(Box b, const MapInput *t) { return t->x >= b.x && t->x < b.x + b.w && t->y >= b.y && t->y < b.y + b.h; }

static int under(const MapInput *t) {
    if (now.kind == UI_BLACK) return UI_NOTHING;
    for (int i = 0; i < now.rows; i++)
        if (in_box(row_box(i), t)) return UI_ROW + i;
    for (int i = 0; i < UI_BUTTONS; i++)
        if (now.button[i].label[0] && !now.button[i].dim && in_box(button_box(i), t)) return UI_BUTTON + i;
    return UI_NOTHING;
}

static void walk(void) {
    for (int i = 0; i < MAP_PLAYERS; i++) {
        if (walker[i].wait > 0) {
            if (!--walker[i].wait) walker[i].dir = walker[i].x < 60 ? 1 : walker[i].x > TOP_W - 60 ? -1 : chance(2) ? 1 : -1;
            continue;
        }
        if (frame % 2) walker[i].x += walker[i].dir;
        if (walker[i].x < 24 || walker[i].x > TOP_W - 24 || !chance(400)) walker[i].wait = 60 + (int)chance(180);
    }
}

int ui_update(const UiView *v, const MapInput *touch) {
    int was = held, tapped = UI_NOTHING;
    frame++;
    walk();
    if (!drawn || memcmp(v, &now, sizeof now) != 0) {
        if (!draw_changes(v)) {
            // A finger that is still down was not meant for the new screen.
            if (!drawn || v->kind != now.kind || v->rows != now.rows || memcmp(v->button, now.button, sizeof now.button)) held = UI_NOTHING, was_down = true;
            now = *v;
            redo = true;
        }
    }
    if (touch->down && !was_down) held = under(touch);
    else if (touch->down && held != UI_NOTHING && under(touch) != held) held = UI_NOTHING;
    if (!touch->down && held != UI_NOTHING) tapped = held, held = UI_NOTHING;
    was_down = touch->down;
    if (loading && drawn) {
        redo |= held != was;
    } else if (redo) {
        if (now.kind != UI_PLAY) draw_top(); // the game is there
        draw_low();
        redo = false, drawn = true;
    } else if (held != was) {
        redraw(was), redraw(held);
    }
    return tapped;
}

static void add(UiList *l, int t, Box b, int x, int y, bool flip) {
    if (l->count < UI_QUADS)
        l->quads[l->count++] = (UiQuad){.x = (int16_t)x, .y = (int16_t)y, .w = (uint16_t)b.w, .h = (uint16_t)b.h, .u = (uint16_t)b.x,
                                       .v = (uint16_t)b.y, .tex = (uint8_t)t, .flip = flip ? MAP_FLIP_X : 0};
}

UiList ui_list(bool bottom) {
    UiList l = {.count = 0};
    if (!drawn) return l;
    add(&l, bottom ? LOW : TOP, (Box){0, 0, bottom ? LOW_W : TOP_W, H}, 0, 0, false);
    if (now.kind == UI_BLACK) return l;
    if (bottom) {
        static const uint8_t turn[4] = {0, 2, 4, 2}; // up, right, down, left
        int i = (int)(frame / 10 % 4);
        if (now.rows && now.cursor >= 0 && now.cursor < now.rows && held == UI_NOTHING) {
            Box b = row_box(now.cursor);
            add(&l, SPR, cell(SHOT_STAR + turn[i]), b.x - 20, b.y + (b.h - CELL) / 2 - 3, i == 3);
        }
        return l;
    }
    if (!rom_art || (now.alert[0] && now.kind != UI_LOBBY)) return l;
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (now.kind == UI_LOBBY) {
            if (now.player[s].present) add(&l, SPR, cell(s * WALK_SHOTS + step_of_walk(frame + 9u * (unsigned)s)), 22, 28 + s * 32, false);
            continue;
        }
        bool still = walker[s].wait > 0;
        Box c = cell(still ? SHOT_STAND + s : s * WALK_SHOTS + step_of_walk(frame + 9u * (unsigned)s));
        add(&l, SPR, c, walker[s].x - 16, FEET - 28 + s % 2 * 4, walker[s].dir < 0);
    }
    return l;
}

void ui_dirty(uint16_t from[UI_TEX_COUNT], uint16_t to[UI_TEX_COUNT]) {
    memcpy(from, dirty_from, sizeof dirty_from);
    memcpy(to, dirty_to, sizeof dirty_to);
    memset(dirty_from, 0, sizeof dirty_from);
    memset(dirty_to, 0, sizeof dirty_to);
}

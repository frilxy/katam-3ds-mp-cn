#include "ui_int.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { TOP = UI_TEX_TOP, LOW = UI_TEX_BOTTOM, SPR = UI_TEX_SPRITES };
enum { TOP_W = 400, LOW_W = 320, H = 240, FOOT_Y = 216, GROUND = 176, LOW_GROUND = 200, FEET = 206 };

// The measures of every page.
enum {
    GAP = 6,                            // between things of one group
    SPACE = 12,                         // between groups, and at the edges of the screen
    PITCH = BAR_H + GAP,                // bars, also those of the players
    BLOCK_W = LOW_W - 2 * SPACE,        // all that is on the bottom screen, and the windows on the top one
    WIDE_W = TOP_W - 2 * SPACE,         // the lobby on the top screen
    BUTTON_H = 30,
    BUTTON_W = (BLOCK_W - GAP) / 2,     // two fill the block; one alone is as wide, in the middle
    BUTTON_Y = H - SPACE - BUTTON_H,    // all else on the bottom screen is centred above it, with or without buttons
    STAR_IN = 16, KIRBY_IN = 28,        // room for them at the left end of a bar, within the block
    STAR_UP = 11,                       // the star is at the upper tip of its bar, both as in the original
    STAGE_Y = BAR_H + SPACE,            // the top screen between the banner and the ground
    STAGE_H = GROUND - SPACE - STAGE_Y,
    PEOPLE_H = MAP_PLAYERS * PITCH - GAP,
    LINE = 16, INK = 12,                // running text: pitch, and height of a capital
    PAD = 10, FRAME_PAD = 18,           // from the edge of a window to the letters, on all sides
};
enum { WALK_SHOTS = 10, STAR_SHOTS = 5, STAR_STEPS = 13, SHOT_STAND = 40, SHOT_STAR = 44, CELL = 32 };
#define PALE RGB5(27, 27, 28)
#define ALARM RGB5(23, 3, 4)
#define SUN RGB5(31, 27, 8)

static uint16_t *tex[UI_TEX_COUNT];
static uint16_t *spare;
static bool rom_art;
static UiView now;
static bool drawn; // a picture is in the textures
static bool redo;  // it is not the one of `now`
// UI_PLAY is drawn in cells: into the texture of the top screen, which nobody sees then, and over to the
// bottom one when all are done.
enum { CELL_X = 160, CELL_Y = 8, CELLS_X = LOW_W / CELL_X, CELLS = CELLS_X * H / CELL_Y };
static uint64_t undrawn, changed; // a bit for each cell. changed: the bottom texture does not have it yet
static bool fresh; // the page has not been on the screen yet
static uint32_t frame;
static int star_step; // which of the STAR_STEPS frames of its round the cursor is in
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

static void draw_star(Box c, int turn) { // the cursor without a ROM, turned to the right by quarters
    for (int y = 0; y < 16; y++) {
        static const uint8_t half[16] = {1, 1, 2, 2, 3, 8, 7, 6, 5, 4, 5, 5, 6, 6, 4, 2};
        for (int x = -half[y]; x < half[y]; x++) {
            bool notch = y > 11 && (x < 0 ? -x : x + 1) < (y - 11) * 2 - 1;
            int px = x, py = y - 8;
            for (int i = 0; i < turn; i++) {
                int was = px;
                px = -1 - py, py = was;
            }
            if (!notch) put(SPR, c.x + 16 + px, c.y + 16 + py, x == -half[y] || x == half[y] - 1 || !y ? RGB5(31, 21, 4) : WHITE_);
        }
    }
}

static void draw_glow(Box c) { // what flashes up between two pictures of the star
    for (int y = -16; y < 16; y++)
        for (int x = -16; x < 16; x++) {
            int far = (2 * x + 1) * (2 * x + 1) + (2 * y + 1) * (2 * y + 1);
            if (far < 32 * 32) put(SPR, c.x + 16 + x, c.y + 16 + y, far < 20 * 20 ? WHITE_ : far < 25 * 25 ? RGB5(0, 31, 31) : far < 29 * 29 ? RGB5(0, 20, 31) : RGB5(0, 10, 31));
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
    static const uint8_t from[STAR_SHOTS] = {0, 1, 2, 4, 6}; // the glow is there after every picture of the star
    uint16_t pal[16] = {0};
    if (rom_art) sprite_palette((Anim){ANIM_CURSOR, 2}, pal);
    for (int i = 0; i < STAR_SHOTS; i++) {
        Box c = cell(SHOT_STAR + i);
        if (rom_art) put_shot(SHOT_STAR + i, ANIM_CURSOR, 2, from[i], 0, 0, pal);
        else if (wipe(SPR, c), i == 1) draw_glow(c);
        else draw_star(c, i ? i : 1);
    }
}

static int step_of_walk(uint32_t t) {
    static const uint8_t wait[WALK_SHOTS] = {4, 8, 4, 2, 2, 4, 8, 4, 2, 2}; // the game's own timing
    int i = 0;
    for (t %= 40; t >= wait[i]; t -= wait[i++]) {}
    return i;
}

// --- Parts --------------------------------------------------------------------------

#ifndef __3DS__
char ui_misfit[256]; // for the test: a text that was cut off, or lacks a letter
static void must_fit(bool fits, const char *text) {
    if (!fits) snprintf(ui_misfit, sizeof ui_misfit, "%s", *text ? text : "(empty)");
}
#else
#define must_fit(fits, text) ((void)sizeof((fits) && (text))) // not worked out on the console
#endif

static int middle_of(int h, Font f) { return (h + 1 - font_ink(f)) / 2; } // where letters begin in something h high

static void foot(const char *s) {
    if (!*s) return;
    const int w = font_width(FONT_FOOT, s);
    must_fit(w <= TOP_W - 2 * SPACE && font_has(FONT_FOOT, s), s);
    fill(TOP, (Box){0, FOOT_Y, TOP_W, H - FOOT_Y}, art.head_pal[1]);
    font_draw(TOP, FONT_FOOT, (TOP_W - w) / 2, FOOT_Y + middle_of(H - FOOT_Y, FONT_FOOT), s, WHITE_, -1);
}

static void head(UiIcon icon, const char *s) {
    int w = HEAD_CAP + 2 + font_width(FONT_TITLE, s) + 2 + HEAD_END;
    must_fit(w <= TOP_W - SPACE && font_has(FONT_TITLE, s), s);
    art_chain(TOP, w - HEAD_END, TOP_W);
    stretch_bar(TOP, &art.head[icon], HEAD_CAP, HEAD_END, 0, 0, w, art.head_pal);
    font_draw(TOP, FONT_TITLE, HEAD_CAP + 2, middle_of(BAR_H, FONT_TITLE), s, WHITE_, -1);
}

static void inset(int t, Box b, const uint16_t *pal) {
    fill(t, b, pal[5]);
    fill(t, (Box){b.x + 1, b.y + 1, b.w - 2, b.h - 2}, pal[1]);
    fill(t, (Box){b.x + 1, b.y + b.h - 2, b.w - 2, 1}, pal[9]);
}

// Percentages have the digits of the file bars. All else in a field is a name, an address or a word: running text.
static Font value_font(const char *s) {
    const size_t digits = strspn(s, "0123456789");
    return digits && !strcmp(s + digits, "%") ? FONT_VALUE : FONT_TEXT;
}

static void value_text(int t, Box b, const char *s, uint16_t ink, bool right) {
    const Font f = value_font(s);
    size_t n = strlen(s);
    must_fit(font_width(f, s) <= b.w - 8 && font_has(f, s), s);
    while (n && font_width_n(f, s, n) > b.w - 8) n--;
    font_draw_n(t, f, right ? b.x + b.w - 5 - font_width_n(f, s, n) : b.x + 5, b.y + middle_of(b.h - 2, f), s, n, ink, -1);
}

static uint16_t bar_ink(bool gold) { return gold ? art.bar_pal[1][1] : RGB5(9, 9, 10); }

enum { LABEL_X = BAR_CAP + 6, VALUE_END = 12, VALUE_GAP = 12, VALUE_W = 72 };

// The fields for the values are all of one width on a page.
static int field_width(void) {
    int most = 0;
    for (int i = 0; i < now.rows; i++) {
        const char *s = now.row[i].value;
        int w = font_width(value_font(s), s) + 12;
        if (*s && w < VALUE_W) w = VALUE_W;
        if (*s && w > most) most = w;
    }
    return most;
}

typedef struct {
    int lines, h;
} Setting;

// A text with its window: not more than `most` lines.
static Setting set_text(const char *s, int w, int pad, int most) {
    int lines = font_wrap(-1, FONT_TEXT, 0, 0, w - 2 * pad, LINE, 20, true, s, 0);
    must_fit(lines <= most && font_has(FONT_TEXT, s), s);
    if (lines > most) lines = most;
    return (Setting){lines, (lines - 1) * LINE + INK + 2 * pad};
}

// A window as high as its text, in the middle of `in`.
static void text_box(int t, Box in, const char *s, int most, uint16_t field) {
    uint16_t pal[16];
    Setting set = set_text(s, in.w, PAD, most);
    Box b = {in.x, in.y + (in.h - set.h) / 2, in.w, set.h};
    memcpy(pal, art.box_pal, sizeof pal);
    pal[1] = field;
    stretch_box(t, &art.box, 10, 14, 6, b, pal);
    font_wrap(t, FONT_TEXT, b.x + PAD, b.y + PAD, b.w - 2 * PAD, LINE, set.lines, true, s, WHITE_);
}

static void window(int t, Box b) {
    static uint16_t pal[16];
    memcpy(pal, art.bar_pal[1], sizeof pal);
    if (!rom_art) pal[3] = RGB5(31, 24, 4), pal[1] = RGB5(0, 10, 23);
    b.w += rom_art; // the last column of the ROM's frame is empty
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
        font_draw(t, FONT_ENTRY, x + 34, y + middle_of(BAR_H, FONT_ENTRY), s, bar_ink(p->present), p->present ? pal[7] : PALE);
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

static int row_y(int i) { // the bar
    int h = now.rows * PITCH - GAP + (now.below[0] ? SPACE + set_text(now.below, BLOCK_W, PAD, 9).h : 0);
    return (BUTTON_Y - h) / 2 + i * PITCH;
}
static Box row_box(int i) { return (Box){SPACE, row_y(i) - GAP / 2, BLOCK_W, PITCH}; } // what a finger hits

static Box button_box(int i) {
    bool only = !now.button[0].label[0] || !now.button[1].label[0];
    return (Box){only ? (LOW_W - BUTTON_W) / 2 : SPACE + i * (BUTTON_W + GAP), BUTTON_Y, BUTTON_W, BUTTON_H};
}

static void button(int i) {
    const UiButton *b = &now.button[i];
    Box at = button_box(i);
    if (!b->label[0]) return;
    int key = b->key == 'S' ? 50 : b->key ? 23 : 0, w = key + font_width(FONT_BUTTON, b->label);
    must_fit(w <= BUTTON_W - 2 * PAD && font_has(FONT_BUTTON, b->label), b->label);
    uint16_t pal[16];
    memcpy(pal, art.box_pal, sizeof pal);
    if (b->dim) pal[1] = RGB5(11, 11, 12), pal[2] = RGB5(20, 20, 20);
    if (held == UI_BUTTON + i && !b->dim) pal[1] = RGB5(31, 22, 0), pal[2] = WHITE_;
    stretch_box(LOW, &art.box, 10, 14, 6, at, pal);
    int x = at.x + (at.w - w) / 2;
    if (key) disc(LOW, x, at.y + 7, b->key, b->dim);
    font_draw(LOW, FONT_BUTTON, x + key, at.y + 7 + middle_of(15, FONT_BUTTON), b->label, b->dim ? RGB5(22, 22, 22) : WHITE_, -1);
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
    char s[16];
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

static const Box lobby_text = {SPACE, STAGE_Y + PEOPLE_H + SPACE, WIDE_W, FOOT_Y - SPACE - (STAGE_Y + PEOPLE_H + SPACE)};

static Box alert_box(void) { // where the Kirbys walk
    if (now.kind == UI_LOBBY) return lobby_text;
    int h = set_text(now.alert, BLOCK_W, PAD, 4).h;
    return (Box){(TOP_W - BLOCK_W) / 2, FOOT_Y - SPACE - h, BLOCK_W, h};
}

static void draw_top(void) {
    draw_screen();
    if (now.alert[0] && now.kind != UI_BLACK) text_box(TOP, alert_box(), now.alert, now.kind == UI_LOBBY ? 2 : 4, ALARM);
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
        for (int i = 0; i < MAP_PLAYERS; i++) player_bar(TOP, i, &now.player[i], SPACE + KIRBY_IN, STAGE_Y + i * PITCH, WIDE_W - KIRBY_IN);
        if (now.progress >= 0) progress_bar(lobby_text.y + (lobby_text.h - BAR_H) / 2, now.progress);
        else if (now.text[0]) text_box(TOP, lobby_text, now.text, 2, art.box_pal[1]);
        return;
    }
    Box stage = {(TOP_W - BLOCK_W) / 2, STAGE_Y, BLOCK_W, STAGE_H};
    if (now.alert[0]) stage.h = alert_box().y - SPACE - STAGE_Y;
    if (now.kind == UI_NUMBER) {
        enum { SCALE = 5, NUMBER_H = 2 * FRAME_PAD + INK + SPACE + SCALE * INK };
        char s[12];
        snprintf(s, sizeof s, "%03d %03d", now.number / 1000 % 1000, now.number % 1000);
        stage.y += (stage.h - NUMBER_H) / 2, stage.h = NUMBER_H;
        window(TOP, stage);
        font_wrap(TOP, FONT_TEXT, stage.x + FRAME_PAD, stage.y + FRAME_PAD, BLOCK_W - 2 * FRAME_PAD, LINE, 1, true, now.text, WHITE_);
        font_big(TOP, (TOP_W - font_big_width(SCALE, s)) / 2, stage.y + FRAME_PAD + INK + SPACE, SCALE, s, SUN, art.bar_pal[1][5]);
        return;
    }
    if (now.kind == UI_ASK) {
        Setting t = set_text(now.text, BLOCK_W, FRAME_PAD, 5);
        stage.y += (stage.h - t.h) / 2, stage.h = t.h;
        window(TOP, stage);
        font_wrap(TOP, FONT_TEXT, stage.x + FRAME_PAD, stage.y + FRAME_PAD, BLOCK_W - 2 * FRAME_PAD, LINE, t.lines, true, now.text, WHITE_);
        return;
    }
    int bar = now.progress >= 0 ? SPACE + BAR_H : 0, h = now.text[0] ? set_text(now.text, BLOCK_W, PAD, 7).h : 0, y = stage.y + (stage.h - h - bar) / 2;
    if (h) text_box(TOP, (Box){stage.x, y, BLOCK_W, h}, now.text, 7, art.box_pal[1]);
    if (bar) progress_bar(y + h + SPACE, now.progress);
}

static void draw_row(int i) {
    const char *label = now.row[i].label, *value = now.row[i].value;
    int x = SPACE + STAR_IN, y = row_y(i), w = BLOCK_W - STAR_IN;
    bool gold = held >= UI_ROW && held < UI_BUTTON ? held == i : i == now.cursor;
    const uint16_t *pal = art.bar_pal[gold];
    const int field = field_width();
    must_fit(font_width(FONT_ENTRY, label) <= w - LABEL_X - VALUE_END - (*value ? VALUE_GAP + field : 0) && font_has(FONT_ENTRY, label), label);
    stretch_bar(LOW, &art.bar, BAR_CAP, BAR_END, x, y, w, pal);
    font_draw(LOW, FONT_ENTRY, x + LABEL_X, y + middle_of(BAR_H, FONT_ENTRY), label, bar_ink(gold), gold ? pal[7] : PALE);
    if (!*value) return;
    Box b = {x + w - VALUE_END - field, y + 3, field, 18};
    inset(LOW, b, pal);
    value_text(LOW, b, value, gold ? WHITE_ : PALE, true);
}

static Box play_box(int i) { return (Box){SPACE, SPACE + i * PITCH, BLOCK_W, BAR_H}; }
static void draw_player(int i) { player_bar(LOW, i, &now.player[i], play_box(i).x, play_box(i).y, play_box(i).w); }

static bool anyone(const UiView *v) {
    bool any = false;
    for (int i = 0; i < MAP_PLAYERS; i++) any |= v->player[i].present || v->player[i].cpu;
    return any;
}

// Between the players and the buttons of UI_PLAY: a problem, else a question or a hint.
static Box middle(void) {
    const int h = BUTTON_Y - SPACE - PEOPLE_H;
    return (Box){SPACE, anyone(&now) ? BUTTON_Y - h : (BUTTON_Y - h) / 2, BLOCK_W, h};
}
static void draw_middle(void) {
    const char *s = now.alert[0] ? now.alert : now.below;
    if (*s) text_box(LOW, middle(), s, anyone(&now) ? 2 : 3, now.alert[0] ? ALARM : art.box_pal[1]);
}

static void draw_low(void) {
    if (now.kind == UI_BLACK) {
        fill(LOW, (Box){0, 0, LOW_W, H}, 0);
        dirty_from[LOW] = 0, dirty_to[LOW] = 256;
        return;
    }
    restore(LOW);
    for (int i = 0; i < now.rows; i++) draw_row(i);
    for (int i = 0; i < UI_BUTTONS; i++) button(i);
    if (now.below[0]) {
        int h = set_text(now.below, BLOCK_W, PAD, 9).h;
        text_box(LOW, (Box){SPACE, now.rows ? row_y(now.rows - 1) + BAR_H + SPACE : (BUTTON_Y - h) / 2, BLOCK_W, h}, now.below, 9, art.box_pal[1]);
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

// --- UI_PLAY, a part at a time while the game runs ------------------------------------

static void mark(Box b) {
    for (int y = b.y / CELL_Y; y <= (b.y + b.h - 1) / CELL_Y; y++)
        for (int x = b.x / CELL_X; x <= (b.x + b.w - 1) / CELL_X; x++) undrawn |= 1ull << (y * CELLS_X + x);
    changed |= undrawn;
}

static void mark_choice(int choice) {
    if (choice >= UI_BUTTON) mark(button_box(choice - UI_BUTTON));
}

// From one UI_PLAY to the next: only what differs.
static void change_play(const UiView *v) {
    const UiView old = now;
    bool people = anyone(v);
    if (people != anyone(&now)) fresh = true, mark((Box){0, 0, LOW_W, H});
    fresh |= v->icon != now.icon;
    for (int i = 0; i < UI_BUTTONS; i++)
        if (memcmp(v->button, old.button, sizeof old.button)) mark(button_box(i)); // they may move
    now = *v;
    for (int i = 0; i < MAP_PLAYERS && people; i++)
        if (memcmp(&v->player[i], &old.player[i], sizeof(UiPlayer))) mark(play_box(i));
    if (strcmp(v->alert, old.alert) || strcmp(v->below, old.below)) mark(middle());
    for (int i = 0; i < UI_BUTTONS; i++) {
        if (!memcmp(&v->button[i], &old.button[i], sizeof(UiButton))) continue;
        if (held == UI_BUTTON + i) held = UI_NOTHING; // it is another button now
        mark(button_box(i));
    }
}

static size_t cell_texel(int c) { return (size_t)(c / CELLS_X * 512 * CELL_Y + c % CELLS_X * CELL_X * CELL_Y); }
enum { CELL_BYTES = 2 * CELL_X * CELL_Y }; // in one piece, as tiles are 8 rows high

static void draw_cell(int c) {
    memcpy(tex[TOP] + cell_texel(c), spare + 512 * 256 + cell_texel(c), CELL_BYTES);
    draw_only(LOW, tex[TOP], (Box){c % CELLS_X * CELL_X, c / CELLS_X * CELL_Y, CELL_X, CELL_Y});
    for (int i = 0; i < MAP_PLAYERS && anyone(&now); i++)
        if (draw_cut(play_box(i)).w) draw_player(i);
    if (draw_cut(middle()).w) draw_middle();
    for (int i = 0; i < UI_BUTTONS; i++)
        if (draw_cut(button_box(i)).w) button(i);
    draw_only(LOW, tex[LOW], (Box){0, 0, 512, 256});
}

bool ui_page_step(void) {
    if (!changed) return false;
    if (undrawn) {
        draw_cell(__builtin_ctzll(undrawn));
        undrawn &= undrawn - 1;
        return true;
    }
    for (int c = 0; c < CELLS; c++)
        if (changed >> c & 1) memcpy(tex[LOW] + cell_texel(c), tex[TOP] + cell_texel(c), CELL_BYTES);
    int from = __builtin_ctzll(changed) / CELLS_X * CELL_Y, to = (63 - __builtin_clzll(changed)) / CELLS_X * CELL_Y + CELL_Y;
    if (dirty_from[LOW] == dirty_to[LOW]) dirty_from[LOW] = (uint16_t)from, dirty_to[LOW] = (uint16_t)to;
    if (from < dirty_from[LOW]) dirty_from[LOW] = (uint16_t)from;
    if (to > dirty_to[LOW]) dirty_to[LOW] = (uint16_t)to;
    changed = 0, fresh = false;
    return false;
}

void ui_page_opened(void) { fresh = true; }
bool ui_page_ready(void) { return now.kind != UI_PLAY || !fresh; }

// --- Interface -----------------------------------------------------------------------

static void scene(bool low, int from, int to) {
    art_scene(low ? CLEAN_LOW : CLEAN_TOP, low ? LOW_W : TOP_W, low ? LOW_GROUND : GROUND, from, to);
}

void ui_init(uint16_t *const texels[UI_TEX_COUNT], uint16_t *spare_bytes) {
    memcpy(tex, texels, sizeof tex);
    spare = spare_bytes;
    memset(spare, 0, UI_SPARE_BYTES);
    draw_use(texels, spare);
    rom_art = false;
    memset(&now, 0, sizeof now);
    for (int i = 0; i < UI_TEX_COUNT; i++) dirty_from[i] = 0, dirty_to[i] = ui_tex_h[i];
    drawn = fresh = false, undrawn = changed = 0;
    held = UI_NOTHING, was_down = true;
    if (!seed) {
        seed = 7;
        for (int i = 0; i < MAP_PLAYERS; i++) walker[i].x = 70 + i * 80, walker[i].dir = i % 2 ? 1 : -1, walker[i].wait = 40 * i;
    }
}

bool ui_art(const MapMemory *mem) {
    if (mem && !art_from_rom(mem)) return false;
    rom_art = mem != NULL;
    if (mem) art_rom(), font_rom();
    else art_simple(), font_simple();
    scene(false, 0, H), scene(true, 0, H);
    for (int i = 0; mem && i < MAP_PLAYERS; i++) draw_kirby(i);
    draw_cursor();
    dirty_from[SPR] = 0, dirty_to[SPR] = 256;
    redo = true;
    return true;
}

bool ui_art_ready(void) { return rom_art; }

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

// As in the original's own menu: a round takes its 12 frames and one more to begin again, and a cursor that
// moves is a frame ahead.
static void turn_star(const UiView *v) {
    if (!drawn || v->kind != now.kind || !now.rows) {
        star_step = 0;
        return;
    }
    star_step = star_step < STAR_STEPS - 1 ? star_step + 1 : 0;
    if (v->cursor != now.cursor && star_step < STAR_STEPS - 1) star_step++;
}

int ui_update(const UiView *v, const MapInput *touch) {
    int was = held, tapped = UI_NOTHING;
    frame++;
    walk();
    turn_star(v);
    if (!drawn || memcmp(v, &now, sizeof now) != 0) {
        if (drawn && !redo && v->kind == UI_PLAY && now.kind == UI_PLAY) {
            change_play(v);
        } else {
            // A finger that is still down was not meant for the new screen.
            if (!drawn || v->kind != now.kind || v->rows != now.rows || memcmp(v->button, now.button, sizeof now.button)) held = UI_NOTHING, was_down = true;
            now = *v;
            redo = true;
        }
    }
    if (now.kind == UI_PLAY) {
        if (redo) fresh = true;
        if (redo) redo = false, drawn = true, mark((Box){0, 0, LOW_W, H});
        if (fresh) held = UI_NOTHING, was_down = true;
        if (was != held) mark_choice(was);
        was = held;
    }
    if (touch->down && !was_down) held = under(touch);
    else if (touch->down && held != UI_NOTHING && under(touch) != held) held = UI_NOTHING;
    if (!touch->down && held != UI_NOTHING) tapped = held, held = UI_NOTHING;
    was_down = touch->down;
    if (now.kind == UI_PLAY) {
        if (held != was) mark_choice(was), mark_choice(held);
        if (!changed && !redo) fresh = false;
    } else if (redo) {
        draw_top(), draw_low();
        redo = fresh = false, drawn = true, undrawn = changed = 0;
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

static bool star_shown(void) { return now.rows && now.cursor >= 0 && now.cursor < now.rows && held == UI_NOTHING; }

UiList ui_list(bool bottom) {
    UiList l = {.count = 0};
    if (!drawn || (now.kind == UI_PLAY && !bottom)) return l; // the game is there
    add(&l, bottom ? LOW : TOP, (Box){0, 0, bottom ? LOW_W : TOP_W, H}, 0, 0, false);
    if (now.kind == UI_BLACK) return l;
    if (bottom) {
        static const uint8_t shown[STAR_STEPS] = {0, 0, 1, 2, 2, 1, 3, 3, 1, 4, 4, 1, 1}; // the game's own timing
        if (star_shown()) add(&l, SPR, cell(SHOT_STAR + shown[star_step]), SPACE, row_y(now.cursor) - STAR_UP, false);
        return l;
    }
    if (!rom_art || (now.alert[0] && now.kind != UI_LOBBY)) return l;
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (now.kind == UI_LOBBY) {
            if (now.player[s].present) add(&l, SPR, cell(s * WALK_SHOTS + step_of_walk(frame + 9u * (unsigned)s)), SPACE - 2, STAGE_Y - 8 + s * PITCH, false);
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

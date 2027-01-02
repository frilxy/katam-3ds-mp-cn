#include "ui_int.h"
#include "zh.h"
#include "../nametag.h" // name_colour
#include "../../../port/core/paints.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { TOP = UI_TEX_TOP, LOW = UI_TEX_BOTTOM, SPR = UI_TEX_SPRITES };
enum { TOP_W = 400, LOW_W = 320, H = 240, FOOT_Y = 216, GROUND = 176, LOW_GROUND = 200, FEET = 206 };

// The measures of every page.
enum {
    GAP = 6,                            // between things of one group
    SPACE = 12,                         // between groups, and at the edges of the screen
    PITCH = BAR_H + GAP,                // players; their bars and animations keep the original size
    BLOCK_W = LOW_W - 2 * SPACE,        // all that is on the bottom screen
    TEXT_W = 344,                       // instructions on the top screen
    WIDE_W = TOP_W - 2 * SPACE,         // the lobby on the top screen
    BUTTON_H = 34,
    BUTTON_W = (BLOCK_W - GAP) / 2,     // two fill the block; one alone is as wide, in the middle
    BUTTON_Y = H - SPACE - BUTTON_H,    // all else on the bottom screen is centred above it, with or without buttons
    STAR_IN = 16, KIRBY_IN = 25,        // room for them at the left end of a bar, within the block
    KIRBY_X = SPACE - 3,                // of his picture, so that he himself begins at the edge of the block
    STAR_UP = 11,                       // the star is at the upper tip of its bar, both as in the original
    STAGE_Y = BAR_H + SPACE,            // the top screen between the banner and the ground
    STAGE_H = GROUND - SPACE - STAGE_Y,
    PEOPLE_H = MAP_PLAYERS * PITCH - GAP,
    LINE = 21, INK = 16,                // full-size Chinese text
    LATIN_LINE = 16, LATIN_INK = 12,    // original running text; also used for compact Chinese
    PAD = 10, FRAME_PAD = 18,           // from the edge of a window to the letters, on all sides
};
enum { WALK_SHOTS = 10, STAR_SHOTS = 5, STAR_STEPS = 13, SHOT_STAND = 40, SHOT_STAR = 44, SHOT_SPRAY = 49, CELL = 32 };
enum { SPRAYED = 30, CLOUD = 16 }; // frames; pixels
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
static int drag_from = -1, dragged; // where the finger was when the list last moved, -1: it does not hold the list
static bool dragging;
static uint16_t dirty_from[UI_TEX_COUNT], dirty_to[UI_TEX_COUNT];

static struct {
    int x, dir, wait;
} walker[MAP_PLAYERS];
static uint32_t seed;
enum { KIRBY_SHOTS = WALK_SHOTS + 2 }; // walking, standing, and the four clouds of the spray in one, which have the Kirby's new colours
static uint8_t kirby[KIRBY_SHOTS][CELL * CELL]; // see to_tiles()
static uint8_t paint[MAP_PLAYERS], wanted[MAP_PLAYERS]; // the colours of the small Kirbys
static uint8_t laid[MAP_PLAYERS]; // which picture has the colours of this moment, + 1; 0: none, all have the still ones
static unsigned to_spray; // whose spray begins with the next picture
static uint8_t spray[MAP_PLAYERS]; // 0: none, 1: the picture with the new colour, then one more for each of the SPRAYED frames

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

static Box cloud_box(int s, int i) { return (Box){cell(SHOT_SPRAY + s).x + i % 2 * CLOUD, cell(SHOT_SPRAY + s).y + i / 2 * CLOUD, CLOUD, CLOUD}; }

// All of these only from the ROM.
static void draw_kirby(int s) {
    enum { MIDDLE = 16 + 20 }; // as draw_kirbys() places them
    StillKirby still;
    kirby_still(paint[s] < PAINT_END ? paint[s] : (uint8_t)s, false, &still);
    laid[s] = 0;
    for (int i = 0; i < KIRBY_SHOTS; i++)
        lay_tiles_rows(SPR, cell(i < WALK_SHOTS ? s * WALK_SHOTS + i : (i == WALK_SHOTS ? SHOT_STAND : SHOT_SPRAY) + s), kirby[i],
                       (const uint16_t (*)[16])still.pal, still.rows, still.row + STILL_AT - MIDDLE, false);
}

static void draw_kirbys(void) {
    static uint8_t px[CELL * CELL], one[CLOUD * CLOUD];
    Pic p = {CELL, CELL, px}, cloud = {CLOUD, CLOUD, one};
    for (int i = 0; i <= WALK_SHOTS; i++) art_sprite(&p, i < WALK_SHOTS, 0, i < WALK_SHOTS ? i : 0, 16, 20), to_tiles(kirby[i], &p);
    for (int i = 0; i < 4; i++) {
        art_sprite(&cloud, 0x389, 0x13, i, 8, 8);
        for (int y = 0; y < CLOUD; y++) memcpy(px + (i / 2 * CLOUD + y) * CELL + i % 2 * CLOUD, one + y * CLOUD, CLOUD);
    }
    to_tiles(kirby[WALK_SHOTS + 1], &p);
    for (int s = 0; s < MAP_PLAYERS; s++) draw_kirby(s);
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

static int shot_of(int s) { // which picture of a small Kirby is on the screen
    const bool still = now.kind == UI_LOBBY ? spray[s] : walker[s].wait > 0;
    return still ? WALK_SHOTS : step_of_walk(frame + 9u * (unsigned)s);
}
static Box kirby_cell(int s, int shot) { return cell(shot < WALK_SHOTS ? s * WALK_SHOTS + shot : SHOT_STAND + s); }

// The paints that move: only the picture that is shown now, half of the Kirbys in each frame. They move every other one.
static void move_paint(int s) {
    enum { MIDDLE = 16 + 20 }; // as draw_kirbys() places them
    const PaintSheen *sheen = paint_sheen(paint[s]);
    const bool turned = now.kind != UI_LOBBY && walker[s].dir < 0;
    const int shot = shot_of(s);
    uint16_t pal[16];
    uint8_t row[2 * CELL] = {0};
    const Box c = kirby_cell(s, shot);
    if (((int)frame & 1) != (s & 1) && laid[s] == shot + 1) return;
    laid[s] = (uint8_t)(shot + 1);
    if (sheen) {
        for (int i = 0; i < 2 * CELL; i++) row[i] = (uint8_t)paint_sheen_row(sheen, frame, i - MIDDLE, 0);
        lay_tiles_rows(SPR, c, kirby[shot], sheen->body, sheen->rows, row, turned);
    } else {
        paint_colours(paint[s], frame, false, pal);
        lay_tiles(SPR, c, kirby[shot], pal);
    }
    if (dirty_from[SPR] == dirty_to[SPR]) dirty_from[SPR] = (uint16_t)c.y, dirty_to[SPR] = (uint16_t)(c.y + c.h);
    if (c.y < dirty_from[SPR]) dirty_from[SPR] = (uint16_t)c.y;
    if (c.y + c.h > dirty_to[SPR]) dirty_to[SPR] = (uint16_t)(c.y + c.h);
}

void ui_kirbys(const uint8_t colour[MAP_PLAYERS], unsigned sprayed) {
    memcpy(wanted, colour, sizeof wanted);
    to_spray |= sprayed;
}

static void paint_kirbys(void) { // for each picture
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (to_spray >> s & 1) spray[s] = 1;
        else if (spray[s] && ++spray[s] > SPRAYED + 1) spray[s] = 0;
        const bool moves = paint[s] >= PAINT_RAINBOW && paint[s] < PAINT_END, over_game = now.kind == UI_PLAY || now.kind == UI_OVER;
        if (paint[s] == wanted[s] && !(laid[s] && (over_game || !moves))) continue;
        paint[s] = wanted[s];
        if (rom_art) draw_kirby(s), dirty_from[SPR] = 0, dirty_to[SPR] = 256;
    }
    to_spray = 0;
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

static bool chinese(const char *s) {
    for (; *s; s++) if ((unsigned char)*s >= 128) return true;
    return false;
}

static int text_y(int h, Font f, const char *s) {
    return f != FONT_COMPACT && chinese(s) ? (h - INK) / 2 : middle_of(h, f);
}

static void foot(const char *s) { // on every page, so that nothing jumps between them: a row of stars where there is nothing to say
    static const uint8_t star[9] = {0x10, 0x10, 0x38, 0xFE, 0x7C, 0x38, 0x7C, 0x6C, 0x44};
    enum { APART = 48, STAR_W = 7, STAR_H = 9 };
    const int w = font_width(FONT_FOOT, s), h = H - FOOT_Y;
    must_fit(w <= TOP_W - 2 * SPACE && font_has(FONT_FOOT, s), s);
    fill(TOP, (Box){0, FOOT_Y, TOP_W, h}, art.head_pal[1]);
    font_draw(TOP, FONT_FOOT, (TOP_W - w) / 2, FOOT_Y + text_y(h, FONT_FOOT, s), s, WHITE_, -1);
    for (int x = (TOP_W - STAR_W) / 2 % APART; !*s && x < TOP_W; x += APART)
        for (int i = 0; i < STAR_H * 8; i++)
            if (star[i / 8] >> (7 - i % 8) & 1) put(TOP, x + i % 8, FOOT_Y + (h - STAR_H) / 2 + i / 8, RGB5(6, 20, 31));
}

static void head(UiIcon icon, const char *s) {
    int w = HEAD_CAP + 6 + font_width(FONT_TITLE, s) + 8 + HEAD_END;
    must_fit(w <= TOP_W - SPACE && font_has(FONT_TITLE, s), s);
    art_chain(TOP, w - HEAD_END, TOP_W);
    stretch_bar(TOP, &art.head[icon], HEAD_CAP, HEAD_END, (Box){0, 0, w, art.head[icon].h}, art.head_pal);
    font_draw(TOP, FONT_TITLE, HEAD_CAP + 6, text_y(BAR_H, FONT_TITLE, s), s, WHITE_, -1);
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

// The width/draw APIs take byte lengths. Never clip in the middle of a glyph.
static size_t previous_char(const char *s, size_t n) {
    do n--; while (n && ((unsigned char)s[n] & 0xC0) == 0x80);
    return n;
}

static void value_text(int t, Box b, const char *s, uint16_t ink, bool right) {
    const Font f = value_font(s);
    size_t n = strlen(s);
    must_fit(font_width(f, s) <= b.w - 8 && font_has(f, s), s);
    while (n && font_width_n(f, s, n) > b.w - 8) n = previous_char(s, n);
    int y = chinese(s) ? (b.h - INK) / 2 : middle_of(b.h - 2, f);
    font_draw_n(t, f, right ? b.x + b.w - 5 - font_width_n(f, s, n) : b.x + 5, b.y + y, s, n, ink, -1);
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
        if (now.row[i].key && most < VALUE_W) most = VALUE_W;
    }
    return most;
}

typedef struct {
    Font font;
    int lines, pitch, h;
} Setting;

// Keep the original Latin metrics. Switch Chinese to the compact face only when the full-size text won't fit.
static Setting set_text(const char *s, int w, int pad, int most, int room) {
    bool full = chinese(s);
    Font f = FONT_TEXT;
    int lines = font_wrap(-1, f, 0, 0, w - 2 * pad, LINE, most + 1, true, s, 0);
    if (full && (lines > most || (lines - 1) * LINE + INK + 2 * pad > room)) {
        full = false;
        f = FONT_COMPACT;
        lines = font_wrap(-1, f, 0, 0, w - 2 * pad, LATIN_LINE, most + 1, true, s, 0);
    }
    must_fit(lines <= most && font_has(f, s), s);
    if (lines > most) lines = most;
    int pitch = full ? LINE : LATIN_LINE, ink = full ? INK : LATIN_INK;
    return (Setting){f, lines, pitch, (lines - 1) * pitch + ink + 2 * pad};
}

bool ui_fits(const char *s) {
    return font_width(FONT_TEXT, s) <= TEXT_W - 2 * PAD;
}

// A window as high as its text, in the middle of `in`.
static void text_box(int t, Box in, const char *s, int most, uint16_t field) {
    uint16_t pal[16];
    Setting set = set_text(s, in.w, PAD, most, in.h);
    Box b = {in.x, in.y + (in.h - set.h) / 2, in.w, set.h};
    memcpy(pal, art.box_pal, sizeof pal);
    pal[1] = field;
    stretch_box(t, &art.box, 10, 14, 6, b, pal);
    font_wrap(t, set.font, b.x + PAD, b.y + PAD, b.w - 2 * PAD, set.pitch, set.lines, true, s, WHITE_);
}

// Up to four lines in up to three parts, with a gap between two parts, in a window that always has this height:
// with the bar under it, it is as high as the stage.
enum { PART_GAP = 3, PARTS_H = STAGE_H - SPACE - BAR_H };
static void parts_box(Box b, const char *s) {
    char part[sizeof now.text];
    for (int draw = 0, y = 0; draw < 2; draw++) {
        int all = 0;
        for (const char *p = s; p; p = strchr(p, '\f') ? strchr(p, '\f') + 1 : NULL) {
            snprintf(part, sizeof part, "%.*s", (int)strcspn(p, "\f"), p);
            Setting set = set_text(part, b.w, PAD, 2, b.h);
            if (draw) font_wrap(TOP, set.font, b.x + PAD, y + all, b.w - 2 * PAD, set.pitch, set.lines, true, part, WHITE_);
            all += set.h - 2 * PAD + PART_GAP;
        }
        all -= PART_GAP;
        if (draw) break;
        must_fit(all <= b.h - 2 * PAD, s);
        stretch_box(TOP, &art.box, 10, 14, 6, b, art.box_pal);
        y = b.y + (b.h - all) / 2;
    }
}

static void window(int t, Box b) {
    static uint16_t pal[16];
    memcpy(pal, art.bar_pal[1], sizeof pal);
    if (!rom_art) pal[3] = RGB5(31, 24, 4), pal[1] = RGB5(0, 10, 23);
    b.w += rom_art; // the last column of the ROM's frame is empty
    stretch_box(t, &art.frame, 12, 30, 33, b, pal);
}

static int key_of(char key) {
    static const char all[KEYS + 1] = "ABXSEYLRZz^v<>"; // in the order of KEY_A...
    const char *at = strchr(all, key);
    return at && key ? (int)(at - all) : KEY_A;
}

static void draw_key(int t, int x, int y, char key, bool dim) {
    const Pic *p = &art.key[key_of(key)];
    blit(t, p, (Box){0, 0, p->w, p->h}, x, y, art.key_pal[dim]);
}

static void player_ping(int t, const UiPlayer *p, int x, int y, int w) {
    const Box ping = {x + w - 68, y + 3, 56, 18};
    char s[24];
    inset(t, ping, art.bar_pal[p->present]);
    if (!p->present) { // dropped out: the name stays, in grey, and the CPU plays
        if (p->cpu && p->tag[0]) value_text(t, ping, "电脑", PALE, true);
        return;
    }
    if (p->ping_ms >= 1000) snprintf(s, sizeof s, "%d.%d s", p->ping_ms / 1000, p->ping_ms % 1000 / 100); // the field holds no fourth digit
    else if (p->ping_ms >= 0) snprintf(s, sizeof s, "%d ms", p->ping_ms);
    else snprintf(s, sizeof s, "-");
    value_text(t, ping, s, WHITE_, true);
}

static void player_bar(int t, int i, const UiPlayer *p, int x, int y, int w) {
    const uint16_t *pal = art.bar_pal[p->present];
    stretch_bar(t, &art.bar, BAR_CAP, BAR_END, (Box){x, y, w, BAR_H}, pal);
    if (art.number[i].w) {
        uint16_t own[16];
        memcpy(own, pal, sizeof own);
        if (!p->present) own[1] = bar_ink(false), own[7] = PALE;
        blit(t, &art.number[i], (Box){0, 0, art.number[i].w, art.number[i].h}, x + 22, y + 5, own);
    } else {
        char s[3] = {'P', (char)('1' + i), 0};
        font_draw(t, FONT_ENTRY, x + 34, y + middle_of(BAR_H, FONT_ENTRY), s, bar_ink(p->present), p->present ? pal[7] : PALE);
    }
    Box name = {x + 62, y + 3, w - 62 - 74, 18};
    inset(t, name, pal);
    player_ping(t, p, x, y, w);
    const char *shown = p->present || p->tag[0] ? p->tag : p->cpu ? "电脑" : "等待中...";
    value_text(t, name, shown, !p->present ? PALE : p->local ? SUN : WHITE_, false);
    int right = name.x + name.w - 5; // as far from the edge as all values
    const int end = name.x + 5 + font_width(FONT_TEXT, shown);
    if (p->present && p->starts) {
        const char *host = end + 4 + font_width(FONT_TEXT, "房主") <= right ? "房主" : "主";
        right -= font_width(FONT_TEXT, host);
        font_draw(t, FONT_TEXT, right, name.y + (name.h - INK) / 2, host, WHITE_, -1);
        right -= 8;
    }
    // Your own name is yellow; the word is there too if the name leaves room for it.
    if (p->present && p->local && end + 8 + font_width(FONT_TEXT, "你") <= right)
        font_draw(t, FONT_TEXT, right - font_width(FONT_TEXT, "你"), name.y + (name.h - INK) / 2, "你", SUN, -1);
}

// --- Rows and buttons on the bottom screen --------------------------------------------

// Short menus have large choices. Six list rows still leave room for the cursor and the bottom buttons.
static bool large_rows(void) { return now.kind == UI_TITLE || (now.kind == UI_ROWS && !now.total && now.rows >= 2 && now.rows <= 3); }
static int row_height(void) { return large_rows() ? 36 : 27; }
static int row_gap(void) { return large_rows() ? 9 : 3; }
static int row_pitch(void) { return row_height() + row_gap(); }

static int row_y(int i) { // the bar
    const int low = now.button[2].label[0] ? BUTTON_Y - GAP - BUTTON_H : BUTTON_Y;
    return (low - (now.rows * row_pitch() - row_gap()) + 1) / 2 + i * row_pitch();
}
static Box row_box(int i) { return (Box){SPACE, row_y(i) - row_gap() / 2, BLOCK_W, row_pitch()}; } // what a finger hits

static Box button_box(int i) {
    if (i == 2) return (Box){SPACE, BUTTON_Y - GAP - BUTTON_H, BLOCK_W, BUTTON_H};
    bool only = !now.button[0].label[0] || !now.button[1].label[0];
    return (Box){only ? (LOW_W - BUTTON_W) / 2 : SPACE + i * (BUTTON_W + GAP), BUTTON_Y, BUTTON_W, BUTTON_H};
}

// Centre the visible ink, not the empty outer columns in a fixed-width Chinese cell.
// With a key on the left, the edge of the key is already the edge of the group.
static int centred_width(Font f, const char *s, bool key) {
    int w = font_width(f, s);
    size_t n = strlen(s);
    if (n < 3) return w;
    const uint16_t *left = key ? NULL : zh_for_size(s, n, INK), *right = zh_for_size(s + n - 3, 3, INK);
    for (int i = 0; left && i < INK && !left[i]; i++) w++;
    for (int i = INK - 1; right && i >= 0 && !right[i]; i--) w--;
    return w;
}

static void button_at(const UiButton *b, int i, Box at) {
    if (!b->label[0]) return;
    int key = b->key ? art.key[key_of(b->key)].w + GAP : 0, w = key + centred_width(FONT_BUTTON, b->label, key != 0);
    must_fit(key + font_width(FONT_BUTTON, b->label) <= at.w - 2 * PAD && font_has(FONT_BUTTON, b->label), b->label);
    uint16_t pal[16];
    memcpy(pal, art.box_pal, sizeof pal);
    if (b->dim) pal[1] = RGB5(11, 11, 12), pal[2] = RGB5(20, 20, 20);
    if (held == UI_BUTTON + i && !b->dim) pal[1] = RGB5(31, 22, 0), pal[2] = WHITE_;
    stretch_box(LOW, &art.box, 10, 14, 6, at, pal);
    if (key) key += (at.w - w) & 1, w += (at.w - w) & 1; // so that both together stand exactly in the middle
    int x = at.x + (at.w - w) / 2;
    if (key) draw_key(LOW, x, at.y + (at.h - art.key[key_of(b->key)].h) / 2, b->key, b->dim);
    font_draw(LOW, FONT_BUTTON, x + key, at.y + text_y(at.h, FONT_BUTTON, b->label), b->label, b->dim ? RGB5(22, 22, 22) : WHITE_, -1);
}
static void button(int i) { button_at(&now.button[i], i, button_box(i)); }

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
    stretch_bar(TOP, &art.bar, BAR_CAP, BAR_END, (Box){x, y, 184, BAR_H}, pal);
    blit(TOP, &art.progress, (Box){0, 0, W, 18}, x + 40, y + 3, pal);
    int full = percent / 10;
    if (full) blit(TOP, &art.filled[full - 1], (Box){0, 0, art.filled[full - 1].w, 18}, x + 40, y + 3, art.progress_pal);
    inset(TOP, (Box){x + 126, y + 3, 46, 18}, pal);
    value_text(TOP, (Box){x + 126, y + 3, 46, 18}, s, WHITE_, true);
}

static void draw_screen(void);

static const Box lobby_window = {SPACE, STAGE_Y + PEOPLE_H + GAP, WIDE_W, FOOT_Y - GAP - (STAGE_Y + PEOPLE_H + GAP)};

static Box alert_box(void) { // where the Kirbys walk
    if (now.kind == UI_LOBBY) return lobby_window;
    enum { LOGO_END = 137 };
    int h = set_text(now.alert, TEXT_W, PAD, 4, now.kind == UI_TITLE ? FOOT_Y - LOGO_END : STAGE_H).h;
    if (now.kind == UI_TITLE) return (Box){(TOP_W - TEXT_W) / 2, LOGO_END + (FOOT_Y - LOGO_END - h) / 2, TEXT_W, h};
    return (Box){(TOP_W - TEXT_W) / 2, FOOT_Y - SPACE - h, TEXT_W, h};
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
        art_logo(now.alert[0] != 0);
        must_fit(font_has(FONT_TEXT, now.title), now.title);
        font_draw(TOP, FONT_TEXT, TOP_W - SPACE - font_width(FONT_TEXT, now.title), SPACE, now.title, WHITE_, art.box_pal[6]);
        return;
    }
    head(now.icon, now.title);
    if (now.kind == UI_LOBBY) {
        for (int i = 0; i < MAP_PLAYERS; i++) player_bar(TOP, i, &now.player[i], SPACE + KIRBY_IN, STAGE_Y + i * PITCH, WIDE_W - KIRBY_IN);
        if (now.progress >= 0) progress_bar(lobby_window.y + (lobby_window.h - BAR_H) / 2, now.progress);
        return;
    }
    Box stage = {(TOP_W - BLOCK_W) / 2, STAGE_Y, BLOCK_W, STAGE_H};
    if (now.alert[0]) stage.h = alert_box().y - SPACE - STAGE_Y;
    if (now.kind == UI_NUMBER) {
        enum { SCALE = 5, NUMBER_H = 2 * FRAME_PAD + INK + SPACE + SCALE * LATIN_INK };
        char s[12];
        snprintf(s, sizeof s, "%03d %03d", now.number / 1000 % 1000, now.number % 1000);
        stage.y += (stage.h - NUMBER_H) / 2, stage.h = NUMBER_H;
        window(TOP, stage);
        font_wrap(TOP, FONT_TEXT, stage.x + FRAME_PAD, stage.y + FRAME_PAD, BLOCK_W - 2 * FRAME_PAD, LINE, 1, true, now.text, WHITE_);
        font_big(TOP, (TOP_W - font_big_width(SCALE, s)) / 2, stage.y + FRAME_PAD + INK + SPACE, SCALE, s, SUN, art.bar_pal[1][5]);
        return;
    }
    if (now.kind == UI_ASK) {
        Setting t = set_text(now.text, BLOCK_W, FRAME_PAD, 5, stage.h);
        stage.y += (stage.h - t.h) / 2, stage.h = t.h;
        window(TOP, stage);
        font_wrap(TOP, t.font, stage.x + FRAME_PAD, stage.y + FRAME_PAD, BLOCK_W - 2 * FRAME_PAD, t.pitch, t.lines, true, now.text, WHITE_);
        return;
    }
    stage.x = (TOP_W - TEXT_W) / 2, stage.w = TEXT_W;
    if (strchr(now.text, '\f')) {
        int gap = stage.h < STAGE_H ? GAP : SPACE;
        int y = stage.y + (stage.h - PARTS_H - gap - BAR_H) / 2;
        parts_box((Box){stage.x, y, stage.w, PARTS_H}, now.text);
        if (now.progress >= 0) progress_bar(y + PARTS_H + gap, now.progress);
        return;
    }
    int bar = now.progress >= 0 ? SPACE + BAR_H : 0, h = now.text[0] ? set_text(now.text, stage.w, PAD, 7, stage.h - bar).h : 0, y = stage.y + (stage.h - h - bar) / 2;
    if (h) text_box(TOP, (Box){stage.x, y, stage.w, h}, now.text, 7, art.box_pal[1]);
    if (bar) progress_bar(y + h + SPACE, now.progress);
}

static void draw_row(int i) {
    const char *label = now.row[i].label, *value = now.row[i].value;
    int x = SPACE + STAR_IN, y = row_y(i), w = BLOCK_W - STAR_IN;
    const bool dim = now.row[i].dim, gold = !dim && (held >= UI_ROW && held < UI_BUTTON ? held == i : i == now.cursor);
    const uint16_t *pal = art.bar_pal[gold], grey = RGB5(20, 20, 21);
    const int field = field_width(), h = row_height();
    stretch_bar(LOW, &art.bar, BAR_CAP, BAR_END, (Box){x, y, w, h}, pal);
    Box b = {x + w - VALUE_END - field, y + 3, field, h - 6};
    if (now.row[i].name) {
        const Box name = {x + LABEL_X, b.y, b.x - GAP - x - LABEL_X, b.h};
        inset(LOW, name, pal);
        char cut[sizeof now.row[i].label + 3];
        size_t n = strlen(label);
        snprintf(cut, sizeof cut, "%.*s", (int)sizeof now.row[i].label - 1, label);
        while (n && font_width(FONT_TEXT, cut) > name.w - 8) {
            n = previous_char(cut, n);
            strcpy(cut + n, "...");
        }
        value_text(LOW, name, cut, dim ? grey : gold ? WHITE_ : PALE, false);
    } else {
        must_fit(font_width(FONT_ENTRY, label) <= w - LABEL_X - VALUE_END - (*value || now.row[i].key ? VALUE_GAP + field : 0) && font_has(FONT_ENTRY, label), label);
        const int tx = large_rows() && !field ? x + (w - centred_width(FONT_ENTRY, label, false)) / 2 : x + LABEL_X;
        font_draw(LOW, FONT_ENTRY, tx, y + text_y(h, FONT_ENTRY, label), label, dim ? grey : bar_ink(gold), WHITE_);
    }
    if (now.row[i].key == '?') {
        inset(LOW, b, pal);
        font_draw(LOW, FONT_TEXT, b.x + (b.w - font_width(FONT_TEXT, "...")) / 2, b.y + middle_of(b.h - 2, FONT_TEXT), "...", WHITE_, -1);
    } else if (now.row[i].key) { // the signs stand below each other
        const Pic *p = &art.key[key_of(now.row[i].key)];
        draw_key(LOW, b.x + (b.w - p->w) / 2, y + (h - p->h) / 2, now.row[i].key, dim);
    }
    if (!*value) return;
    inset(LOW, b, pal);
    value_text(LOW, b, value, dim ? grey : gold ? WHITE_ : PALE, true);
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
    const int y = anyone(&now) ? SPACE + PEOPLE_H : 0;
    return (Box){SPACE, y, BLOCK_W, BUTTON_Y - y};
}
static void draw_middle(void) {
    const char *s = now.alert[0] ? now.alert : now.below;
    if (*s) text_box(LOW, middle(), s, anyone(&now) ? 2 : 3, now.alert[0] ? ALARM : art.box_pal[1]);
}

// --- A question over everything, a notice over the map ----------------------------------------
// For UI_OVER the texture holds the question at the top and the notice further down, see-through around them, and
// ui_list() puts them in place. In the menus the question is part of the page.

enum {
    ASK_BUTTON_W = 100, ASK_PAD = 16, ASK_GAP = 4, ASK_H = 2 * ASK_PAD + 2 * INK + 3 * ASK_GAP + BUTTON_H, ASK_Y = (H - ASK_H) / 2,
    ROWS_OFF = 3, // so much lower, so that its frame does not end where a row of the list does
    NOTICE_AT = 136, WHO_H = 18, WHO_W = 24, NOTICE_PAD = 8, // WHO: the line of a player, and the small Kirby in it
};
enum { MAP_TOP = 24, MAP_END = 200 }; // the map between its bars
static int ask_y(void) { return now.kind == UI_OVER ? ASK_Y : ASK_Y + ROWS_OFF; }
static bool over_new[2]; // the question, the notice: the texture does not have it yet

static Box ask_button(int i, int y) { return (Box){LOW_W / 2 + (i ? STAR_IN : -STAR_IN - ASK_BUTTON_W), y + ASK_H - ASK_PAD - BUTTON_H, ASK_BUTTON_W, BUTTON_H}; }

static void draw_question(int y) {
    const UiQuestion *q = &now.question;
    window(LOW, (Box){SPACE, y, BLOCK_W, ASK_H});
    must_fit(font_width(FONT_TEXT, q->text) <= BLOCK_W - 2 * FRAME_PAD && font_has(FONT_TEXT, q->text), q->text);
    must_fit(font_width(FONT_TEXT, q->line) <= BLOCK_W - 2 * FRAME_PAD && font_has(FONT_TEXT, q->line), q->line);
    font_draw(LOW, FONT_TEXT, (LOW_W - font_width(FONT_TEXT, q->text)) / 2, y + ASK_PAD, q->text, WHITE_, -1);
    font_draw(LOW, FONT_TEXT, (LOW_W - font_width(FONT_TEXT, q->line)) / 2, y + ASK_PAD + INK + ASK_GAP, q->line, SUN, -1);
    for (int i = 0; i < UI_PAIR; i++) button_at(&q->answer[i], i, ask_button(i, y));
}

static void shade(int t) { // half as bright, so that the question stands out
    for (uint16_t *p = tex[t]; p < tex[t] + 512 * H; p++) *p = (uint16_t)((*p >> 1 & 0x7BDE) | 1);
}

static int with_news(const UiView *v) {
    int n = 0;
    for (int i = 0; i < MAP_PLAYERS; i++) n += v->news[i][0] != 0;
    return n;
}

static Box notice_box(void) { // in the texture; h = 0: none
    const char *s = now.alert[0] ? now.alert : now.below;
    int who = now.alert[0] ? 0 : with_news(&now), h = 0;
    if (who) h = NOTICE_PAD + who * WHO_H + (now.below[0] ? 2 + INK : 0) + NOTICE_PAD;
    else if (*s) h = set_text(s, BLOCK_W, PAD, 3, H - 2 * GAP - ASK_Y - ASK_H).h;
    return (Box){SPACE, NOTICE_AT, BLOCK_W, h};
}

static int who_gap(void) { return now.before[0] ? 1 : 5; } // between the name and the news
static int before_w(void) { return now.before[0] ? font_width(FONT_TEXT, now.before) + 5 : 0; }
static int who_x(int i) { return (LOW_W - WHO_W - before_w() - font_width(FONT_TEXT, now.player[i].tag) - who_gap() - font_width(FONT_TEXT, now.news[i])) / 2; }

static void draw_notice(void) {
    const Box b = notice_box();
    if (now.alert[0] || !with_news(&now)) {
        if (b.h) text_box(LOW, b, now.alert[0] ? now.alert : now.below, 3, now.alert[0] ? ALARM : art.box_pal[1]);
        return;
    }
    stretch_box(LOW, &art.box, 10, 14, 6, b, art.box_pal);
    int y = b.y + NOTICE_PAD;
    for (int i = 0; i < MAP_PLAYERS; i++) {
        if (!now.news[i][0]) continue;
        const uint8_t *c = name_colour(i, now.player[i].colour);
        const int x = who_x(i) + WHO_W + before_w(), w = font_width(FONT_TEXT, now.player[i].tag);
        if (now.before[0]) font_draw(LOW, FONT_TEXT, who_x(i) + WHO_W, y + text_y(WHO_H, FONT_TEXT, now.before), now.before, WHITE_, -1);
        must_fit(who_x(i) >= b.x + PAD && font_has(FONT_TEXT, now.player[i].tag), now.player[i].tag);
        font_draw_name(LOW, FONT_TEXT, x, y + 2, now.player[i].tag, c, 0);
        font_draw(LOW, FONT_TEXT, x + w + who_gap(), y + text_y(WHO_H, FONT_TEXT, now.news[i]), now.news[i], WHITE_, -1);
        y += WHO_H;
    }
    font_draw(LOW, FONT_TEXT, (LOW_W - font_width(FONT_TEXT, now.below)) / 2, y + 1, now.below, WHITE_, -1);
}

static void scroll_mark(void) { // which part of a long list is to be seen
    enum { MARK_X = LOW_W - SPACE + 4, MARK_W = 4 };
    const int y = row_y(0), h = row_y(now.rows - 1) + row_height() - y, part = h * now.rows / now.total, mark = part < 16 ? 16 : part;
    fill(LOW, (Box){MARK_X, y, MARK_W, h}, art.box_pal[1]);
    fill(LOW, (Box){MARK_X, y + (h - mark) * now.first / (now.total - now.rows), MARK_W, mark}, SUN);
}

static void draw_low(void) {
    if (now.kind == UI_BLACK) {
        fill(LOW, (Box){0, 0, LOW_W, H}, 0);
        dirty_from[LOW] = 0, dirty_to[LOW] = 256;
        return;
    }
    restore(LOW);
    for (int i = 0; i < now.rows; i++) draw_row(i);
    if (now.total > now.rows) scroll_mark();
    for (int i = 0; i < UI_BUTTONS; i++) button(i);
    if (now.ask) shade(LOW), draw_question(ask_y());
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
    if (choice == UI_NOTHING || choice == UI_BESIDE) return;
    if (now.ask) {
        button_at(&now.question.answer[choice - UI_BUTTON], choice - UI_BUTTON, ask_button(choice - UI_BUTTON, ask_y()));
        dirty_from[LOW] = 0, dirty_to[LOW] = H;
        return;
    }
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
    if (choice >= UI_BUTTON && choice < UI_BUTTON + UI_BUTTONS) mark(now.kind == UI_OVER ? ask_button(choice - UI_BUTTON, 0) : button_box(choice - UI_BUTTON));
}

static void change_over(const UiView *v, bool all) {
    const UiView old = now;
    now = *v;
    if (all || strcmp(v->question.text, old.question.text) || strcmp(v->question.line, old.question.line) || memcmp(v->question.answer, old.question.answer, sizeof old.question.answer)) {
        over_new[0] = true;
        mark((Box){SPACE, 0, BLOCK_W, ASK_H});
    }
    if (all || strcmp(v->alert, old.alert) || strcmp(v->below, old.below) || memcmp(v->news, old.news, sizeof old.news) || strcmp(v->before, old.before)) {
        over_new[1] = true;
        mark((Box){SPACE, NOTICE_AT, BLOCK_W, H - NOTICE_AT});
    }
    if (v->ask && !old.ask) held = UI_NOTHING, was_down = true; // this touch was for the map
}

// From one UI_PLAY to the next: only what differs.
static void change_play(const UiView *v) {
    const UiView old = now;
    bool people = anyone(v);
    if (people != anyone(&now)) fresh = true, mark((Box){0, 0, LOW_W, H});
    fresh |= v->icon != now.icon;
    for (int i = 0; i < UI_PAIR; i++)
        if (memcmp(v->button, old.button, sizeof old.button)) mark(button_box(i)); // they may move
    now = *v;
    for (int i = 0; i < MAP_PLAYERS && people; i++)
        if (memcmp(&v->player[i], &old.player[i], sizeof(UiPlayer))) mark(play_box(i));
    if (strcmp(v->alert, old.alert) || strcmp(v->below, old.below)) mark(middle());
    for (int i = 0; i < UI_PAIR; i++) {
        if (!memcmp(&v->button[i], &old.button[i], sizeof(UiButton))) continue;
        if (held == UI_BUTTON + i) held = UI_NOTHING; // it is another button now
        mark(button_box(i));
    }
}

static size_t cell_texel(int c) { return (size_t)(c / CELLS_X * 512 * CELL_Y + c % CELLS_X * CELL_X * CELL_Y); }
enum { CELL_BYTES = 2 * CELL_X * CELL_Y }; // in one piece, as tiles are 8 rows high

static void draw_cell(int c) {
    if (now.kind == UI_OVER) memset(tex[TOP] + cell_texel(c), 0, CELL_BYTES);
    else memcpy(tex[TOP] + cell_texel(c), spare + 512 * 256 + cell_texel(c), CELL_BYTES);
    draw_only(LOW, tex[TOP], (Box){c % CELLS_X * CELL_X, c / CELLS_X * CELL_Y, CELL_X, CELL_Y});
    if (now.kind == UI_OVER) {
        if (now.question.text[0] && c / CELLS_X * CELL_Y < NOTICE_AT) draw_question(0);
        else if (c / CELLS_X * CELL_Y >= NOTICE_AT && notice_box().h) draw_notice();
    } else {
        for (int i = 0; i < MAP_PLAYERS && anyone(&now); i++)
            if (draw_cut(play_box(i)).w) draw_player(i);
        if (draw_cut(middle()).w) draw_middle();
        for (int i = 0; i < UI_PAIR; i++)
            if (draw_cut(button_box(i)).w) button(i);
    }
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
    changed = 0, fresh = over_new[0] = over_new[1] = false;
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
        memset(paint, 0xFF, sizeof paint), memset(wanted, 0xFF, sizeof wanted);
        for (int i = 0; i < MAP_PLAYERS; i++) walker[i].x = 70 + i * 80, walker[i].dir = i % 2 ? 1 : -1, walker[i].wait = 40 * i;
    }
}

bool ui_art(const MapMemory *mem) {
    if (mem && !art_from_rom(mem)) return false;
    rom_art = mem != NULL;
    if (mem) art_rom(), font_rom();
    else art_simple(), font_simple();
    scene(false, 0, H), scene(true, 0, H);
    if (mem) draw_kirbys();
    draw_cursor();
    dirty_from[SPR] = 0, dirty_to[SPR] = 256;
    redo = true;
    return true;
}

bool ui_art_ready(void) { return rom_art; }

static bool in_box(Box b, const MapInput *t) { return t->x >= b.x && t->x < b.x + b.w && t->y >= b.y && t->y < b.y + b.h; }

static int under(const MapInput *t) {
    if (now.kind == UI_BLACK) return UI_NOTHING;
    if (now.kind == UI_OVER && (!now.ask || over_new[0])) return UI_NOTHING;
    if (now.ask) {
        for (int i = 0; i < UI_PAIR; i++)
            if (now.question.answer[i].label[0] && in_box(ask_button(i, ask_y()), t)) return UI_BUTTON + i;
        return in_box((Box){SPACE, ask_y(), BLOCK_W, ASK_H}, t) ? UI_NOTHING : UI_BESIDE;
    }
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
    if (!drawn || v->kind != now.kind || (!now.rows && !now.ask)) {
        star_step = 0;
        return;
    }
    star_step = star_step < STAR_STEPS - 1 ? star_step + 1 : 0;
    if (v->cursor != now.cursor && star_step < STAR_STEPS - 1) star_step++;
}

// A finger that goes up or down over the rows of a long list takes them along, and then means none of them.
static void drag(const MapInput *t) {
    if (now.kind != UI_ROWS || now.total <= now.rows || now.ask || !t->down) {
        drag_from = -1, dragging = false;
        return;
    }
    if (!was_down) drag_from = t->y < BUTTON_Y ? t->y : -1;
    if (drag_from < 0) return;
    const int by = t->y - drag_from, pitch = row_pitch();
    dragging |= by > pitch / 3 || by < -pitch / 3;
    if (dragging) held = UI_NOTHING;
    if (by >= pitch || by <= -pitch) dragged -= by / pitch, drag_from += by / pitch * pitch;
}

int ui_dragged(void) {
    const int n = dragged;
    dragged = 0;
    return n;
}

// In the lobby some ping changes several times a second. The whole page would take two pictures' time on an older 3DS.
static bool only_pings(const UiView *v) {
    static UiView same;
    if (!drawn || redo || now.kind != UI_LOBBY || v->kind != UI_LOBBY || now.ask) return false;
    same = now;
    for (int i = 0; i < MAP_PLAYERS; i++) same.player[i].ping_ms = v->player[i].ping_ms, same.player[i].colour = v->player[i].colour;
    if (memcmp(&same, v, sizeof same)) return false;
    for (int i = 0; i < MAP_PLAYERS; i++) {
        const int y = STAGE_Y + i * PITCH;
        if (now.player[i].ping_ms == v->player[i].ping_ms) continue;
        player_ping(TOP, &v->player[i], SPACE + KIRBY_IN, y, WIDE_W - KIRBY_IN);
        if (dirty_from[TOP] == dirty_to[TOP]) dirty_from[TOP] = (uint16_t)y, dirty_to[TOP] = (uint16_t)(y + BAR_H);
        if (y < dirty_from[TOP]) dirty_from[TOP] = (uint16_t)y;
        if (y + BAR_H > dirty_to[TOP]) dirty_to[TOP] = (uint16_t)(y + BAR_H);
    }
    now = same;
    return true;
}

int ui_update(const UiView *v, const MapInput *touch) {
    int was = held, tapped = UI_NOTHING;
    frame++;
    paint_kirbys();
    walk();
    turn_star(v);
    if (!drawn || memcmp(v, &now, sizeof now) != 0) {
        if (drawn && !redo && v->kind == UI_PLAY && now.kind == UI_PLAY) {
            change_play(v);
        } else if (only_pings(v)) {
        } else if (v->kind == UI_OVER) {
            const bool all = !drawn || redo || now.kind != UI_OVER;
            if (all) undrawn = changed = 0;
            change_over(v, all);
            redo = false, drawn = true;
        } else {
            // A finger that is still down was not meant for the new screen.
            if (!drawn || v->kind != now.kind || v->rows != now.rows || memcmp(v->button, now.button, sizeof now.button)) held = UI_NOTHING, was_down = true;
            now = *v;
            redo = true;
        }
    }
    if (now.kind == UI_OVER) {
        if (was != held) mark_choice(was);
        was = held;
    } else if (now.kind == UI_PLAY) {
        if (redo) fresh = true;
        if (redo) redo = false, drawn = true, mark((Box){0, 0, LOW_W, H});
        if (fresh) held = UI_NOTHING, was_down = true;
        if (was != held) mark_choice(was);
        was = held;
    }
    if (touch->down && !was_down) held = under(touch);
    else if (touch->down && held != UI_NOTHING && under(touch) != held) held = UI_NOTHING;
    drag(touch);
    if (!touch->down && held != UI_NOTHING) tapped = held, held = UI_NOTHING;
    was_down = touch->down;
    if (now.kind == UI_PLAY || now.kind == UI_OVER) {
        if (held != was) mark_choice(was), mark_choice(held);
        if (!changed && !redo) fresh = false;
    } else if (redo) {
        draw_top(), draw_low();
        redo = fresh = false, drawn = true, undrawn = changed = 0;
    } else if (held != was) {
        redraw(was), redraw(held);
    }
    for (int s = 0; rom_art && now.kind != UI_BLACK && now.kind != UI_PLAY && now.kind != UI_OVER && s < MAP_PLAYERS; s++)
        if (paint[s] >= PAINT_RAINBOW && paint[s] < PAINT_END && (now.kind != UI_LOBBY || now.player[s].present)) move_paint(s);
    return tapped;
}

static void add(UiList *l, int t, Box b, int x, int y, bool flip) {
    if (l->count < UI_QUADS)
        l->quads[l->count++] = (UiQuad){.x = (int16_t)x, .y = (int16_t)y, .w = (uint16_t)b.w, .h = (uint16_t)b.h, .u = (uint16_t)b.x,
                                       .v = (uint16_t)b.y, .tex = (uint8_t)t, .flip = flip ? MAP_FLIP_X : 0};
}

static int star_shot(void) {
    static const uint8_t shown[STAR_STEPS] = {0, 0, 1, 2, 2, 1, 3, 3, 1, 4, 4, 1, 1}; // the game's own timing
    return shown[star_step];
}
static bool star_shown(void) { return !now.ask && now.rows && now.cursor >= 0 && now.cursor < now.rows && held == UI_NOTHING; }

static void list_star(UiList *l) { // at an answer
    if (now.question.cursor < 0 || held != UI_NOTHING) return;
    const Box b = ask_button(now.question.cursor, ask_y());
    add(l, SPR, cell(SHOT_STAR + star_shot()), b.x - STAR_IN, b.y - STAR_UP + (BUTTON_H - BAR_H) / 2, false);
}

static void list_over(UiList *l) {
    const Box n = notice_box();
    const bool ask = now.ask && !over_new[0];
    const int room = H - GAP - (ask ? ASK_Y + ASK_H + GAP : MAP_TOP); // under the question, else at the foot of the map
    if (ask) add(l, LOW, (Box){SPACE, 0, BLOCK_W, ASK_H}, SPACE, ASK_Y, false), list_star(l);
    if (!n.h || over_new[1] || n.h > room) return;
    int y = (ask ? H - GAP : MAP_END - GAP) - n.h;
    add(l, LOW, n, n.x, y, false);
    y += NOTICE_PAD - 10; // each in the middle of its line
    for (int i = 0; i < MAP_PLAYERS && !now.alert[0]; i++) {
        if (!now.news[i][0]) continue;
        if (rom_art) add(l, SPR, cell(SHOT_STAND + i), who_x(i) - 8, y, false);
        y += WHO_H;
    }
}

// The cloud goes down over the Kirby and to and fro, as in the original's collection room (sub_081459FC, sub_081441A8).
static void list_spray(UiList *l, int s) {
    static const int8_t swing[15] = {-3, -6, -8, -8, -7, -5, -1, 2, 6, 8, 9, 9, 7, 4, 0};
    static const uint8_t shown[9] = {0, 0, 1, 1, 2, 2, 3, 3, 3};
    const int t = spray[s] - 1; // from 1 on
    if (t < 1 || !now.player[s].present) return;
    add(l, SPR, cloud_box(s, shown[(t - 1) % 9]), KIRBY_X + 16 - 8 + swing[(t - 1) % 15], STAGE_Y - 8 + s * PITCH + 20 - 8 - 9 + 18 * t / SPRAYED, false);
}

UiList ui_list(bool bottom) {
    UiList l = {.count = 0};
    if (!drawn || ((now.kind == UI_PLAY || now.kind == UI_OVER) && !bottom)) return l; // the game is there
    if (now.kind == UI_OVER) {
        list_over(&l);
        return l;
    }
    add(&l, bottom ? LOW : TOP, (Box){0, 0, bottom ? LOW_W : TOP_W, H}, 0, 0, false);
    if (now.kind == UI_BLACK) return l;
    if (bottom) {
        if (now.ask) list_star(&l);
        if (star_shown()) {
            const int y = row_y(now.cursor) - STAR_UP + (row_height() - BAR_H) / 2;
            add(&l, SPR, cell(SHOT_STAR + star_shot()), SPACE, y < 0 ? 0 : y, false);
        }
        return l;
    }
    if (!rom_art || (now.alert[0] && now.kind != UI_LOBBY)) return l;
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (now.kind == UI_LOBBY) {
            if (now.player[s].present) add(&l, SPR, kirby_cell(s, shot_of(s)), KIRBY_X, STAGE_Y - 8 + s * PITCH, false);
            continue;
        }
        add(&l, SPR, kirby_cell(s, shot_of(s)), walker[s].x - 16, FEET - 28 + s % 2 * 4, walker[s].dir < 0);
    }
    for (int s = 0; now.kind == UI_LOBBY && s < MAP_PLAYERS; s++) list_spray(&l, s);
    return l;
}

void ui_dirty(uint16_t from[UI_TEX_COUNT], uint16_t to[UI_TEX_COUNT]) {
    memcpy(from, dirty_from, sizeof dirty_from);
    memcpy(to, dirty_to, sizeof dirty_to);
    memset(dirty_from, 0, sizeof dirty_from);
    memset(dirty_to, 0, sizeof dirty_to);
}

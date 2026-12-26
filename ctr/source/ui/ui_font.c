// Two typefaces: the one of the game's help pages for running text, and the wide capitals of its
// menu bars. Both are read from the player's ROM; the tables only say where a letter stands.
// Letters that the game does not have, and all of them without a ROM, are drawn here.
#include "ui_int.h"
#include <string.h>

// Columns from left to right, bit 0 = top row. Capitals fill rows 0-11, rows 12-15 are below the line.
static const uint16_t own[128][10] = {
    ['!'] = {0xcff, 0xcff}, ['"'] = {0xf, 0x7, 0x0, 0x7, 0xf},
    ['%'] = {0x806, 0xe0f, 0x78f, 0x1c6, 0x60, 0x638, 0xf1e, 0xf07, 0x601},
    ['&'] = {0x3c0, 0x7ee, 0xe7f, 0xc33, 0xc7f, 0x7ce, 0x380, 0x7e0, 0xe60}, ['\''] = {0xb, 0x7},
    ['('] = {0x1f8, 0x7fe, 0xe07, 0x801}, [')'] = {0x801, 0xe07, 0x7fe, 0x1f8},
    ['*'] = {0x2a, 0x3e, 0x1c, 0x1c, 0x3e, 0x2a}, ['+'] = {0xc0, 0xc0, 0x3f0, 0x3f0, 0xc0, 0xc0},
    [','] = {0x2c00, 0x1c00}, ['-'] = {0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0}, ['.'] = {0xc00, 0xc00},
    ['/'] = {0xe00, 0xf80, 0x1e0, 0x78, 0x1f, 0x7}, ['0'] = {0x3fc, 0x7fe, 0xe07, 0xc03, 0xe07, 0x7fe, 0x3fc},
    ['1'] = {0x4, 0x6, 0xfff, 0xfff}, ['2'] = {0xe06, 0xf07, 0xf83, 0xdc3, 0xce3, 0xc7f, 0xc3e},
    ['3'] = {0x606, 0xe07, 0xc63, 0xc63, 0xc63, 0xfff, 0x79e},
    ['4'] = {0x380, 0x3e0, 0x378, 0x31e, 0x307, 0xfff, 0xfff, 0x300},
    ['5'] = {0x67f, 0xe7f, 0xc33, 0xc33, 0xc33, 0xff3, 0x7e3},
    ['6'] = {0x7fc, 0xffe, 0xc67, 0xc63, 0xc63, 0xfe3, 0x7c0}, ['7'] = {0x3, 0x3, 0xe03, 0xfc3, 0x3fb, 0x7f, 0xf},
    ['8'] = {0x79e, 0xfff, 0xc63, 0xc63, 0xc63, 0xfff, 0x79e},
    ['9'] = {0x3e, 0xc7f, 0xc63, 0xc63, 0xe63, 0x7ff, 0x3fe}, [':'] = {0xc30, 0xc30},
    ['='] = {0x330, 0x330, 0x330, 0x330, 0x330, 0x330}, ['?'] = {0x6, 0x7, 0xdc3, 0xde3, 0x73, 0x3f, 0x1e},
    ['A'] = {0xffc, 0xffe, 0xc7, 0xc3, 0xc7, 0xffe, 0xffc}, ['B'] = {0xfff, 0xfff, 0xc63, 0xc63, 0xc63, 0xfff, 0x79e},
    ['C'] = {0x7fe, 0xfff, 0xc03, 0xc03, 0xc03, 0xe07, 0x606},
    ['D'] = {0xfff, 0xfff, 0xc03, 0xc03, 0xc03, 0xe07, 0x7fe, 0x3fc},
    ['E'] = {0xfff, 0xfff, 0xc63, 0xc63, 0xc63, 0xc03}, ['F'] = {0xfff, 0xfff, 0x63, 0x63, 0x63, 0x3},
    ['G'] = {0x7fe, 0xfff, 0xc03, 0xc03, 0xcc3, 0xfc7, 0x7c6}, ['H'] = {0xfff, 0xfff, 0x60, 0x60, 0x60, 0xfff, 0xfff},
    ['I'] = {0xfff, 0xfff}, ['J'] = {0x600, 0xe00, 0xc00, 0xc00, 0xfff, 0x7ff},
    ['K'] = {0xfff, 0xfff, 0xf0, 0x3fc, 0x79e, 0xe07, 0xc03, 0x801},
    ['L'] = {0xfff, 0xfff, 0xc00, 0xc00, 0xc00, 0xc00},
    ['M'] = {0xfff, 0xfff, 0xe, 0x3c, 0xf0, 0xf0, 0x3c, 0xe, 0xfff, 0xfff},
    ['N'] = {0xfff, 0xfff, 0x1e, 0x1f8, 0x780, 0xfff, 0xfff},
    ['O'] = {0x3fc, 0x7fe, 0xe07, 0xc03, 0xc03, 0xe07, 0x7fe, 0x3fc},
    ['P'] = {0xfff, 0xfff, 0xc3, 0xc3, 0xc3, 0xff, 0x7e},
    ['Q'] = {0x3fc, 0x7fe, 0xe07, 0xd83, 0xf83, 0x707, 0xffe, 0xdfc},
    ['R'] = {0xfff, 0xfff, 0x63, 0x1e3, 0x7e3, 0xf7f, 0xc3e},
    ['S'] = {0x61e, 0xe3f, 0xc73, 0xc63, 0xc63, 0xfe7, 0x7c6}, ['T'] = {0x3, 0x3, 0x3, 0xfff, 0xfff, 0x3, 0x3, 0x3},
    ['U'] = {0x7ff, 0xfff, 0xc00, 0xc00, 0xc00, 0xfff, 0x7ff},
    ['V'] = {0xf, 0xff, 0x3f8, 0xf80, 0xf80, 0x3f8, 0xff, 0xf},
    ['W'] = {0xff, 0x3ff, 0xf00, 0xfe0, 0xf8, 0xf8, 0xfe0, 0xf00, 0x3ff, 0xff},
    ['X'] = {0xc03, 0xf0f, 0x79e, 0x1f8, 0x1f8, 0x79e, 0xf0f, 0xc03},
    ['Y'] = {0x7, 0x1f, 0x3c, 0xff0, 0xff0, 0x3c, 0x1f, 0x7},
    ['Z'] = {0xe03, 0xf83, 0xfc3, 0xce3, 0xc73, 0xc3f, 0xc1f, 0xc07},
    ['_'] = {0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000}, ['a'] = {0x790, 0xfd8, 0xcd8, 0x4d8, 0xff8, 0xff0},
    ['b'] = {0xfff, 0xfff, 0x630, 0xc18, 0xff8, 0x7f0}, ['c'] = {0x7f0, 0xff8, 0xc18, 0xc18, 0xe38, 0x630},
    ['d'] = {0x7f0, 0xff8, 0xc18, 0x630, 0xfff, 0xfff}, ['e'] = {0x7f0, 0xff8, 0xc98, 0xc98, 0xef8, 0x6f0},
    ['f'] = {0x18, 0xffe, 0xfff, 0x1b, 0x1b}, ['g'] = {0x67f0, 0x6ff8, 0x6c18, 0x6630, 0x3ff8, 0x1ff8},
    ['h'] = {0xfff, 0xfff, 0x30, 0x18, 0xff8, 0xff0}, ['i'] = {0xffb, 0xffb},
    ['j'] = {0x6000, 0x6000, 0x7ffb, 0x3ffb}, ['k'] = {0xfff, 0xfff, 0x1e0, 0x7f0, 0xf38, 0xc18, 0x808},
    ['l'] = {0x7ff, 0xfff, 0xc00}, ['m'] = {0xff8, 0xff8, 0x18, 0x18, 0xff0, 0xff0, 0x18, 0x18, 0xff8, 0xff0},
    ['n'] = {0xff8, 0xff8, 0x30, 0x18, 0xff8, 0xff0}, ['o'] = {0x7f0, 0xff8, 0xc18, 0xc18, 0xff8, 0x7f0},
    ['p'] = {0x7ff8, 0x7ff8, 0x630, 0xc18, 0xff8, 0x7f0}, ['q'] = {0x7f0, 0xff8, 0xc18, 0x630, 0x7ff8, 0x7ff8},
    ['r'] = {0xff8, 0xff8, 0x30, 0x18, 0x18}, ['s'] = {0xc70, 0xcf8, 0xcd8, 0xd98, 0xf98, 0x718},
    ['t'] = {0x18, 0x7fe, 0xffe, 0xc18, 0xc18}, ['u'] = {0x7f8, 0xff8, 0xc00, 0x600, 0xff8, 0xff8},
    ['v'] = {0xf8, 0x3f8, 0xf00, 0xf00, 0x3f8, 0xf8},
    ['w'] = {0x1f8, 0x7f8, 0xe00, 0xf80, 0x1e0, 0x1e0, 0xf80, 0xe00, 0x7f8, 0x1f8},
    ['x'] = {0xc18, 0xe38, 0x7f0, 0x1c0, 0x7f0, 0xe38, 0xc18},
    ['y'] = {0x67f8, 0x6ff8, 0x6c00, 0x6c00, 0x3ff8, 0x1ff8}, ['z'] = {0xc18, 0xf18, 0xf98, 0xcf8, 0xc78, 0xc18},
};

// Where the help pages have a letter: page, top left corner, width.
static const struct {
    char c;
    uint8_t page, y, x, w;
} in_help[] = {
    {'S', 0x20, 43, 49, 7}, {'w', 0x20, 43, 58, 10}, {'a', 0x20, 43, 70, 6}, {'l', 0x20, 43, 77, 3},
    {'o', 0x20, 43, 86, 7}, {'e', 0x20, 43, 111, 6}, {'n', 0x20, 43, 118, 6}, {'m', 0x20, 43, 133, 10},
    {'i', 0x20, 43, 144, 3}, {'s', 0x20, 43, 156, 6}, {'d', 0x20, 43, 185, 6}, {'q', 0x20, 58, 36, 6},
    {'I', 0x20, 75, 40, 2}, {'f', 0x20, 75, 43, 6}, {'y', 0x20, 75, 56, 6}, {'u', 0x20, 75, 73, 6},
    {'t', 0x20, 75, 84, 6}, {'r', 0x20, 75, 91, 5}, {'h', 0x20, 75, 110, 6}, {',', 0x20, 75, 139, 2},
    {'c', 0x20, 75, 177, 7}, {'g', 0x20, 91, 107, 7}, {'!', 0x20, 91, 210, 2}, {'\'', 0x23, 73, 68, 2},
    {'?', 0x23, 74, 193, 8}, {'T', 0x28, 43, 44, 8}, {'v', 0x28, 43, 145, 7}, {'b', 0x28, 43, 178, 6},
    {'R', 0x28, 75, 70, 8}, {'U', 0x29, 44, 36, 7}, {'M', 0x29, 76, 42, 10}, {'C', 0x2c, 43, 36, 8},
    {'k', 0x2c, 43, 61, 7}, {'-', 0x2d, 43, 49, 7}, {'L', 0x2d, 43, 58, 7}, {'E', 0x2d, 59, 143, 7},
    {'A', 0x2d, 91, 34, 7}, {'W', 0x2e, 43, 31, 10}, {'G', 0x30, 90, 134, 9}, {'H', 0x30, 90, 154, 8},
    {'F', 0x31, 40, 45, 7}, {':', 0x31, 55, 204, 2}, {'N', 0x35, 43, 29, 8}, {'P', 0x36, 60, 148, 7},
    {'z', 0x37, 45, 190, 6}, {'p', 0x37, 84, 94, 6}, {'.', 0x37, 84, 185, 2},
};

// The same for the bars of the game select screen: variant of the sprite, left edge, width.
static const struct {
    char c;
    uint8_t variant, x, w;
} in_bar[] = {
    {'S', 0, 55, 9}, {'T', 0, 65, 9}, {'A', 0, 75, 9}, {'R', 0, 86, 9}, {'G', 0, 109, 11}, {'M', 0, 132, 13},
    {'E', 0, 147, 8}, {'U', 1, 66, 10}, {'B', 1, 78, 9}, {'-', 1, 89, 4}, {'F', 3, 127, 8}, {'I', 3, 137, 3},
    {'L', 3, 142, 7}, {'P', 8, 48, 9}, {'D', 8, 81, 9}, {'K', 10, 37, 8}, {'Y', 10, 72, 9}, {'W', 10, 87, 12},
    {'V', 10, 111, 9}, {'O', 11, 46, 10}, {'N', 11, 90, 9}, {'C', 11, 153, 8},
};
enum { BAR_ROW = 5, BAR_ROWS = 10, BAR_INK = 1, HELP_INK = 7 };

typedef struct {
    uint8_t w;
    uint16_t col[13];
} Glyph;
static Glyph text_glyph[128], bar_glyph[128];

static void own_letters(void) {
    memset(text_glyph, 0, sizeof text_glyph);
    memset(bar_glyph, 0, sizeof bar_glyph);
    for (int c = 0; c < 128; c++) {
        Glyph *g = &text_glyph[c];
        for (int i = 0; i < 10; i++)
            if ((g->col[i] = own[c][i]) != 0) g->w = (uint8_t)(i + 1);
    }
    text_glyph[' '].w = 3;
}

void font_simple(void) { own_letters(); }

static Glyph cut(const uint8_t *px, int wide, int size, int x, int y, int w, int rows, uint8_t ink, int down) {
    Glyph g = {.w = (uint8_t)w};
    for (int i = 0; i < w; i++)
        for (int j = 0; j < rows; j++) {
            int at = (y + j) * wide + x + i;
            if (at < size && px[at] == ink) g.col[i] |= (uint16_t)(1 << (j + down));
        }
    return g;
}

bool font_step(bool first) {
    enum { HELPS = sizeof in_help / sizeof *in_help, BARS = sizeof in_bar / sizeof *in_bar };
    static uint8_t px[240 * 128];
    static size_t at;
    if (first) at = 0;
    if (at < HELPS) {
        unsigned page = in_help[at].page;
        bool ok = art_page(page, px, 128);
        for (; at < HELPS && in_help[at].page == page; at++)
            if (ok) text_glyph[(int)in_help[at].c] = cut(px, 240, sizeof px, in_help[at].x, in_help[at].y, in_help[at].w, 16, HELP_INK, 0);
        return true;
    }
    size_t i = at - HELPS;
    if (i >= BARS) return false;
    unsigned variant = in_bar[i].variant;
    Pic p = {176, 21, px};
    art_sprite(&p, ANIM_MENU_BARS, variant, 0, 0, 0);
    for (; i < BARS && in_bar[i].variant == variant; i++, at++)
        bar_glyph[(int)in_bar[i].c] = cut(px, 176, 176 * 21, in_bar[i].x, BAR_ROW, in_bar[i].w, BAR_ROWS, BAR_INK, 1);
    return i < BARS;
}

static const Glyph *glyph(Font f, char c) { return &(f == FONT_BAR ? bar_glyph : text_glyph)[(unsigned char)c & 127]; }

// The bar letters are few. A text that needs another one is set in the other typeface as a whole.
static Font usable(Font f, const char *s) {
    if (f == FONT_BAR)
        for (; *s; s++)
            if (*s != ' ' && !glyph(f, *s)->w) return FONT_TEXT;
    return f;
}

// Letters of the smallest size come from the map, see map_font.c.
static int columns(Font f, char c, uint16_t col[13]) {
    if (f == FONT_SMALL) {
        const uint16_t *g;
        int n = text_columns(c, &g);
        for (int i = 0; i < n; i++) col[i] = g[i];
        return n;
    }
    const Glyph *g = glyph(f, c);
    if (c == ' ') return f == FONT_BAR ? 5 : 3;
    memcpy(col, g->col, sizeof g->col);
    return g->w;
}

int font_width_n(Font f, const char *s, size_t n) {
    uint16_t col[13];
    int w = 0, gap = usable(f, s) == FONT_BAR ? 2 : 1;
    f = usable(f, s);
    for (; n && *s; s++, n--) w += columns(f, *s, col) + gap;
    return w ? w - gap : 0;
}

int font_width(Font f, const char *s) { return font_width_n(f, s, strlen(s)); }

static int draw(PutDot *dot, Font f, int x, int y, const char *s, size_t n, uint16_t ink, int edge) {
    enum { MAX = 420 };
    uint16_t body[MAX + 2] = {0};
    int w = 0, gap = usable(f, s) == FONT_BAR ? 2 : 1;
    f = usable(f, s);
    for (; n && *s; s++, n--) {
        uint16_t col[13] = {0};
        int k = columns(f, *s, col);
        if (w + k > MAX) break;
        for (int i = 0; i < k; i++) body[1 + w + i] = col[i];
        w += k + gap;
    }
    for (int i = 0; i < w + 1; i++) {
        uint32_t in = (uint32_t)body[i] << 1, near = in | (uint32_t)body[i + 1] << 1 | (i ? (uint32_t)body[i - 1] << 1 : 0u);
        near |= near << 1 | near >> 1;
        for (int k = 0; k < 18; k++) {
            if (in >> k & 1) dot(x + i - 1, y + k - 1, ink);
            else if (edge >= 0 && near >> k & 1) dot(x + i - 1, y + k - 1, (uint16_t)edge);
        }
    }
    return w ? w - gap : 0;
}

static int target;
static void to_target(int x, int y, uint16_t c) { put(target, x, y, c); }

int font_draw_n(int tex, Font f, int x, int y, const char *s, size_t n, uint16_t ink, int edge) {
    target = tex;
    return draw(to_target, f, x, y, s, n, ink, edge);
}

int font_draw_to(PutDot *dot, Font f, int x, int y, const char *s, uint16_t ink, int edge) {
    return draw(dot, f, x, y, s, strlen(s), ink, edge);
}


int font_draw(int tex, Font f, int x, int y, const char *s, uint16_t ink, int edge) {
    return font_draw_n(tex, f, x, y, s, strlen(s), ink, edge);
}

// Breaks at spaces and line ends. Returns the number of lines.
int font_wrap(int tex, Font f, int x, int y, int width, int pitch, int most, bool centred, const char *s, uint16_t ink) {
    int lines = 0;
    while (*s && lines < most) {
        size_t n = 0, good = 0;
        for (;; n++) {
            if (!s[n] || s[n] == '\n' || s[n] == ' ') {
                if (font_width_n(f, s, n) <= width || !good) good = n;
                else break;
            }
            if (!s[n] || s[n] == '\n') break;
        }
        while (good > 1 && font_width_n(f, s, good) > width) good--; // one word wider than the line
        if (tex >= 0) font_draw_n(tex, f, centred ? x + (width - font_width_n(f, s, good)) / 2 : x, y + lines * pitch, s, good, ink, -1);
        lines++;
        s += good;
        if (*s == '\n' || *s == ' ') s++;
    }
    return lines;
}

void font_big(int tex, int x, int y, int scale, const char *s, uint16_t ink, int edge) {
    for (int pass = edge < 0; pass < 2; pass++)
        for (int at = x, i = 0; s[i]; i++) {
            const Glyph *g = glyph(FONT_TEXT, s[i]);
            for (int c = 0; c < g->w; c++)
                for (int r = 0; r < 16; r++)
                    if (g->col[c] >> r & 1) {
                        Box b = {at + c * scale - !pass * 2, y + r * scale - !pass * 2, scale + !pass * 4, scale + !pass * 4};
                        fill(tex, b, pass ? ink : (uint16_t)edge);
                    }
            at += (s[i] == ' ' ? 6 : g->w + 1) * scale;
        }
}

int font_big_width(int scale, const char *s) {
    int w = 0;
    for (; *s; s++) w += (*s == ' ' ? 6 : glyph(FONT_TEXT, *s)->w + 1) * scale;
    return w ? w - scale : 0;
}

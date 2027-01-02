#include "ui_pause.h"
#include "ui_int.h"
#include "zh.h"
#include "ability_cn.h"
#include "../nametag.h"
#include <string.h>

// The buttons of the original, in its own pixels.
enum {
    QUIT_LEFT = 185, QUIT_RIGHT = 228, // B QUIT on the maps, with its edge
    SWITCH_RIGHT = 95,                 // of SELECT SWITCH
    LINE = 156,                        // the lowest row of its letters
    LINE_ABOVE = 140,                  // of a line that stands above it
    WIDE_DOWN = 32,                    // so much lower is that row in the wide picture
    WIDE_RIGHT = 312,                  // as far from the right side as the L and R signs are from theirs
    BAR_LEFT = 44, BAR_RIGHT = 145,    // the empty bar of the help page, between its two dots
    BAR_LINE = 129,
};
enum { KIRBY = 0x08350AAC };
enum { NONE, INK, EDGE, BODY }; // BODY + n: colour n of the Kirby

#define CANVAS_W 176
#define CANVAS_H 40
static uint8_t canvas[CANVAS_H][CANVAS_W];
static struct {
    char tag[NAMETAG_MAX + 1];
    uint8_t page, wide;
    bool valid;
    int x, y, w, h; // where the canvas goes, in the pixels of the original
    int corner;     // x + y of the Kirby's corner on it
} shown;

static uint8_t kirby[32][32]; // from the corner
static int kirby_w, kirby_h, kirby_at; // at: dx + dy of its corner, seen from the origin of the sprite

// The small Kirby that marks the players on the maps.
static void read_kirby(void) {
    static uint8_t px[32 * 32];
    Pic p = {32, 32, px};
    Anim a = rd_anim(KIRBY);
    int l = 32, t = 32, r = 0, b = 0;
    art_sprite(&p, a.anim, a.variant, 0, 16, 20);
    for (int i = 0; i < 32 * 32; i++) {
        if (!px[i]) continue;
        int x = i % 32, y = i / 32;
        if (x < l) l = x;
        if (x >= r) r = x + 1;
        if (y < t) t = y;
        if (y >= b) b = y + 1;
    }
    memset(kirby, 0, sizeof kirby);
    kirby_at = l - 16 + t - 20;
    kirby_w = r > l ? r - l : 0, kirby_h = b > t ? b - t : 0;
    for (int y = 0; y < kirby_h; y++) memcpy(kirby[y], px + (t + y) * 32 + l, (size_t)kirby_w);
}

void pause_init(void) {
    read_kirby();
    shown.valid = false;
}

static void dot(int x, int y, uint8_t v) {
    if (x >= 0 && y >= 0 && x < CANVAS_W && y < CANVAS_H) canvas[y][x] = v;
}

// Names use the map's small letters for ASCII and the game's 12px Chinese
// glyphs for Han. Both end at the same baseline. Returns the width.
static int small_text(int x, int line, const char *s, bool draw) {
    int from = x;
    while (*s) {
        const uint16_t *g;
        const uint16_t *cn = zh_columns(s, 3);
        if (cn) {
            for (int i = 0; draw && i < 12; i++)
                for (int k = 0; k < 12; k++)
                    if (cn[i] >> k & 1) dot(x + i, line - 11 + k, INK);
            x += 13;
            s += 3;
            continue;
        }
        int n = text_columns(*s, &g);
        for (int i = 0; draw && i < n; i++)
            for (int k = 0; k < 9; k++)
                if (g[i] >> k & 1) dot(x + i, line - 6 + k, INK);
        x += n + 1;
        s++;
    }
    return x > from ? x - from - 1 : 0;
}

static bool below_line(const char *s) {
    while (*s) {
        if (zh_columns(s, 3)) {
            s += 3;
            continue;
        }
        const uint16_t *g;
        int n = text_columns(*s, &g);
        for (int i = 0; i < n; i++)
            if (g[i] >> 7) return true;
        s++;
    }
    return false;
}

// The caption uses the UI font; names mix the small Latin letters with 12px Chinese.
static int paused(int x, int line, bool draw) {
    static const char word[] = "暂停";
    const int from = x;
    for (size_t i = 0; i < sizeof word - 1; i += 3) {
        const uint16_t *g = zh_columns(word + i, sizeof word - 1 - i);
        for (int c = 0; draw && g && c < 12; c++)
            for (int k = 0; k < 12; k++)
                if (g[c] >> k & 1) dot(x + c, line - 11 + k, INK);
        x += 13;
    }
    return x - from - 1;
}

static void put_kirby(int x, int line) { // his feet stand where the edge of the letters ends
    shown.corner = x + line + 2 - kirby_h;
    for (int y = 0; y < kirby_h; y++)
        for (int i = 0; i < kirby_w; i++)
            if (kirby[y][i]) dot(x + i, line + 2 - kirby_h + y, (uint8_t)(BODY + kirby[y][i]));
}

static void edges(void) { // a white pixel at each side of the ink, not at the corners, as in the original
    for (int y = 0; y < CANVAS_H; y++)
        for (int x = 0; x < CANVAS_W; x++) {
            if (canvas[y][x]) continue;
            if ((x && canvas[y][x - 1] == INK) || (x + 1 < CANVAS_W && canvas[y][x + 1] == INK) || (y && canvas[y - 1][x] == INK) ||
                (y + 1 < CANVAS_H && canvas[y + 1][x] == INK)) canvas[y][x] = EDGE;
        }
}

enum { GAP = 2, WORD = 6 }; // after the Kirby, between two words

static void lay_out(const char *tag, int page, bool wide) {
    int name = small_text(0, 0, tag, false);
    memset(canvas, 0, sizeof canvas);
    shown.h = CANVAS_H, shown.w = CANVAS_W;
    if (page == APP_PAUSE_HELP) {
        int all = name + WORD + paused(0, 0, false);
        bool both = all <= BAR_RIGHT - BAR_LEFT - 4; // only a name of the widest letters fills the bar alone
        int w = both ? all : name;
        shown.x = BAR_LEFT + (BAR_RIGHT - BAR_LEFT - w) / 2, shown.y = BAR_LINE - 20 - below_line(tag);
        small_text(0, 20, tag, true);
        if (both) paused(name + WORD, 22 + below_line(tag), true);
        return;
    }
    int word = paused(0, 0, false), first = kirby_w + GAP + 1;
    if (wide || page == APP_PAUSE_WORLD) { // one line
        int w = first + name + WORD + word + 1;
        if (wide) { // from where B QUIT begins
            shown.x = QUIT_LEFT + w <= WIDE_RIGHT ? QUIT_LEFT : WIDE_RIGHT - w;
        } else { // to where it ends. The widest names leave no room for the Kirby
            if (QUIT_RIGHT + 1 - w < SWITCH_RIGHT + 8) w -= first - 1, first = 1;
            shown.x = QUIT_RIGHT + 1 - w;
        }
        shown.y = LINE - 30 + (wide ? WIDE_DOWN : 0);
        if (first > 1) put_kirby(0, 30);
        small_text(first, 30, tag, true);
        paused(first + name + WORD, 30, true);
    } else { // A ZOOM stands beside it: two lines that end where it ends
        int w = first + name + 1;
        if (w < word + 2) w = word + 2;
        shown.x = QUIT_RIGHT + 1 - w, shown.y = LINE - 34;
        int above = 34 - (LINE - LINE_ABOVE);
        put_kirby(w - 1 - name - first, above);
        small_text(w - 1 - name, above, tag, true);
        paused(w - 1 - word, 34, true);
    }
    edges();
}

static uint16_t whiter(uint16_t c, int by) { // by: 0..31
    uint16_t to = 0;
    for (int k = 0; k < 15; k += 5) {
        int v = c >> k & 31;
        to |= (uint16_t)((v + (31 - v) * by / 31) << k);
    }
    return to;
}

typedef struct {
    uint16_t *pixels, pal[16], button[2][12][12];
    uint16_t mask; // the PPU can leave a marker bit in the finished picture
    int stride;
} Card;

static uint16_t *card_at(Card *c, int x, int y) {
    return c->pixels + y * c->stride + x;
}

// The English instructions contain actual B and D-pad graphics. Save them
// before erasing the type and reuse them inline, including their fade.
static void card_button(Card *c, int button, int x, int y) {
    int pad = button; // the D-pad is 10x10 instead of 12x12
    for (int j = pad; j < 12 - pad; j++)
        for (int i = pad; i < 12 - pad; i++) {
            uint16_t *p = card_at(c, x + i - pad, y + j - pad);
            uint16_t colour = *p & c->mask;
            if (colour == c->pal[4] || colour == c->pal[7]) {
                c->button[button][j][i] = colour;
                *p = c->pal[7]; // erased together with the text below
            }
        }
}

static void card_line(Card *c, int centre, int y, const char *text, uint16_t ink, int edge) {
    int width = 0;
    for (const char *s = text; *s; s += *s == 'B' || *s == '+' ? 1 : 3) width += 13;
    for (int pass = edge >= 0 ? 0 : 1; pass <= 1; pass++) {
        int x = centre - width / 2;
        for (const char *s = text; *s; x += 13) {
            if (*s == 'B' || *s == '+') {
                const uint16_t (*icon)[12] = c->button[*s++ == '+'];
                if (pass) for (int j = 0; j < 12; j++)
                    for (int i = 0; i < 12; i++)
                        if (icon[j][i]) *card_at(c, x + i, y + j) = icon[j][i];
                continue;
            }
            const uint16_t *g = zh_columns(s, 3);
            s += 3;
            for (int i = 0; g && i < 12; i++)
                for (int j = 0; j < 12; j++) if (g[i] >> j & 1) {
                    uint16_t *p = card_at(c, x + i, y + j);
                    if (pass) *p = ink;
                    else p[-1] = p[1] = p[-c->stride] = p[c->stride] = c->pal[edge];
                }
        }
    }
}

// B and SELECT can each be absent. Only replace a command if the white
// lettering is present on the blue bar; leave the key name and rivets alone.
static void card_command(Card *c, int y, int start, const char *label) {
    uint16_t blue = *card_at(c, 46, y + 5) & c->mask, white = *card_at(c, 50, y + 5) & c->mask;
    if (blue == white || (*card_at(c, 46, y + 9) & c->mask) != blue || (*card_at(c, 50, y + 6) & c->mask) != white) return;
    for (int j = 3; j <= 13; j++)
        for (int x = start; x < 143; x++) *card_at(c, x, y + j) = blue;
    card_line(c, (start + 143) / 2, y + 2, label, white, -1);
}

// Some cards print directly on a watermark. Continue its colour across
// the narrow strokes so the old letters don't remain as yellow holes.
static void card_restore(Card *c, int y) {
    uint16_t *row = card_at(c, 0, y);
    for (int x = 24; x < 216; x++) {
        if ((row[x] & c->mask) != c->pal[7]) continue;
        int start = x;
        while (x < 216 && (row[x] & c->mask) == c->pal[7]) x++;
        uint16_t left = row[start - 1] & c->mask, right = row[x] & c->mask;
        for (int i = start; i < x; i++) {
            bool stripe = (y & 15) < 8 && i >= 40 && i < 200;
            uint16_t bg = c->pal[stripe ? 2 : 1];
            if (left == right && start > 24 && x < 216) bg = left;
            else if (x - start <= 3 && start > 24 && x < 216) bg = i - start < x - i ? left : right;
            row[i] = bg;
        }
    }
}

void pause_help_draw(const AppPicture *p) {
    if (!app_help) return;
    uint16_t pal[16];
    int a = app_help(pal);
    if ((unsigned)a >= sizeof ability_cn / sizeof *ability_cn || p->left < 0 || p->top < 0 ||
        p->left + APP_FB_W > p->width || p->top + APP_FB_H > p->height) return;
    Card c = {.pixels = (uint16_t *)(uintptr_t)p->pixels + p->top * p->stride + p->left, .stride = p->stride};
    c.mask = p->colours == APP_BGR555 ? 0x7FFF : 0xFFFE;
    for (int i = 0; i < 16; i++) {
        uint16_t v = pal[i];
        c.pal[i] = p->colours == APP_BGR555 ? v : (uint16_t)(v << 11 | (v << 1 & 0x7C0) | (v >> 9 & 0x3E));
    }
    for (int y = 12; y <= 31; y++)
        for (int x = 72; x <= 225; x++) *card_at(&c, x, y) = c.pal[1];
    card_line(&c, 136, 16, ability_cn[a].title, c.pal[14], 15);
    card_command(&c, 118, 58, "返回");
    card_command(&c, 136, 93, "切换");

    enum { CUTTER = 6, BOMB = 9, SLEEP = 11, UFO = 14, HAMMER = 17, SWORD, CUPID, FIGHTER, SMASH = 22 };
    switch (a) {
    case CUTTER: card_button(&c, 0, 148, 60); card_button(&c, 1, 84, 93); break;
    case BOMB: card_button(&c, 0, 65, 44); card_button(&c, 0, 90, 60); card_button(&c, 1, 106, 78); break;
    case UFO: card_button(&c, 0, 178, 90); break;
    case CUPID: card_button(&c, 0, 167, 54); card_button(&c, 1, 115, 100); break;
    case SMASH: card_button(&c, 0, 191, 60); card_button(&c, 1, 90, 78); break;
    case FIGHTER: // Only the word (Charge) is type; the rest is a move diagram.
        for (int y = 100; y <= 110; y++)
            for (int x = 111; x <= 157; x++) *card_at(&c, x, y) = c.pal[y < 104 ? 2 : 1];
        card_line(&c, 128, 99, ability_cn[a].line[0], c.pal[6], -1);
        return;
    }
    // Restore the four stripes only under the original type. Other colours
    // belong to illustrations, including the hammer and sword move diagrams.
    for (int y = 40; y < 112; y++) {
        if (a == SLEEP || a == SWORD)
            for (int x = 24; x < 216; x++) {
                uint16_t *v = card_at(&c, x, y);
                if ((*v & c.mask) == c.pal[10]) *v = c.pal[(y & 15) < 8 ? 2 : 1];
            }
        card_restore(&c, y);
    }
    int count = 0;
    while (count < 4 && ability_cn[a].line[count]) count++;
    int top = a == HAMMER ? 40 : a == SLEEP ? 63 : 68 - (count - 1) * 8;
    for (int i = 0; i < count; i++) {
        int colour = (a == SLEEP && !i) || a == SWORD ? 10 : 7;
        card_line(&c, 120, top + 16 * i, ability_cn[a].line[i], c.pal[colour], 1);
    }
}

void pause_draw(const AppPicture *p, const AppPause *who, const char *tag) {
    const bool help = who->page == APP_PAUSE_HELP, wide = p->width > APP_FB_W;
    if (!tag || !*tag) return;
    if (!shown.valid || shown.page != who->page || shown.wide != wide || strncmp(shown.tag, tag, NAMETAG_MAX)) {
        strncpy(shown.tag, tag, NAMETAG_MAX);
        shown.page = who->page, shown.wide = wide, shown.valid = true;
        lay_out(shown.tag, who->page, wide);
    }
    enum { ALL = BODY + 10 * 16 };
    uint16_t colour[ALL] = {0, who->ink, who->edge};
    StillKirby still = {0};
    if (!help) kirby_still(who->colour, false, &still);
    for (int i = 0; i < still.rows * 16; i++) colour[BODY + i] = whiter(still.pal[i / 16][i % 16], who->white);
    if (p->colours != APP_BGR555)
        for (int i = 0; i < ALL; i++) colour[i] = (uint16_t)(colour[i] << 11 | (colour[i] << 1 & 0x7C0) | (colour[i] >> 9 & 0x3E));
    uint16_t *px = (uint16_t *)(uintptr_t)p->pixels; // drawn anew by the game in each frame that has a picture
    for (int y = 0; y < CANVAS_H; y++) {
        int ty = p->top + shown.y + y;
        if (ty < 0 || ty >= p->height) continue;
        for (int x = 0; x < CANVAS_W; x++) {
            int tx = p->left + shown.x + x;
            int c = canvas[y][x];
            if (!c || tx < 0 || tx >= p->width) continue;
            if (c >= BODY) c += 16 * still.row[(x + y - shown.corner + kirby_at + STILL_AT) & 127];
            px[ty * p->stride + tx] = colour[c];
        }
    }
}

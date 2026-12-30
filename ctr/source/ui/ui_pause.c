#include "ui_pause.h"
#include "ui_int.h"
#include "zh.h"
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

// The small letters of the map, seven rows and two below the line. x: of the first column. Returns the width.
static int small_text(int x, int line, const char *s, bool draw) {
    int from = x;
    for (; *s; s++) {
        const uint16_t *g;
        int n = text_columns(*s, &g);
        for (int i = 0; draw && i < n; i++)
            for (int k = 0; k < 9; k++)
                if (g[i] >> k & 1) dot(x + i, line - 6 + k, INK);
        x += n + 1;
    }
    return x > from ? x - from - 1 : 0;
}

static bool below_line(const char *s) {
    for (; *s; s++) {
        const uint16_t *g;
        int n = text_columns(*s, &g);
        for (int i = 0; i < n; i++)
            if (g[i] >> 7) return true;
    }
    return false;
}

// Only the caption uses the UI font. Player names keep the game's small map letters.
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

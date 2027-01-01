// The pieces that the menu is made of: from the title and game select screens in the player's ROM,
// or simple shapes of the same size when there is no ROM yet.
#include "ui_int.h"
#include "ui_sky.h"
#include "logo_cn.inc"
#include <string.h>

enum {
    BACKS = 0x082D7850,      // full screen pictures
    ROOM_BACKS = 0x08D64A24, // the same for rooms; the tiles have no index offset
    LAKE = 0x1C,             // of ROOM_BACKS: the landscape of the title
    LAKE_W = 360, LAKE_H = 160,
    TITLE_CLOUDS = 0xE2,     // of BACKS
    TITLE_CHAIN = 0xE1,
    LINK_TEXT = 0x13B,       // the window with a golden rim
    TITLE_COLOURS = 0x081F46D8, // for pictures without colours of their own
    BOX_COLOURS = 0x0821723C, // of the chain too
    GOLD = 0x084BE0EC,
    HEAD_COLOURS = 0x084BE10C,
    GREY = 0x084BE12C,
    FILLED_COLOURS = 0x084BE18C,
    ICON_W = 24,
    CLOUD_ROW = 128, CLOUD_EDGE = 8, // of TITLE_CLOUDS: the clouds' upper edge, below it only stars
    CLOUD_LINE = 0x86, CLOUD_WHITE = 0x81,
    STAR_W = 14, STAR_H = 12, STARS_MAX = 32,
    ANIMS = 0x083B909C,
};

Art art;
static uint8_t pool[80000]; // all Pic.px
static size_t used;
static bool from_rom;
static uint8_t tiles[0x7080];
static uint8_t picture[240 * 160];
static uint8_t lake[LAKE_H][LAKE_W]; // the landscape, for both screens
static bool have_lake;

enum { NUMBER_W = 35 }; // the widest is P4; P1 ends three columns earlier

static Pic pic(int w, int h) {
    Pic p = {(int16_t)w, (int16_t)h, pool + used};
    used += (size_t)(w * h);
    if (used > sizeof pool) return (Pic){0, 0, pool};
    memset(p.px, 0, (size_t)(w * h));
    return p;
}

static void colours(uint16_t *to, uint32_t at, int n) {
    for (int i = 0; i < n; i++) to[i] = rd16(at + 2u * (unsigned)i) & 0x7FFF;
}

// --- From the ROM ---------------------------------------------------------------

static bool unpack(uint32_t at) {
    Lz z;
    return lz_begin(&z, at, tiles, sizeof tiles) && lz_step(&z, sizeof tiles);
}

// A part of a tilemap over `tiles`: colour numbers, palette in the high half. A piece of a tile at a time, since
// the player looks at a black screen meanwhile.
static void untile(uint32_t map, int wide, Box b, uint8_t *to) {
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w;) {
            unsigned e = rd16(map + 2u * (unsigned)(y / 8 * wide + x / 8)), flip = e & 0x400 ? 7 : 0, high = e >> 12 << 4;
            unsigned at = (e & 0x3FF) * 32 + (((unsigned)y & 7) ^ (e & 0x800 ? 7 : 0)) * 4;
            const uint8_t *t = at < sizeof tiles ? tiles + at : NULL;
            do {
                unsigned k = ((unsigned)x & 7) ^ flip, v = t ? t[k / 2] >> (k % 2 * 4) & 15 : 0;
                *to++ = (uint8_t)(v ? v | high : 0);
            } while (++x & 7 && x < b.x + b.w);
        }
}

static uint32_t page_map;
static int page_h;

bool art_page_open(unsigned index) {
    uint32_t b = rd32(BACKS + 4 * index);
    page_map = rd32(b + 0x18), page_h = rd16(b + 2) * 8;
    return rd16(b) == 30 && unpack(rd32(b + 8));
}

void art_page_part(Box b, uint8_t *px) {
    int right = b.x + b.w - 240, low = b.y + b.h - page_h;
    if (right <= 0 && low <= 0) {
        untile(page_map, 30, b, px);
        return;
    }
    for (int y = b.y; y < b.y + b.h; y++, px += b.w) { // beyond the screen there is nothing
        memset(px, 0, (size_t)b.w);
        if (y < page_h && b.x < 240) untile(page_map, 30, (Box){b.x, y, right > 0 ? b.w - right : b.w, 1}, px);
    }
}

static void page(unsigned index, uint8_t *px, int rows) {
    if (art_page_open(index)) art_page_part((Box){0, 0, 240, rows}, px);
}

typedef struct {
    uint32_t frame, tile, tiles;
} Shot;

// The n-th picture of an animation. The commands are those that map_rom.c reads too.
static bool shot(unsigned anim, unsigned variant, int n, Shot *s) {
    static const uint8_t words[] = {0, 3, 3, 2, 1, 2, 3, 2, 3, 2, 4, 2, 2};
    uint32_t p = rd32(rd32(rd32(ANIMS) + 4u * anim) + 4u * variant);
    *s = (Shot){0};
    for (int i = 0; i < 64; i++) {
        int32_t c = (int32_t)rd32(p);
        if (c >= 0) {
            s->frame = rd32(p + 4);
            if (!n--) return s->frame < 0x4000;
            p += 8;
            continue;
        }
        if (c < -12 || c == -3 || c == -4) return false;
        if (c == -1) s->tile = rd32(p + 4), s->tiles = rd32(p + 8);
        p += 4u * words[-c];
    }
    return false;
}

void art_sprite(Pic *to, unsigned anim, unsigned variant, int frame, int x, int y) {
    static const uint8_t size[3][4][2] = {
        {{1, 1}, {2, 2}, {4, 4}, {8, 8}}, {{2, 1}, {4, 1}, {4, 2}, {8, 4}}, {{1, 2}, {1, 4}, {2, 4}, {4, 8}}};
    Shot s;
    memset(to->px, 0, (size_t)(to->w * to->h));
    if (!from_rom || !shot(anim, variant, frame, &s)) return;
    uint32_t at = rd32(rd32(ANIMS + 4) + 4u * anim) + 12 * s.frame;
    uint32_t oam = rd32(rd32(ANIMS + 8) + 4u * anim) + 6u * (rd16(at) & 0x3FFFu);
    int objects = rd16(at + 2), ox = (int16_t)rd16(at + 8), oy = (int16_t)rd16(at + 10);
    if (objects > 32) return;
    for (int o = objects - 1; o >= 0; o--) {
        unsigned a0 = rd16(oam + 6u * (unsigned)o), a1 = rd16(oam + 6u * (unsigned)o + 2), a2 = rd16(oam + 6u * (unsigned)o + 4);
        if (a0 >> 14 == 3) continue;
        const uint8_t *wh = size[a0 >> 14][a1 >> 14];
        int left = x - ox + ((int)(a1 & 0x1FF) ^ 0x100) - 0x100, top = y - oy + ((int)(a0 & 0xFF) ^ 0x80) - 0x80;
        const uint8_t *px = NULL;
        for (int i = 0; i < wh[0] * wh[1] * 64; i++) {
            unsigned t = (a2 & 0x3FF) + (unsigned)i / 64;
            if (i % 64 == 0) px = t < s.tiles ? rom_span(rd32(ANIMS + 16) + 32 * (s.tile + t), 32) : NULL;
            if (!px) break;
            int v = px[i % 64 / 2] >> (i % 2 * 4) & 15, dx = i / 64 % wh[0] * 8 + i % 8, dy = i / 64 / wh[0] * 8 + i % 64 / 8;
            if (a1 & 0x1000) dx = wh[0] * 8 - 1 - dx;
            if (a1 & 0x2000) dy = wh[1] * 8 - 1 - dy;
            dx += left, dy += top;
            if (v && dx >= 0 && dx < to->w && dy >= 0 && dy < to->h) to->px[dy * to->w + dx] = (uint8_t)v;
        }
    }
}

static void copy(Pic *to, int tx, const uint8_t *px, int wide, Box from) {
    for (int y = 0; y < from.h; y++)
        for (int x = 0; x < from.w; x++) to->px[y * to->w + tx + x] = px[(from.y + y) * wide + from.x + x];
}

static void mark(Pic *p) { // an exclamation mark
    for (int y = 3; y < 20; y++)
        for (int x = 0; x < ICON_W; x++) {
            int lean = x + (y - 11) / 5, half = y < 14 ? 3 - (y > 8) : 2;
            bool on = (y >= 4 && y < 14 && lean >= 15 - half && lean < 15 + half) || (y >= 15 && y < 19 && lean >= 13 && lean < 17);
            p->px[y * p->w + x] = on ? 7 : 1;
        }
}

static void rom_bars(void) {
    Pic big = {208, 24, picture};
    art_sprite(&big, ANIM_FILE_BARS, 0, 0, 0, 0);
    copy(&art.bar, 0, picture, 208, (Box){0, 0, BAR_CAP + 1, 24});
    copy(&art.bar, BAR_CAP + 1, picture, 208, (Box){200, 0, BAR_END, 24});
    copy(&art.progress, 0, picture, 208, (Box){82, 3, 82, 18});
    for (int i = 0; i < 4; i++) {
        art_sprite(&big, ANIM_PLAYER_BARS, 7u + (unsigned)i, 0, 0, 0);
        copy(&art.number[i], 0, picture, 208, (Box){22, 3, NUMBER_W - 1, 13});
    }
    // The bar of the 4 ends without its dark edge, right before a field that covered the place in the game.
    for (int y = 0; y < 13; y++) {
        uint8_t *px = art.number[3].px + y * NUMBER_W + NUMBER_W - 2;
        if (px[0] == 1) px[1] = 7;
    }
}

static void rom_heads(void) {
    Pic big = {208, 24, picture};
    static const uint8_t icon[ICONS] = {4, 6, 5, 0}; // 0: the game has none, see mark()
    for (int i = 0; i < ICONS; i++) {
        art_sprite(&big, ANIM_FILE_BARS, 5, 0, 0, 0);
        copy(&art.head[i], 0, picture, 208, (Box){0, 0, HEAD_CAP + 1, HEAD_H});
        copy(&art.head[i], HEAD_CAP + 1, picture, 208, (Box){151 - HEAD_END, 0, HEAD_END, HEAD_H});
        if (icon[i]) art_sprite(&big, ANIM_FILE_BARS, icon[i], 0, 0, 0);
        if (icon[i]) copy(&art.head[i], 0, picture, 208, (Box){0, 0, ICON_W, HEAD_H});
        else mark(&art.head[i]);
    }
}

// A sign in the shape of those on the game's map: a white ring, blue inside, a white letter with a black edge. Letter and
// sign are both even or both odd: so each stands exactly in the middle.
static void draw_key(Pic *to, const char *letters, int wide) { // rows of the letters one after the other
    static const uint8_t in[KEY_H / 2] = {5, 3, 2, 1, 1, 0, 0, 0}; // from the side to the ring
    const int high = (int)strlen(letters) / wide, left = (to->w - wide) / 2, top = (to->h - high) / 2;
    for (int y = 0; y < to->h; y++) {
        const int n = y < to->h - 1 - y ? y : to->h - 1 - y; // from the upper or lower end
        for (int x = in[n]; x < to->w - in[n]; x++) {
            const int side = x < to->w - 1 - x ? x : to->w - 1 - x;
            const bool ring = side == in[n] || !n || side < in[n - 1];
            const bool corner = (n == 2 && side == 3) || (n == 3 && side == 2);
            bool ink = false, edge = false;
            for (int k = 0; k < 5; k++) {
                const int u = x - left + (k == 1) - (k == 2), v = y - top + (k == 3) - (k == 4);
                const bool on = u >= 0 && u < wide && v >= 0 && v < high && letters[v * wide + u] != ' ';
                if (k) edge |= on;
                else ink = on;
            }
            to->px[y * to->w + x] = ink || ring ? KEY_WHITE : edge ? KEY_EDGE : corner ? KEY_SOFT : KEY_FIELD;
        }
    }
}

static void keys(void) {
    draw_key(&art.key[KEY_A], " #### "
                              "##  ##"
                              "##  ##"
                              "##  ##"
                              "######"
                              "##  ##"
                              "##  ##"
                              "##  ##", 6);
    draw_key(&art.key[KEY_B], "##### "
                              "##  ##"
                              "##  ##"
                              "##### "
                              "##  ##"
                              "##  ##"
                              "##  ##"
                              "##### ", 6);
    draw_key(&art.key[KEY_X], "##    ##"
                              "###  ###"
                              " ##  ## "
                              "  ####  "
                              "  ####  "
                              " ##  ## "
                              "###  ###"
                              "##    ##", 8);
    draw_key(&art.key[KEY_START], " ####  ######  ####  #####  ######"
                                  "##  ## ###### ##  ## ##  ## ######"
                                  "##       ##   ##  ## ##  ##   ##  "
                                  "#####    ##   ##  ## ##  ##   ##  "
                                  " #####   ##   ###### #####    ##  "
                                  "    ##   ##   ##  ## ## ##    ##  "
                                  "##  ##   ##   ##  ## ##  ##   ##  "
                                  " ####    ##   ##  ## ##  ##   ##  ", 34);
    draw_key(&art.key[KEY_SELECT], " ####  ###### ##     ######  ####  ######"
                                   "##  ## ##     ##     ##     ##  ## ######"
                                   "##     ##     ##     ##     ##       ##  "
                                   "#####  #####  ##     #####  ##       ##  "
                                   " ##### ##     ##     ##     ##       ##  "
                                   "    ## ##     ##     ##     ##       ##  "
                                   "##  ## ##     ##     ##     ##  ##   ##  "
                                   " ####  ###### ###### ######  ####    ##  ", 41);
    draw_key(&art.key[KEY_Y], "##    ##"
                              "##    ##"
                              " ##  ## "
                              "  ####  "
                              "   ##   "
                              "   ##   "
                              "   ##   "
                              "   ##   ", 8);
    draw_key(&art.key[KEY_L], "##    "
                              "##    "
                              "##    "
                              "##    "
                              "##    "
                              "##    "
                              "######"
                              "######", 6);
    draw_key(&art.key[KEY_R], "##### "
                              "##  ##"
                              "##  ##"
                              "##  ##"
                              "##### "
                              "## ## "
                              "##  ##"
                              "##  ##", 6);
    draw_key(&art.key[KEY_ZL], "######  ##    "
                               "######  ##    "
                               "    ##  ##    "
                               "   ##   ##    "
                               "  ##    ##    "
                               " ##     ##    "
                               "######  ######"
                               "######  ######", 14);
    draw_key(&art.key[KEY_ZR], "######  ##### "
                               "######  ##  ##"
                               "    ##  ##  ##"
                               "   ##   ##  ##"
                               "  ##    ##### "
                               " ##     ## ## "
                               "######  ##  ##"
                               "######  ##  ##", 14);
    draw_key(&art.key[KEY_UP], "   ##   "
                               "  ####  "
                               " ###### "
                               "########"
                               "   ##   "
                               "   ##   "
                               "   ##   "
                               "   ##   ", 8);
    draw_key(&art.key[KEY_DOWN], "   ##   "
                                 "   ##   "
                                 "   ##   "
                                 "   ##   "
                                 "########"
                                 " ###### "
                                 "  ####  "
                                 "   ##   ", 8);
    draw_key(&art.key[KEY_LEFT], "   #    "
                                 "  ##    "
                                 " ###    "
                                 "########"
                                 "########"
                                 " ###    "
                                 "  ##    "
                                 "   #    ", 8);
    draw_key(&art.key[KEY_RIGHT], "    #   "
                                  "    ##  "
                                  "    ### "
                                  "########"
                                  "########"
                                  "    ### "
                                  "    ##  "
                                  "    #   ", 8);
    static const uint16_t blue[] = {0, [KEY_EDGE] = 0, [KEY_FIELD] = RGB5(0, 10, 31), [KEY_SOFT] = RGB5(0, 20, 31), [KEY_WHITE] = 0x7FFF};
    static const uint16_t grey[] = {0, [KEY_EDGE] = RGB5(5, 5, 5), [KEY_FIELD] = RGB5(9, 9, 10), [KEY_SOFT] = RGB5(14, 14, 15), [KEY_WHITE] = RGB5(22, 22, 22)};
    memcpy(art.key_pal[0], blue, sizeof blue);
    memcpy(art.key_pal[1], grey, sizeof grey);
}

static void rom_windows(void) {
    art_sprite(&art.frame, ANIM_MENU_BARS, 5, 0, 93, 32);
    for (int i = 0; i < 10; i++) art_sprite(&art.filled[i], ANIM_CURSOR, 0x0D + (unsigned)i, 0, 0, 9);
    page(LINK_TEXT, picture, 56);
    int right = 239, low = 55;
    while (right > 100 && !picture[24 * 240 + right]) right--;
    while (low > 24 && !picture[low * 240 + 120]) low--;
    for (int y = 0; y < art.box.h; y++)
        for (int x = 0; x < art.box.w; x++) {
            int fx = x < art.box.w / 2 ? 8 + x : right + 1 - art.box.w + x, fy = y < 20 ? y : low + 1 - art.box.h + y;
            art.box.px[y * art.box.w + x] = picture[fy * 240 + fx] & 15;
        }
    colours(art.bar_pal[0], GREY, 16);
    colours(art.bar_pal[1], GOLD, 16);
    colours(art.head_pal, HEAD_COLOURS, 16);
    colours(art.box_pal, BOX_COLOURS, 16);
    colours(art.progress_pal, FILLED_COLOURS, 16);
}

// Drawn again whenever the cursor moves, so they are kept unpacked.
static uint8_t chain[240 * 16];

static void rom_chain(void) {
    page(TITLE_CHAIN, chain, 16);
}

// --- Without a ROM ----------------------------------------------------------------

typedef bool (*Shape)(int x, int y, int w, int h);

static bool bar_shape(int x, int y, int w, int h) {
    static const uint8_t left[24] = {1, 0, 0, 1, 7, 10, 12, 13, 14, 15, 16, 16, 17, 17, 18, 18, 18, 19, 19, 20, 20, 21, 22, 24};
    int low = y - (h - 8);
    return x >= left[y] && x < w - (low > 0 ? low : 0);
}

static bool head_shape(int x, int y, int w, int h) {
    (void)h;
    return x < w - y * 3 / 4;
}

static bool round_shape(int x, int y, int w, int h) {
    int dx = x < w - 1 - x ? x : w - 1 - x, dy = y < h - 1 - y ? y : h - 1 - y;
    return dx + dy >= 3;
}

// Rings of colour from the edge inwards, then the last one.
static void ringed(Pic *p, Shape in, const uint8_t *ring, int rings, bool open_left) {
    for (int y = 0; y < p->h; y++)
        for (int x = 0; x < p->w; x++) {
            int depth = 0;
            for (; depth < rings - 1; depth++) {
                int d = depth + 1;
                bool ok = y >= d && y + d < p->h && x + d < p->w && (open_left || x >= d);
                ok = ok && in(x, y - d, p->w, p->h) && in(x, y + d, p->w, p->h) && in(x + d, y, p->w, p->h);
                if (!ok || (!open_left && !in(x - d, y, p->w, p->h))) break;
            }
            p->px[y * p->w + x] = in(x, y, p->w, p->h) ? ring[depth] : 0;
        }
}

static void simple_pieces(void) {
    static const uint8_t gold_rings[] = {5, 4, 4, 2}, head_rings[] = {7, 7, 7, 1}, box_rings[] = {6, 6, 2, 2, 1}, frame_rings[] = {8, 8, 3, 3, 8, 8, 1};
    static const uint16_t bars[2][16] = {
        {0, RGB5(11, 11, 11), RGB5(19, 19, 19), RGB5(17, 17, 17), RGB5(14, 14, 14), RGB5(6, 6, 6), 0, RGB5(24, 24, 24), 0, RGB5(8, 8, 8)},
        {0, RGB5(1, 8, 22), RGB5(31, 24, 4), RGB5(31, 21, 8), RGB5(27, 16, 2), RGB5(11, 6, 1), 0, RGB5(31, 31, 31), 0, RGB5(1, 5, 14)}};
    static const uint16_t blue[16] = {0, RGB5(2, 14, 30), RGB5(31, 24, 4), 0, 0, 0, RGB5(4, 4, 8), RGB5(31, 31, 31)};
    ringed(&art.bar, bar_shape, gold_rings, 4, false);
    for (int i = 0; i < ICONS; i++) ringed(&art.head[i], head_shape, head_rings, 4, true);
    mark(&art.head[ICON_NOTICE]);
    ringed(&art.box, round_shape, box_rings, 5, false);
    ringed(&art.frame, round_shape, frame_rings, 7, false);
    memset(art.progress.px, 1, (size_t)(art.progress.w * art.progress.h));
    for (int i = 0; i < 10; i++) memset(art.filled[i].px, 1, (size_t)(art.filled[i].w * art.filled[i].h));
    for (int i = 0; i < 4; i++) art.number[i].w = 0;
    memcpy(art.bar_pal, bars, sizeof bars);
    art.bar_pal[1][3] = RGB5(31, 24, 4);
    memcpy(art.head_pal, blue, sizeof blue);
    memcpy(art.box_pal, blue, sizeof blue);
    for (int i = 0; i < 16; i++) art.progress_pal[i] = RGB5(31, 19, 23);
}

// Where the stars on the clouds are: far from each other, farthest from those of the same kind, and in no pattern.
// None is cut off, neither by the lower edge nor by the bar for the help. The same list for each call.
typedef struct { int16_t x, y, kind; } Star;

static int stars(Star *to, int width, int ground, int kinds) {
    uint32_t seed = (uint32_t)width * 2654435761u;
    int n = width * (240 - ground) / 880;
    for (int i = 0; i < n && i < STARS_MAX; i++) {
        int most = -1;
        for (int t = 0; t < 40; t++) {
            Star s = {.kind = (int16_t)(i % kinds)};
            seed = seed * 1664525u + 1013904223u, s.x = (int16_t)((int)(seed >> 16) % (width - STAR_W - 4) + 2);
            seed = seed * 1664525u + 1013904223u, s.y = (int16_t)(ground + 10 + (int)(seed >> 16) % (240 - STAR_H - 1 - ground - 10));
            if (width > 320 && s.y > 216 - STAR_H - 1 && s.y < 218) continue;
            int near = 1 << 20;
            for (int k = 0; k < i; k++) {
                int dx = s.x - to[k].x, dy = s.y - to[k].y, d = dx * dx + dy * dy * 2;
                if (to[k].kind == s.kind) d /= 3;
                if (d < near) near = d;
            }
            if (near > most) most = near, to[i] = s;
        }
    }
    return n < STARS_MAX ? n : STARS_MAX;
}

static void clouds_simple(int tex, int width, int ground) {
    static const char star[7][8] = {"...#...", "...#...", "#######", ".#####.", "..###..", ".##.##.", ".#...#."};
    static const uint16_t tint[3] = {RGB5(31, 20, 28), RGB5(31, 22, 8), RGB5(15, 31, 4)};
    static const uint8_t half[] = {20, 16, 23, 18, 26, 15, 21, 24, 17, 22, 19}; // of each cloud
    Star list[STARS_MAX];
    for (int x = 0, i = 0, d = -20; x < width; x++) {
        int top = ground + d * d * 7 / (half[i] * half[i]);
        for (int y = top; y < 240; y++) put(tex, x, y, y == top ? RGB5(4, 12, 29) : y < top + 3 ? RGB5(22, 29, 31) : WHITE_);
        if (++d >= half[i]) i = (i + 1) % (int)sizeof half, d = -half[i];
    }
    for (int i = stars(list, width, ground, 3); i--;)
        for (int k = 0; k < 49; k++)
            if (star[k / 7][k % 7] == '#') put(tex, list[i].x + 3 + k % 7, list[i].y + 2 + k / 7, tint[list[i].kind]);
}

// --- Both ---------------------------------------------------------------------------

static bool rom_fits(void) { // the table entries that are used, by the shape of what they lead to
    return rd16(rd32(ROOM_BACKS + 4 * LAKE)) == 45 && rd8(rd32(rd32(ROOM_BACKS + 4 * LAKE) + 8)) == 0x10 &&
           rd16(rd32(BACKS + 4 * TITLE_CLOUDS)) == 30 && rd8(rd32(rd32(BACKS + 4 * TITLE_CLOUDS) + 8)) == 0x10 &&
           rd16(rd32(BACKS + 4 * LINK_TEXT)) == 30 && rd16(GOLD + 2) == 0x5D40;
}

static void sizes(void) {
    used = 0;
    art.bar = pic(BAR_CAP + 1 + BAR_END, BAR_H);
    for (int i = 0; i < 4; i++) art.number[i] = pic(NUMBER_W, 13);
    for (int i = 0; i < ICONS; i++) art.head[i] = pic(HEAD_CAP + 1 + HEAD_END, HEAD_H);
    art.frame = pic(187, 64);
    art.box = pic(28, 28);
    art.progress = pic(82, 18);
    for (int i = 0; i < 10; i++) art.filled[i] = pic(9 + 8 * i, 18);
    for (int i = 0; i < KEYS; i++) art.key[i] = pic(i == KEY_START ? START_W : i == KEY_SELECT ? SELECT_W : i == KEY_L || i == KEY_R ? SHOULDER_W : i == KEY_ZL || i == KEY_ZR ? Z_W : KEY_W, KEY_H);
}

void art_simple(void) {
    from_rom = false;
    sizes();
    simple_pieces();
    keys();
}

bool art_from_rom(const MapMemory *mem) {
    rom_use(mem);
    if (rom_fits()) from_rom = true, have_lake = false;
    return from_rom;
}

void art_rom(void) { sizes(), rom_bars(), rom_heads(), rom_windows(), keys(), rom_chain(); }

// Row `ground` shows the picture's row 128, as in the title. See tools/sky.js for the table.
static void landscape(int tex, int width, int ground, int from, int to) {
    static uint16_t piece[SKY_W], line[SKY_W]; // piece: of the pixel above
    uint16_t pal[256];
    uint32_t b = rd32(ROOM_BACKS + 4 * LAKE), map = rd32(b + 0x18);
    int first = rd16(b + 0x14), left = (SKY_W - width) / 2, top = ground - 128 - SKY_UP, x = 0, y = 0;
    if (!have_lake) unpack(rd32(b + 8)), untile(map, LAKE_W / 8, (Box){0, 0, LAKE_W, LAKE_H}, lake[0]), have_lake = true;
    for (int v = 0; v < 256; v++) colours(&pal[v], rd32(b + 0x10) + 2u * (unsigned)(v > first && v < first + 128 ? v - first : 0), 1);
    for (const uint16_t *run = sky_run; y < SKY_H && (!y || top + y < to); run++)
        for (int n = *run & 0x8000 ? *run & 0x7FFF : (*run & 31) + 1; n--;) {
            if (!(*run & 0x8000)) piece[x] = *run >> 5;
            const int16_t *p = sky_piece[piece[x]];
            int u = x - p[1], v = y - p[2];
            bool in = (unsigned)u < LAKE_W && (unsigned)v < LAKE_H;
            line[x] = pal[p[0] == 2 ? (first + p[1]) & 255 : in ? lake[v][p[0] ? LAKE_W - 1 - u : u] : 0];
            if (++x < SKY_W) continue;
            for (int row = y ? top + y : from; row <= top + y; row++) // the first row's blue goes on upwards
                if (row >= from && row < to) put_row(tex, 0, row, line + left, width);
            x = 0, y++;
        }
}

// The upper edge has five clouds, each 32 pixels wide; they stand in an order that does not repeat. Those that
// meet have the same height there.
static void clouds(int tex, int width, int ground, int from, int to) {
    static const uint8_t cloud[] = {154, 58, 90, 154, 26, 58, 122, 90, 122, 154, 58, 90, 122};
    static const uint8_t from_x[4] = {50, 3, 88, 67}, from_y[4] = {10, 16, 20, 16}; // the stars that nothing covers
    static const uint8_t star_w[4] = {12, 14, 14, 14}, star_h[4] = {11, 10, 12, 7};
    uint32_t b = rd32(BACKS + 4 * TITLE_CLOUDS), map = rd32(b + 0x18);
    uint16_t pal[144];
    Star list[STARS_MAX];
    uint8_t *px = picture; // the rows from CLOUD_ROW on
    unpack(rd32(b + 8));
    untile(map, 30, (Box){0, CLOUD_ROW, 240, 160 - CLOUD_ROW}, px);
    colours(pal, TITLE_COLOURS, 144);
    uint16_t white[SKY_W];
    for (int x = 0; x < width; x++) white[x] = pal[CLOUD_WHITE];
    for (int y = ground + CLOUD_EDGE > from ? ground + CLOUD_EDGE : from; y < to; y++) put_row(tex, 0, y, white, width);
    for (int x = 0; x < width; x++) {
        int at = x + (width == 320 ? 48 : 7), sx = cloud[at / 32] + at % 32;
        bool on = false; // what is above the line belongs to another landscape
        for (int y = 0; y < CLOUD_EDGE && ground + y < to; y++) {
            int v = px[y * 240 + sx];
            if (v == CLOUD_LINE) on = true;
            if (on && ground + y >= from && v < 144) put(tex, x, ground + y, pal[v]);
        }
    }
    for (int i = stars(list, width, ground, 3); i--;) {
        int k = list[i].kind == 1 && i % 2 ? 3 : list[i].kind;
        for (int y = 0; y < star_h[k]; y++)
            for (int x = 0; x < star_w[k] && list[i].y + y >= from && list[i].y + y < to; x++) {
                int v = px[(from_y[k] + y) * 240 + from_x[k] + x];
                if (v != CLOUD_WHITE && v < 144) put(tex, list[i].x + x, list[i].y + y, pal[v]);
            }
    }
}

void art_scene(int tex, int width, int ground, int from, int to) {
    if (from_rom) {
        if (from < ground + CLOUD_EDGE) landscape(tex, width, ground, from, to);
        if (to > ground) clouds(tex, width, ground, from, to);
        return;
    }
    for (int y = from; y < to; y++) {
        int k = y / 12;
        fill(tex, (Box){0, y, width, 1}, RGB5(16 + k / 2 > 24 ? 24 : 16 + k / 2, 22 + k / 2 > 29 ? 29 : 22 + k / 2, 31));
    }
    if (to == 240) clouds_simple(tex, width, ground);
}

// The golden edge along the top of the game select screen.
void art_chain(int tex, int from, int to) {
    if (!from_rom) return;
    for (int y = 0; y < 16; y++)
        for (int x = from; x < to; x++) {
            uint8_t v = chain[y * 240 + x % 240];
            if (v) put(tex, x, y, art.box_pal[v & 15]);
        }
}

void art_logo(bool compact) {
    // The notice window starts below row 137. Use a separately resampled logo there.
    const int w = compact ? sizeof notice_cn[0] : sizeof title_cn[0];
    const int h = compact ? sizeof notice_cn / sizeof notice_cn[0] : sizeof title_cn / sizeof title_cn[0];
    const int x = (400 - w) / 2, y = 8;
    const uint16_t *pal = compact ? notice_cn_pal : title_cn_pal;
    Box clip = draw_cut((Box){x, y, w, h});
    for (int j = clip.y; j < clip.y + clip.h; j++) {
        const uint8_t *row = compact ? notice_cn[j - y] : title_cn[j - y];
        for (int i = clip.x; i < clip.x + clip.w; i++)
            if (row[i - x]) put(UI_TEX_TOP, i, j, pal[row[i - x]]);
    }
}

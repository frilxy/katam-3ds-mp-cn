// The pieces that the menu is made of: from the title and game select screens in the player's ROM,
// or simple shapes of the same size when there is no ROM yet.
#include "ui_int.h"
#include <string.h>

enum {
    BACKS = 0x082D7850,      // full screen pictures
    ROOM_BACKS = 0x08D64A24, // the same for rooms; the tiles have no index offset
    LAKE = 0x1C,             // of ROOM_BACKS: the landscape of the title, 360 pixels wide
    TITLE_CLOUDS = 0xE2,     // of BACKS
    TITLE_LOGO = 0xCF,
    TITLE_CHAIN = 0xE1,
    LINK_TEXT = 0x13B,       // the window with a golden rim
    TITLE_COLOURS = 0x081F46D8, // for pictures without colours of their own
    BOX_COLOURS = 0x0821723C, // of the chain too
    GOLD = 0x084BE0EC,
    HEAD_COLOURS = 0x084BE10C,
    GREY = 0x084BE12C,
    FILLED_COLOURS = 0x084BE18C,
    ICON_W = 24,
    CLOUD_ROW = 128, CLOUD_ROWS = 32, CLOUD_SKY = 0x87, // the colour above the clouds
    ANIMS = 0x083B909C,
};

Art art;
static uint8_t pool[80000]; // all Pic.px
static size_t used;
static bool from_rom;
static uint8_t tiles[0x7080];
static uint8_t picture[240 * 160];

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

// Pixel (x, y) of a tilemap over `tiles`: colour number, palette in the high half.
static uint8_t pixel(uint32_t map, int wide, int x, int y) {
    unsigned e = rd16(map + 2u * (unsigned)(y / 8 * wide + x / 8)), fx = (unsigned)x & 7, fy = (unsigned)y & 7;
    if (e & 0x400) fx ^= 7;
    if (e & 0x800) fy ^= 7;
    unsigned at = (e & 0x3FF) * 32 + fy * 4 + fx / 2;
    unsigned v = at < sizeof tiles ? tiles[at] >> (fx % 2 * 4) & 15 : 0;
    return (uint8_t)(v ? v | (e >> 12) << 4 : 0);
}

bool art_page(unsigned index, uint8_t *px, int rows) {
    uint32_t b = rd32(BACKS + 4 * index), map = rd32(b + 0x18);
    int w = rd16(b), h = rd16(b + 2) * 8;
    if (w != 30 || !unpack(rd32(b + 8))) return false;
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < 240; x++) px[y * 240 + x] = y < h ? pixel(map, w, x, y) : 0;
    return true;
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
        for (int i = 0; i < wh[0] * wh[1] * 64; i++) {
            unsigned t = (a2 & 0x3FF) + (unsigned)i / 64;
            const uint8_t *px = t < s.tiles ? rom_span(rd32(ANIMS + 16) + 32 * (s.tile + t), 32) : NULL;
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
        copy(&art.number[i], 0, picture, 208, (Box){22, 3, 33, 13});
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

static void rom_windows(void) {
    art_sprite(&art.frame, ANIM_MENU_BARS, 5, 0, 93, 32);
    for (int i = 0; i < 10; i++) art_sprite(&art.filled[i], ANIM_CURSOR, 0x0D + (unsigned)i, 0, 0, 9);
    art_page(LINK_TEXT, picture, 56);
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
static uint8_t logo[240 * 128], chain[240 * 16];
static uint16_t logo_pal[256];

static void rom_logo(void) {
    art_page(TITLE_LOGO, logo, 128);
    colours(logo_pal, rd32(rd32(BACKS + 4 * TITLE_LOGO) + 0x10), 256);
    art_page(TITLE_CHAIN, chain, 16);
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

static void clouds_simple(int tex, int width, int ground) {
    static const char star[7][8] = {"...#...", "...#...", "#######", ".#####.", "..###..", ".##.##.", ".#...#."};
    static const uint16_t tint[3] = {RGB5(31, 20, 28), RGB5(31, 22, 8), RGB5(15, 31, 4)};
    for (int x = 0; x < width; x++) {
        int d = x % 40 - 20, top = ground + d * d / 56;
        for (int y = top; y < 240; y++) put(tex, x, y, y == top ? RGB5(4, 12, 29) : y < top + 3 ? RGB5(22, 29, 31) : WHITE_);
    }
    for (int i = 0; i * 34 < width; i++)
        for (int k = 0; k < 49; k++)
            if (star[k / 7][k % 7] == '#') put(tex, 14 + i * 34 + k % 7, ground + 15 + i * 13 % 22 + k / 7, tint[i % 3]);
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
    for (int i = 0; i < 4; i++) art.number[i] = pic(33, 13);
    for (int i = 0; i < ICONS; i++) art.head[i] = pic(HEAD_CAP + 1 + HEAD_END, HEAD_H);
    art.frame = pic(187, 64);
    art.box = pic(28, 28);
    art.progress = pic(82, 18);
    for (int i = 0; i < 10; i++) art.filled[i] = pic(9 + 8 * i, 18);
}

void art_simple(void) {
    from_rom = false;
    sizes();
    simple_pieces();
}

bool art_from_rom(const MapMemory *mem) {
    rom_use(mem);
    if (rom_fits()) from_rom = true;
    return from_rom;
}

bool art_step(int step) {
    static void (*const part[])(void) = {sizes, rom_bars, rom_heads, rom_windows, rom_logo};
    part[step]();
    return step + 1 < (int)(sizeof part / sizeof *part);
}

static int fold(int v, int size) { // there and back again, so that an edge meets itself
    v %= 2 * size;
    if (v < 0) v += 2 * size;
    return v < size ? v : 2 * size - 1 - v;
}

void art_scene(int tex, int width, int ground, int from, int to) {
    if (!from_rom) {
        for (int y = from; y < to; y++) {
            int k = y / 12;
            fill(tex, (Box){0, y, width, 1}, RGB5(16 + k / 2 > 24 ? 24 : 16 + k / 2, 22 + k / 2 > 29 ? 29 : 22 + k / 2, 31));
        }
        if (to == 240) clouds_simple(tex, width, ground);
        return;
    }
    uint16_t pal[144];
    uint32_t b = rd32(ROOM_BACKS + 4 * LAKE), map = rd32(b + 0x18);
    int first = rd16(b + 0x14), sky = ground + 8 - 160;
    if (from < ground + 8) unpack(rd32(b + 8));
    colours(pal, rd32(b + 0x10), 128);
    for (int y = from; y < ground + 8 && y < to; y++)
        for (int x = 0; x < width; x++) {
            int v = pixel(map, 45, fold(x - (width > 360 ? width - 360 : 0), 360), fold(y - sky, 160)) - first;
            put(tex, x, y, pal[v > 0 && v < 128 ? v : 0]);
        }
    if (to <= ground) return;
    b = rd32(BACKS + 4 * TITLE_CLOUDS), map = rd32(b + 0x18);
    unpack(rd32(b + 8));
    colours(pal, TITLE_COLOURS, 144);
    for (int y = from > ground ? from : ground; y < to; y++)
        for (int x = 0; x < width; x++) {
            int row = y - ground < CLOUD_ROWS ? y - ground : 12 + (y - ground - 12) % 20;
            uint8_t v = pixel(map, 30, fold(x - (width - 240) / 2, 240), CLOUD_ROW + row);
            if (v && v != CLOUD_SKY && v < 144) put(tex, x, y, pal[v]);
        }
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

void art_logo(int x, int y) {
    if (!from_rom) {
        font_big(UI_TEX_TOP, x + 120 - font_big_width(5, "Kirby") / 2, y + 16, 5, "Kirby", RGB5(31, 19, 23), RGB5(8, 2, 6));
        font_big(UI_TEX_TOP, x + 120 - font_big_width(2, "& The Amazing Mirror") / 2, y + 90, 2, "& The Amazing Mirror", RGB5(31, 27, 8), RGB5(8, 2, 6));
        return;
    }
    const Pic p = {240, 128, logo};
    blit(UI_TEX_TOP, &p, (Box){0, 0, 240, 128}, x, y, logo_pal);
}

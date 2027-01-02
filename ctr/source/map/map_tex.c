// The two textures: the picture behind the map, and an atlas of everything drawn over it.
// Unpacking and drawing a new view is cut into steps small enough for one frame each.
#include "map_int.h"
#include "../ui/zh.h"
#include "../nametag.h"
#include "../../../port/core/paints.h"
#include <string.h>

enum {
    TILES = 0x0835AECC, // rooms and paths, 8 bpp
    TILES_COLOURS = 0x0835ADCC,
    PATH_AT = 0x0835EECC,
    PATH_DATA = 0x0835EEF8,
    PULSE_ROOM = 0x083610F2,
    PULSE_PATH = 0x08361158,
    KIND_NORMAL = 0x0836369C, // which tiles make up a room
    KIND_BIG = 0x083636A8,
    KIND_STAR = 0x083636D8,
    KIND_CHEST = 0x08363708,
    KIND_SHARD = 0x08363718,
    CHEST_TILES = 0x08D616E4,
    CHEST_COLOURS = 0x08D61280,
    SHARD_TILES = 0x08D612E4,
    SHARD_COLOURS = 0x08D6126C,
    SHARD_TURN = 0x08D61B20,

    BACKS = 0x082D7850,
    AREA_BACK_TILES = 0x08D611C8,
    AREA_BACK_COLOURS = 0x08D611F4,
    WORLD_BACK_TILES = 0x081E08FC,
    WORLD_BACK_COLOURS = 0x081E07FC,
    DOTS_COLOURS = 0x08359E84,
    DOTS_TILES = 0x08359EC4,
    DOTS_MAP = 0x0835A3CC,
    DOTS_DOORS = 0x08359C28,
    DOTS_LINE_PARTS = 0x08359DD8,
    DOTS_LINES = 0x08359DE8,

    UI_COLOURS = 0x08361DF4,
    UI_AREA_MAP = 0x08361E14,
    UI_TILES = 0x08362104,
    SIGNS = 0x08363748, // per language: 14 animations, 10-13 = arrows up, right, down, left
    LABELS = 0x08363898, // per language: 11 animations
    LANGUAGE = 0x08D60A80,

    HEADS = 0x08350AAC, // per ability
    HATS = 0x08350B30,
    HEAD_COLOURS = 0x08350A3C,
};

static uint16_t *back, *atlas;
static uint16_t dirty_from[MAP_TEX_COUNT], dirty_to[MAP_TEX_COUNT];
static uint8_t scratch[20480];
static uint8_t zorder[64]; // place in a texture tile -> x + 8 * y

Path path[PATHS];
int paths;
static uint8_t path_tile[64][4];
static int path_cells;

static uint16_t lut[256]; // colours of the room and path tiles, converted
static struct {
    uint32_t states;
    uint8_t count, colours, first;
    uint8_t state, wait;
} pulse[2];
static int shard_at, shard_wait;
static uint32_t shard_frame;
static uint16_t pulsing; // bit = room cell with colours that pulse

static View view;
static enum { STEP_LZ, STEP_BACK, STEP_DOTS, STEP_DOTS_2, STEP_PATHS, STEP_PATHS_2, STEP_ROOMS, STEP_ROOMS_2, STEP_TITLE, STEP_READY } step = STEP_READY;
static int back_row;
static Lz lz;
static KirbyView head_shown[MAP_PLAYERS];
static bool head_valid[MAP_PLAYERS];
static Box head_box[MAP_PLAYERS], title_box[2];

// --- Places in the atlas --------------------------------------------------------

Box cell_room(int c) { return c < CELL_BIG ? (Box){c * 16, 64, 16, 16} : (Box){(c - CELL_BIG) * 32, 0, 32, 32}; }
Box cell_head(int s) { return (Box){320 + s * 32, 0, 32, 32}; }
Box cell_corner(bool chosen) { return (Box){448 + chosen * 8, 0, 8, 8}; }
Box cell_small(int c) { return (Box){464 + c * 8, 0, 8, 8}; }
Box cell_shrunk(int c) { return c < CELL_CHEST ? (Box){416 + (c - CELL_STAR) * 16, 64, 16, 16} : (Box){448 + (c - CELL_CHEST) * 16, 8, 16, 16}; }
Box cell_treasure(int size) {
    static const Box at[] = {{464, 64, 16, 16}, {480, 64, 8, 8}, {488, 64, 6, 6}};
    return at[size];
}
Box cell_path(int i) { return (Box){i % 32 * 16, 32 + i / 32 * 16, 16, 16}; }
Box cell_side(bool right) { return (Box){48 + right * 32, 64, 32, 16}; }
Box cell_title(bool world) { return world ? (Box){288, 64, 128, 16} : (Box){112, 64, 176, 16}; }
Box cell_label(int i) { return (Box){i % 10 * 48, 80 + i / 10 * 8, 48, 8}; }
Box cell_badge(int area) { return (Box){48 + area * 16, 88, 11, 8}; }
Box cell_area_tag(int area) { return (Box){(area - 1) * 40, 240, 40, 16}; }
Box cell_exit(int dir, bool fresh) { return (Box){(dir + fresh * 8) * 16, 96, 16, 16}; }
Box cell_tag(int slot) { return (Box){slot * 80, 112, 80, 16}; }
Box cell_note(int line) { return (Box){line * 144, 128, 144, 16}; }
Box cell_button(int b) {
    static const uint16_t x[BTN_COUNT] = {0, 48, 136, 184, 216}, w[BTN_COUNT] = {41, 82, 41, 30, 41};
    return (Box){x[b], 144, w[b], 32}; // AREA takes the place of two
}

// --- Pixels -----------------------------------------------------------------------

typedef uint32_t __attribute__((may_alias)) Pair;

static uint16_t rgba(uint16_t c) { return (uint16_t)(c << 11 | (c & 0x3E0) << 1 | (c >> 9 & 0x3E) | 1); }

static void dirty(int tex, int from, int to) {
    if (dirty_from[tex] == dirty_to[tex]) dirty_from[tex] = (uint16_t)from, dirty_to[tex] = (uint16_t)to;
    if (from < dirty_from[tex]) dirty_from[tex] = (uint16_t)from;
    if (to > dirty_to[tex]) dirty_to[tex] = (uint16_t)to;
}

static void touch_cell(Box c) { dirty(MAP_TEX_ATLAS, c.y & ~7, (c.y + c.h + 7) & ~7); }

static uint16_t *texel(int x, int y) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return atlas + ((y >> 3) * (MAP_ATLAS_W / 8) + (x >> 3)) * 64 + spread[x & 7] + 2 * spread[y & 7];
}

void atlas_put(int x, int y, uint16_t c) {
    if (x >= 0 && x < MAP_ATLAS_W && y >= 0 && y < MAP_ATLAS_H) *texel(x, y) = rgba(c);
}

static void clear(Box c) {
    for (int y = c.y; y < c.y + c.h; y++)
        for (int x = c.x; x < c.x + c.w; x++) *texel(x, y) = 0;
    touch_cell(c);
}

static Box visible(Box c) { // the pixels in use, from the corner of the cell
    int x0 = c.w, y0 = c.h, x1 = 0, y1 = 0;
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++) {
            if (!*texel(c.x + x, c.y + y)) continue;
            if (x < x0) x0 = x;
            if (y < y0) y0 = y;
            if (x >= x1) x1 = x + 1;
            if (y >= y1) y1 = y + 1;
        }
    return x1 ? (Box){x0, y0, x1 - x0, y1 - y0} : (Box){0, 0, 0, 0};
}
Box tex_head_box(int slot) { return head_box[slot]; }
Box tex_title_box(bool world) { return title_box[world]; }

// A 4 bpp tile with the flip bits of a tilemap entry. Colour 0 is left out if `see_through`.
static void tile4(uint16_t *out, const uint8_t *px, unsigned entry, const uint16_t pal[16], bool see_through) {
    unsigned flip = (entry & 0x400 ? 7 : 0) | (entry & 0x800 ? 56 : 0);
    if (!see_through) { // two pixels next to each other come from one byte
        Pair *pair = (Pair *)(void *)out;
        unsigned first = flip & 1 ? 4 : 0;
        for (int i = 0; i < 32; i++) {
            unsigned v = px[(zorder[2 * i] ^ flip) >> 1];
            pair[i] = pal[v >> first & 15] | (uint32_t)pal[v >> (4 - first) & 15] << 16;
        }
        return;
    }
    for (int i = 0; i < 64; i++) {
        unsigned at = zorder[i] ^ flip, v = px[at >> 1] >> ((at & 1) * 4) & 15;
        if (v) out[i] = pal[v];
    }
}

static void tile8(int x, int y, const uint8_t *px) {
    Pair *out = (Pair *)(void *)texel(x, y);
    for (int i = 0; i < 32; i++) { // two pixels next to each other are together in a texture tile as well
        const uint8_t *p = px + zorder[2 * i];
        out[i] = lut[p[0]] | (uint32_t)lut[p[1]] << 16;
    }
}

static const uint8_t *tile8_data(uint8_t t) {
    static const uint8_t none[64];
    uint32_t a = t >= 0x80 && t < 0x90 ? CHEST_TILES + 64u * (t - 0x80u)
                 : t >= 0x90 && t < 0x94 ? SHARD_TILES + 256u * shard_frame + 64u * (t - 0x90u)
                                         : TILES + 64u * t;
    const uint8_t *p = t ? rom_span(a, 64) : none;
    return p ? p : none;
}

static void colours(uint16_t *out, uint32_t from, int n) {
    for (int i = 0; i < n; i++) out[i] = rgba(rd16(from + 2u * (unsigned)i));
}

// --- Rooms and paths --------------------------------------------------------------

static uint8_t room_tile(int cell, int i) {
    static const uint32_t at[] = {KIND_NORMAL, KIND_BIG, KIND_STAR, KIND_CHEST, KIND_SHARD};
    static const uint8_t first[] = {CELL_NORMAL, CELL_BIG, CELL_STAR, CELL_CHEST, CELL_SHARD};
    int k = 4;
    while (cell < first[k]) k--;
    return rd8(at[k] + (unsigned)((cell - first[k]) * (k ? 16 : 4) + i));
}

// A star, chest or shard room as large as a normal one, for the small scale: the same rim, and in it a smaller picture.
static uint16_t shrunk_pixel(int cell, int x, int y) {
    static const char star[10][11] = {
        "....bb....", "...bccb...", "...bceb...", "bbbbeebbbb", "bcceeeeeeb", ".bceeeeeb.", "..beeeeb..", ".beebbeeb.", ".beb..beb.", ".bb....bb."};
    static const char shard[4][8][9] = { // the four pictures of the turning shard in the game's colours of it
        {".443344.", "46866594", "48665864", ".466554.", ".765597.", "..7597..", "..7997..", "...77..."},
        {"..4334..", ".466584.", ".486654.", ".465594.", "..7557..", "..7597..", "...77...", "...77..."},
        {"...44...", "..4664..", "..4864..", "..4654..", "..7557..", "...99...", "...77...", "...77..."},
        {"...44...", "...55...", "...66...", "...88...", "...99...", "...44...", "...77...", "...77..."}};
    const Box c = cell_room(cell);
    int fx = x < 8 ? x : x + 16, fy = y < 8 ? y : y + 16; // the corners of the large room
    const bool inside = x > 2 && x < 13 && y > 2 && y < 13;
    if (cell >= CELL_SHARD && x > 1 && x < 14 && y > 1 && y < 14 && !inside) { // the edge of the hollow
        if (x + y == 15) return *texel(c.x + 4, c.y + 4);
        return x + y < 15 ? *texel(c.x + 10, c.y + 6) : *texel(c.x + 10, c.y + 24);
    }
    if (!inside) return *texel(c.x + fx, c.y + fy);
    if (cell >= CELL_SHARD) {
        char p = x > 3 && x < 12 && y > 3 && y < 12 ? shard[shard_frame & 3][y - 4][x - 4] : '.';
        return p == '.' ? lut[0x52] : lut[0x50 + p - '0'];
    }
    if (cell == CELL_CHEST) {
        if (x > 4 && x < 11 && y > 4 && y < 11) return *texel(c.x + 16, c.y + 16);
        return *texel(c.x + fx, c.y + fy);
    }
    switch (star[y - 3][x - 3]) {
    case 'b': return *texel(c.x + 15, c.y + 3);
    case 'c': return *texel(c.x + 16, c.y + 5);
    case 'e': return *texel(c.x + 16, c.y + 16);
    }
    return *texel(c.x + 4, c.y + 4);
}

static void draw_room(int cell, bool shard_only) {
    Box c = cell_room(cell);
    int n = c.w / 8;
    for (int i = 0; i < n * n; i++) {
        uint8_t t = room_tile(cell, i);
        if (shard_only && (t < 0x90 || t >= 0x94)) continue;
        tile8(c.x + i % n * 8, c.y + i / n * 8, tile8_data(t));
    }
    if (cell < CELL_BIG) { // for the small scale: the four corners, so the rim stays whole
        Box to = cell_small(cell);
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) *texel(to.x + x, to.y + y) = *texel(c.x + (x < 4 ? x : x + 8), c.y + (y < 4 ? y : y + 8));
        touch_cell(to);
    } else if (cell >= CELL_STAR) {
        Box to = cell_shrunk(cell);
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) *texel(to.x + x, to.y + y) = shrunk_pixel(cell, x, y);
        touch_cell(to);
    }
    touch_cell(c);
}

static void draw_paths(void) {
    for (int i = 0; i < path_cells; i++) {
        Box c = cell_path(i);
        for (int k = 0; k < 4; k++) tile8(c.x + k % 2 * 8, c.y + k / 2 * 8, tile8_data(path_tile[i][k]));
    }
    if (path_cells) dirty(MAP_TEX_ATLAS, 32, 64);
}

static void find_paths(uint8_t area) {
    paths = path_cells = 0;
    if (!area_map_found(area)) return;
    rl_all(PATH_DATA + rd32(PATH_AT + 4u * area), scratch, 128 * 128);
    for (int i = area_first[area]; i < area_first[area] + area_count[area]; i++) { // rooms are drawn on their own
        int n = rooms[i].type == ROOM_NORMAL ? 2 : 4;
        for (int k = 0; k < n; k++) memset(scratch + (rooms[i].row + k) * 128 + rooms[i].col, 0, (size_t)n);
    }
    for (int y = 0; y < 128; y += 2) {
        for (int x = 0; x < 128; x += 2) {
            const uint8_t *p = scratch + y * 128 + x;
            uint8_t t[4] = {p[0], p[1], p[128], p[129]};
            if (!(t[0] | t[1] | t[2] | t[3]) || paths == PATHS) continue;
            int c = 0;
            while (c < path_cells && memcmp(path_tile[c], t, 4)) c++;
            if (c == path_cells) {
                if (c == 64) continue;
                memcpy(path_tile[path_cells++], t, 4);
            }
            path[paths++] = (Path){(uint8_t)(x / 2), (uint8_t)(y / 2), (uint8_t)c};
        }
    }
}

static void pulse_colours(int p) {
    uint32_t s = pulse[p].states + (2u + 2u * pulse[p].colours) * pulse[p].state;
    colours(lut + pulse[p].first, s + 2, pulse[p].colours);
}

static bool pulse_step(int p) {
    uint32_t size = 2u + 2u * pulse[p].colours;
    if (++pulse[p].wait <= rd16(pulse[p].states + size * pulse[p].state)) return false;
    pulse[p].wait = 0;
    pulse[p].state = (uint8_t)((pulse[p].state + 1) % pulse[p].count);
    pulse_colours(p);
    return true;
}

static bool shard_step(void) {
    if (--shard_wait > 0) return false;
    unsigned f = rd8(SHARD_TURN + 2u * (unsigned)shard_at);
    if (f == 0xFF || shard_at > 63) shard_at = 0, f = rd8(SHARD_TURN);
    shard_wait = rd8(SHARD_TURN + 2u * (unsigned)shard_at + 1);
    shard_at++;
    bool turned = shard_frame != (f & 3);
    shard_frame = f & 3;
    return turned;
}

bool tex_animate(void) {
    if (view.kind != VIEW_AREA || step != STEP_READY) return false;
    bool turned = shard_step(), rooms_new = pulse_step(0), paths_new = pulse_step(1);
    if (paths_new) draw_paths();
    for (int c = 0; c < CELL_ROOMS; c++)
        if (rooms_new && pulsing >> c & 1) draw_room(c, false);
        else if (turned && c >= CELL_SHARD) draw_room(c, true);
    return turned || rooms_new || (paths_new && paths);
}

// --- Preparing a view ---------------------------------------------------------------

static uint32_t back_of(View v) { return rd32(BACKS + 4u * (v.kind == VIEW_WORLD ? 0xB6u : 0xB7u + v.area)); }

void tex_view(View v) {
    view = v;
    paths = path_cells = 0;
    back_row = 0;
    lz_begin(&lz, v.kind == VIEW_WORLD ? WORLD_BACK_TILES : rd32(AREA_BACK_TILES + 4u * v.area), scratch, sizeof scratch);
    step = STEP_LZ;
}

void tex_world_changed(void) {
    if (view.kind == VIEW_WORLD && step >= STEP_DOTS) tex_view(view);
}

void tex_area_changed(void) {
    if (view.kind == VIEW_AREA && step == STEP_READY) step = STEP_PATHS;
}

static uint16_t *back_tile(int x, int y) { return back + (y * (MAP_BACK_W / 8) + x) * 64; }

static void back_rows(int rows) {
    uint16_t pal[8][16];
    uint32_t map = rd32(back_of(view) + 0x18);
    colours(pal[0], view.kind == VIEW_WORLD ? WORLD_BACK_COLOURS : rd32(AREA_BACK_COLOURS + 4u * view.area) + 0x100, 128);
    dirty(MAP_TEX_BACK, back_row * 8, (back_row + rows) * 8);
    for (; rows && back_row < 22; rows--, back_row++) {
        for (int x = 0; x < 32; x++) {
            unsigned e = rd16(map + 2u * (unsigned)(back_row * 32 + x)), t = e & 0x3FF;
            if (t * 32 + 32 > sizeof scratch) t = 0;
            tile4(back_tile(x, back_row), scratch + t * 32, e, pal[e >> 12 & 7], false);
        }
    }
}

// Doors and the lines between them. The game starts with all lines and takes away the missing ones.
static void draw_dots(void) {
    uint16_t pal[2][16], map[640];
    unsigned part = 0;
    colours(pal[0], DOTS_COLOURS, 32);
    for (unsigned i = 0; i < 640; i++) map[i] = rd16(DOTS_MAP + 2 * i);
    for (unsigned d = 1; d < DOORS; d++) {
        for (unsigned n = rd8(DOTS_LINE_PARTS + d); n && part < 64; n--, part++) {
            unsigned at = rd16(DOTS_LINES + 4 * part), len = rd16(DOTS_LINES + 4 * part + 2);
            for (; !(known.lines >> d & 1) && len && at < 640; at++, len--) map[at] = 0;
        }
    }
    for (unsigned d = 1; d < DOORS; d++) {
        unsigned at = rd16(DOTS_DOORS + 2 * d);
        if (at < 640) map[at] = known.doors >> d & 1 ? 5 : 6;
    }
    for (int i = 0; i < 640; i++) {
        unsigned t = map[i] & 0x3FF;
        if (t && t * 32 + 32 <= sizeof scratch) tile4(back_tile(i % 32, i / 32), scratch + t * 32, map[i], pal[map[i] >> 12 & 1], true);
    }
    dirty(MAP_TEX_BACK, 0, 176);
}

static void ui_tiles(Box to, uint32_t map_at, int col, int row, uint32_t tiles, unsigned base) {
    static uint8_t map[1280], px[8192];
    uint16_t pal[16];
    Lz z;
    lz_begin(&z, map_at, map, sizeof map);
    lz_step(&z, sizeof map);
    lz_begin(&z, tiles, px, sizeof px);
    lz_step(&z, sizeof px);
    colours(pal, UI_COLOURS, 16);
    clear(to);
    for (int i = 0; i < to.w / 8 * 2; i++) {
        int x = i % (to.w / 8), y = i / (to.w / 8), at = 2 * ((row + y) * 32 + col + x);
        unsigned e = map[at] | (unsigned)map[at + 1] << 8, t = (e & 0x3FF) - base;
        if (t * 32 + 32 <= sizeof px) tile4(texel(to.x + x * 8, to.y + y * 8), px + t * 32, e, pal, true);
    }
}

static const char *const area_title[AREAS] = {
    "教学区域", "地区1 彩虹大道", "地区2 月光大厦", "地区3 卷心菜洞窟", "地区4 芥末山", "地区5 胡萝卜城堡",
    "地区6 橄榄海洋", "地区7 薄荷宫殿", "地区8 萝卜遗迹", "地区9 糖果星座", "次元之镜"
};

bool tex_step(void) {
    switch (step) {
    case STEP_LZ:
        if (lz_step(&lz, 4096)) step = STEP_BACK;
        break;
    case STEP_BACK:
        back_rows(4);
        if (back_row >= 22) step = view.kind == VIEW_WORLD ? STEP_DOTS : view.kind == VIEW_AREA ? STEP_PATHS : STEP_READY;
        break;
    case STEP_DOTS:
        lz_begin(&lz, DOTS_TILES, scratch, sizeof scratch);
        lz_step(&lz, sizeof scratch);
        step = STEP_DOTS_2;
        break;
    case STEP_DOTS_2:
        draw_dots();
        step = STEP_READY;
        break;
    case STEP_PATHS:
        find_paths(view.area);
        step = STEP_PATHS_2;
        break;
    case STEP_PATHS_2:
        draw_paths();
        step = STEP_ROOMS;
        break;
    case STEP_ROOMS:
        colours(lut + 0x40, CHEST_COLOURS + 10u * view.area, 5);
        for (int c = 0; c < CELL_STAR; c++) draw_room(c, false);
        step = STEP_ROOMS_2;
        break;
    case STEP_ROOMS_2:
        for (int c = CELL_STAR; c < CELL_ROOMS; c++) draw_room(c, false);
        step = STEP_TITLE;
        break;
    case STEP_TITLE:
        tex_text(cell_title(false), area_title[view.area], NULL);
        title_box[0] = visible(cell_title(false));
        step = STEP_READY;
        break;
    case STEP_READY:
        break;
    }
    return step == STEP_READY;
}

// --- Kirbys, letters, signs -----------------------------------------------------------

static void head_colours(const KirbyView *k, StillKirby *still) {
    Anim own = rd_anim(HEAD_COLOURS + 4u * k->ability);
    uint16_t pal[16] = {0};
    if (k->ability == 17 && k->color == 2) own = (Anim){0x201, 2};
    if (own.anim && k->ufo) {
        kirby_still(k->color, true, still);
        if (paint_is_ours(k->color)) return;
        own.variant = (uint8_t)(own.variant + k->color);
        sprite_palette(own, still->pal[0]);
        return;
    }
    kirby_still(k->color, false, still);
    if (!own.anim) return;
    sprite_palette(own, pal); // the last four are the ability's
    for (int r = 0; r < still->rows; r++) memcpy(still->pal[r] + 12, pal + 12, 4 * sizeof *pal);
}

bool tex_heads(const KirbyView k[MAP_PLAYERS]) {
    for (int s = 0; s < MAP_PLAYERS; s++) {
        KirbyView *was = &head_shown[s];
        if (head_valid[s] && was->ability == k[s].ability && was->color == k[s].color && was->ufo == k[s].ufo) continue;
        *was = k[s];
        head_valid[s] = true;
        StillKirby still;
        Box c = cell_head(s);
        Anim hat = rd_anim(HATS + 4u * k[s].ability);
        clear(c);
        head_colours(&k[s], &still);
        sprite_draw_still(rd_anim(HEADS + 4u * k[s].ability), &still, c, c.x + HEAD_X, c.y + HEAD_Y);
        if (hat.anim) sprite_draw(hat, NULL, c, c.x + HEAD_X, c.y + HEAD_Y);
        head_box[s] = visible(c);
        return true;
    }
    return false;
}

// Names use the original small font for ASCII and 12px Chinese glyphs for Han.
// Both have a one-pixel outline.
static int draw_text(Box cell, const char *s, const uint8_t *rgb, bool button) {
    uint16_t body[180] = {0};
    uint16_t in[180] = {0}, edge = rgb ? 0 : 0x7FFF;
    const int letters = rgb ? name_letters(s) : 0;
    const char *end = s + strlen(s);
    int w = 1, letter = 0;
    while (s < end) {
        const uint16_t *g = zh_columns(s, (size_t)(end - s));
        const bool chinese = g != NULL;
        int n = chinese ? 12 : text_columns(*s, &g);
        if (w + n + 1 > cell.w) break;
        const uint8_t *c = rgb && *s != ' ' ? name_letter(rgb, letter++, letters) : rgb;
        for (int i = 0; i < n; i++) {
            body[w + i] = (uint16_t)(g[i] << (rgb || chinese ? 1 : 4));
            in[w + i] = c ? (uint16_t)(c[0] >> 3 | c[1] >> 3 << 5 | c[2] >> 3 << 10) : 0;
        }
        w += n + (n ? 1 : 0);
        s += chinese ? 3 : 1;
    }
    if (button) {
        cell.x += (cell.w - w) / 2;
        cell.y += (cell.h - 14) / 2;
    } else clear(cell);
    for (int x = 0; x < w; x++) {
        unsigned near = body[x] | body[x + 1] | (x ? body[x - 1] : 0u);
        near |= near << 1 | near >> 1;
        // 12px Chinese names need all 12 rows plus the one-pixel outline.
        for (int y = 0; y < 14; y++) {
            if (body[x] >> y & 1) atlas_put(cell.x + x, cell.y + y, in[x]);
            else if (near >> y & 1) atlas_put(cell.x + x, cell.y + y, edge);
        }
    }
    return w > 1 ? w : 0;
}

int tex_text(Box cell, const char *s, const uint8_t *rgb) {
    return draw_text(cell, s, rgb, false);
}

// A 12 px Chinese area name in an orange tag, as the four player bars on the
// lower screen show it. The original 8 px pills say AREA-1 and are too short.
static bool tag_inside(int x, int y) {
    int dx = x < 4 ? 3 - x : x >= 36 ? x - 36 : 0;
    int dy = y < 4 ? 3 - y : y >= 12 ? y - 12 : 0;
    return dx * dx + dy * dy <= 9;
}

static void tag_text(Box cell, const char *s) {
    uint16_t body[64] = {0};
    const char *end = s + strlen(s);
    int w = 1;
    while (s < end) {
        const uint16_t *g = zh_columns(s, (size_t)(end - s));
        const bool chinese = g != NULL;
        const int n = chinese ? 12 : text_columns(*s, &g);
        if (w + n + 1 > (int)(sizeof body / sizeof *body)) break;
        for (int i = 0; i < n; i++)
            body[w + i] = (uint16_t)(g[i] << (chinese ? 1 : 4));
        w += n + 1;
        s += chinese ? 3 : 1;
    }
    int x0 = cell.x + (cell.w - w) / 2, y0 = cell.y + 1;
    for (int x = 0; x < w; x++) {
        unsigned near = body[x] | body[x + 1] | (x ? body[x - 1] : 0u);
        near |= near << 1 | near >> 1;
        for (int y = 0; y < 14; y++) {
            if (body[x] >> y & 1) atlas_put(x0 + x, y0 + y, 0x7FFF);
            else if (near >> y & 1) atlas_put(x0 + x, y0 + y, 0x0022);
        }
    }
}

static void draw_area_tag(Box cell, int area) {
    static const char *const text[] = {
        "", "地区1", "地区2", "地区3", "地区4", "地区5", "地区6", "地区7", "地区8", "地区9"
    };
    clear(cell);
    for (int y = 0; y < cell.h; y++)
        for (int x = 0; x < cell.w; x++) {
            if (!tag_inside(x, y)) continue;
            bool edge = !tag_inside(x - 1, y) || !tag_inside(x + 1, y) ||
                        !tag_inside(x, y - 1) || !tag_inside(x, y + 1);
            atlas_put(cell.x + x, cell.y + y, edge ? 0x01B8 : y == 1 ? 0x02FF : 0x025F);
        }
    tag_text(cell, text[area]);
}

// A blue button: the corners of the game's SELECT sign with a longer and higher middle.
static void draw_button(int b, const char *s) {
    Box c = cell_button(b), sign = {0, 176, 48, 16};
    int left = c.x + 1, w = c.w - 2, h = c.h;
    ui_tiles(sign, UI_AREA_MAP, 0, 18, UI_TILES, 0x80);
    clear(c);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int cx = x < w - 1 - x ? x : w - 1 - x, cy = y < h - 1 - y ? y : h - 1 - y;
            uint16_t v = rgba(rd16(UI_COLOURS + 6));
            if (cx < 4 && cy < 4) v = *texel(sign.x + 9 + cx, sign.y + 1 + cy);
            else if (!cx || !cy) v = rgba(0x7FFF);
            if (cx == 3 && cy == 3) v = rgba(rd16(UI_COLOURS + 6));
            *texel(left + x, c.y + y) = v;
        }
    }
    if (*s) draw_text(c, s, NULL, true);
}

// The closed chest of the levels: as it is for a big room, and drawn smaller for the others.
static void draw_treasures(void) {
    static const char *const art[2][8] = {
        {"########", "#yrrrry#", "#gddddg#", "#yggggy#", "#rd##dr#", "#gryyrg#", "#oooooo#", "########"},
        {"######", "#rrrr#", "#dddd#", "#y##y#", "#rggr#", "######"}};
    static const struct { char c; uint16_t bgr; } ink[] = {{'#', 0}, {'y', 0x43FF}, {'g', 0x031F}, {'o', 0x01BA}, {'r', 0x001F}, {'d', 0x0014}};
    uint16_t pal[16];
    Box c = cell_treasure(0);
    sprite_palette((Anim){0x2D2, 2}, pal);
    sprite_draw((Anim){0x2D2, 2}, pal, c, c.x + 8, c.y + 6);
    for (int k = 0; k < 2; k++) {
        c = cell_treasure(k + 1);
        for (int y = 0; y < c.h; y++)
            for (int x = 0; x < c.w; x++)
                for (unsigned i = 0; i < sizeof ink / sizeof *ink; i++)
                    if (art[k][y][x] == ink[i].c) atlas_put(c.x + x, c.y + y, ink[i].bgr);
    }
}

// An arrow that points into an open door.
static void draw_door(void) {
    static const char door[23][30] = {
        ".............############....",
        ".............#YYYYYYYYYYY#...",
        ".............#YYYYYYYYYYY##..",
        ".............#YYDDDDDDDOOO##.",
        ".............#YYDDDDDDDOOOo#.",
        ".............#YYDDDDDDDOOOoo#",
        "......##.....#YYDDDDDDDOOOoo#",
        "......#W#....#YYDDDDDDDOOOoo#",
        "......#WW#...#YYDDDDDDDOOOoo#",
        "#######WWW#..#YYDDDDDDDOOOoo#",
        "#WWWWWWWWWW#.#YYDDDDDDDOOOoo#",
        "#WWWWWWWWWWW##YYDDDDDDD##Ooo#",
        "#WWWWWWWWWWW##YYDDDDDDD##Ooo#",
        "#WWWWWWWWWW#.#YYDDDDDDDOOOoo#",
        "#######WWW#..#YYDDDDDDDOOOoo#",
        "......#WW#...#YYDDDDDDDOOOoo#",
        "......#W#....#YYDDDDDDDOOOoo#",
        "......##.....#YYDDDDDDDOOOoo#",
        ".............#YYDDDDDDDOOOoo#",
        ".............#YYDDDDDDDOOOoo#",
        ".............###########OOoo#",
        ".......................#OOoo#",
        ".......................######"};
    static const struct { char c; uint16_t bgr; } ink[] = {{'#', 0}, {'W', 0x7FFF}, {'Y', 0x237F}, {'O', 0x025F}, {'o', 0x0178}, {'D', 0x2022}};
    const int high = sizeof door / sizeof *door, wide = sizeof *door - 1;
    const Box b = cell_button(BTN_LEAVE);
    for (int y = 0; y < high; y++)
        for (int x = 0; x < wide; x++)
            for (unsigned i = 0; i < sizeof ink / sizeof *ink; i++)
                if (door[y][x] == ink[i].c) atlas_put(b.x + (b.w - wide) / 2 + x, b.y + (b.h - high) / 2 + y, ink[i].bgr);
}

// A triangle to tap, towards its side of the screen: the blue of the buttons with their white edge. The game's own L and
// R signs would ask for the shoulder buttons, which do nothing here.
static void draw_side(bool right) {
    enum { ROWS = 14, WIDE = 13 }; // the blue: two pixels wider with each row towards the middle
    const Box c = cell_side(right);
    clear(c);
    for (int y = -1; y <= ROWS; y++)
        for (int x = -1; x <= WIDE; x++) {
            bool blue = false, near = false;
            for (int k = 0; k < 9; k++) {
                const int px = x + k % 3 - 1, py = y + k / 3 - 1, in = py < ROWS - 1 - py ? py : ROWS - 1 - py;
                const bool on = py >= 0 && py < ROWS && px < WIDE && px >= WIDE - 1 - 2 * in;
                near |= on, blue |= on && k == 4;
            }
            if (near) atlas_put(right ? c.x + c.w - 2 - x : c.x + 1 + x, c.y + 1 + y, blue ? rd16(UI_COLOURS + 6) : 0x7FFF);
        }
}

static void draw_signs(void) {
    static const char bend[6][7] = {"######", "#oooo#", "#o####", "#o#   ", "#o#   ", "###   "};
    uint32_t signs = SIGNS + 56u * (rd16(LANGUAGE) % 6u), labels = LABELS + 44u * (rd16(LANGUAGE) % 6u);
    uint16_t pal[2][16] = {{0}};
    sprite_palette(rd_anim(signs), pal[0]);
    memcpy(pal[1], pal[0], sizeof pal[1]);
    pal[1][13] = pal[0][2], pal[1][14] = pal[0][3]; // the orange of a room not visited yet
    for (int i = 0; i < 11; i++) {
        Box c = cell_label(i);
        sprite_draw(rd_anim(labels + 4u * (unsigned)i), pal[0], c, c.x + 24, c.y + 4);
    }
    for (int a = 1; a <= 9; a++) { // the start of the label and the number at its end, in the middle
        Box from = cell_label(a + 1), to = cell_badge(a);
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 11; x++) *texel(to.x + x, to.y + y) = *texel(from.x + x + (x < 3 ? 4 : x < 8 ? 32 : 33), from.y + y);
    }
    for (int fresh = 0; fresh < 2; fresh++) {
        for (int d = 0; d < 8; d++) {
            Box c = cell_exit(d, fresh);
            if (d % 2 == 0) {
                sprite_draw(rd_anim(signs + 4u * (10u + (unsigned)d / 2)), pal[fresh], c, c.x + 8, c.y + 8);
                continue;
            }
            for (int y = 0; y < 11; y++) { // the same arrow turned by 45 degrees
                for (int x = y; x < 11; x++) {
                    bool rim = !y || x == 10 || x == y, soft = y == 1 || x == 9 || x == y + 1;
                    int px = d == 1 || d == 3 ? x : 10 - x, py = d == 1 || d == 7 ? y : 10 - y;
                    atlas_put(c.x + 3 + px, c.y + 3 + py, rim ? 0 : pal[fresh][soft && x == y + 1 ? 13 : 14]);
                }
            }
        }
    }
    for (int chosen = 0; chosen < 2; chosen++) {
        Box c = cell_corner(chosen);
        for (int y = 0; y < 6; y++)
            for (int x = 0; x < 6; x++)
                if (bend[y][x] != ' ') atlas_put(c.x + x, c.y + y, bend[y][x] == '#' ? 0 : chosen ? 0x7E80 : 0x7FFF);
    }
}

bool tex_init(uint16_t *back_texels, uint16_t *atlas_texels) {
    back = back_texels, atlas = atlas_texels;
    memset(back, 0, 2 * MAP_BACK_W * MAP_BACK_H);
    memset(atlas, 0, 2 * MAP_ATLAS_W * MAP_ATLAS_H);
    memset(head_valid, 0, sizeof head_valid);
    memset(head_box, 0, sizeof head_box);
    for (int i = 0; i < 64; i++) {
        int x = (i & 1) | (i >> 1 & 2) | (i >> 2 & 4), y = (i >> 1 & 1) | (i >> 2 & 2) | (i >> 3 & 4);
        zorder[i] = (uint8_t)(x + 8 * y);
    }
    if (rd8(UI_TILES) != 0x10 || rd8(UI_AREA_MAP) != 0x10 || rd8(WORLD_BACK_TILES) != 0x10 || rd8(DOTS_TILES) != 0x10) return false;
    for (unsigned a = 1; a <= 9; a++)
        if (rd8(PATH_DATA + rd32(PATH_AT + 4 * a)) != 0x30 || rd8(rd32(AREA_BACK_TILES + 4 * a)) != 0x10) return false;

    memset(lut, 0, sizeof lut);
    colours(lut, TILES_COLOURS, 0x40);
    lut[0] = 0;
    colours(lut + 0x50, SHARD_COLOURS, 10);
    memset(pulse, 0, sizeof pulse);
    pulse[0].states = PULSE_ROOM, pulse[0].count = 8, pulse[0].colours = 5, pulse[0].first = 2;
    pulse[1].states = PULSE_PATH, pulse[1].count = 12, pulse[1].colours = 4, pulse[1].first = 18;
    pulse_colours(0), pulse_colours(1);
    shard_at = shard_wait = 0, shard_frame = 0;
    pulsing = 0;
    for (int c = 0; c < CELL_ROOMS; c++)
        for (int i = 0; i < (c < CELL_BIG ? 4 : 16); i++) {
            const uint8_t *px = tile8_data(room_tile(c, i));
            for (int k = 0; k < 64; k++) pulsing |= (uint16_t)((px[k] >= 2 && px[k] <= 6) << c);
        }

    draw_button(BTN_WORLD, "世界");
    draw_button(BTN_AREA, "区域地图");
    draw_button(BTN_ZOOM, "缩放");
    draw_button(BTN_FIND, "");
    draw_button(BTN_LEAVE, ""), draw_door();
    draw_treasures();
    for (int a = 1; a <= 9; a++) draw_area_tag(cell_area_tag(a), a);
    clear((Box){0, 176, 96, 16});
    draw_side(false), draw_side(true);
    tex_text(cell_title(true), "世界地图", NULL);
    title_box[1] = visible(cell_title(true));
    draw_signs();
    dirty(MAP_TEX_ATLAS, 0, MAP_ATLAS_H);
    dirty(MAP_TEX_BACK, 0, MAP_BACK_H);
    step = STEP_READY;
    view = (View){VIEW_IDLE, 1};
    return true;
}

void tex_dirty(MapDrawList *out) {
    for (int t = 0; t < MAP_TEX_COUNT; t++) {
        out->from[t] = dirty_from[t], out->to[t] = dirty_to[t];
        dirty_from[t] = dirty_to[t] = 0;
    }
}

#ifdef MAP_TEST
int room_tile_of(int c, int i) { return room_tile(c, i); }
bool rooms_fresh(void); // in map_test.c: every pixel of the rooms is what drawing it now would give
bool rooms_fresh(void) {
    for (int c = 0; c < CELL_ROOMS && step == STEP_READY && view.kind == VIEW_AREA; c++) {
        Box b = cell_room(c), to = cell_small(c);
        for (int y = 0; y < b.h; y++)
            for (int x = 0; x < b.w; x++) {
                uint16_t want = lut[tile8_data(room_tile(c, y / 8 * (b.w / 8) + x / 8))[y % 8 * 8 + x % 8]];
                if (*texel(b.x + x, b.y + y) != want) return false;
                if (c < CELL_BIG && (x < 4 || x > 11) && (y < 4 || y > 11) && *texel(to.x + (x < 4 ? x : x - 8), to.y + (y < 4 ? y : y - 8)) != want) return false;
            }
        for (int i = 0; c >= CELL_STAR && i < 256; i++)
            if (*texel(cell_shrunk(c).x + i % 16, cell_shrunk(c).y + i / 16) != shrunk_pixel(c, i % 16, i / 16)) return false;
    }
    return true;
}
uint8_t path_tile_of(int i, int k) { return path_tile[path[i].cell][k]; }
bool pulse_matches(const uint8_t *pal) {
    for (int i = 0; i < 0x40; i++)
        if (((i >= 2 && i <= 6) || (i >= 18 && i <= 21)) && lut[i] != rgba((uint16_t)(pal[2 * i] | pal[2 * i + 1] << 8))) return false;
    return true;
}
#endif

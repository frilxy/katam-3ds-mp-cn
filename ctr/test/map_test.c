// Host tests for source/map. Needs a ROM and the files written by map_states.js:
//   map_test <rom> <directory with states> [directory for pictures]
#include "../source/map/map.c" // the tests also look inside
#include "map_view.h"
#include "../../port/core/paints.h"

static unsigned long checks;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c);                                                      \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

#define STATES 40
#define RAM (0x40000 + 0x8000)
static uint8_t *rom, *state[STATES];
static size_t rom_size;
static int states;
static const char *dir, *pictures;
static uint8_t ram[RAM]; // what the map reads
static MapMemory memory;
static MapPlayers one = {.people = 1}, four = {.people = 15, .tag = {"Kirby", "Mr. Yellow_9", "WWWWWWWWWWWW", "gjpqy-Lime"}};

static uint32_t seed = 20250101;
static uint32_t rnd(uint32_t below) {
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed % below;
}

static uint8_t *load(const char *file, size_t *size) {
    FILE *f = fopen(file, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    uint8_t *p = malloc(*size);
    CHECK(p && fread(p, 1, *size, f) == *size);
    fclose(f);
    return p;
}

static uint64_t hash(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603u;
    while (n--) h = (h ^ *p++) * 1099511628211u;
    return h;
}

static void put16(uint32_t a, unsigned v) {
    uint8_t *p = ram + (a >> 24 == 2 ? a - 0x02000000 : 0x40000 + a - 0x03000000);
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8);
}

static void set_room(unsigned slot, unsigned room) { put16(0x02023530 + 0x668 * slot + 0x5F8, room); }
static void see(int i) { put16(0x02028CA0 + 2u * rd16(0x089331AC + 0x28u * rooms[i].id + 0x24), 0x8000); }

static MapDrawList list;
static bool frame(const MapInput *in, const MapPlayers *pl) {
    static const MapInput none;
    bool change = map_update(in ? in : &none, pl);
    list = map_draw_list();
    CHECK(list.count <= MAP_QUADS && list.count < 450);
    for (int k = 0; k < list.count; k++) {
        const MapQuad *q = &list.quads[k];
        int w = q->tex == MAP_TEX_BACK ? MAP_BACK_W : MAP_ATLAS_W;
        if (q->tex != MAP_PLAIN && (q->tex >= MAP_TEX_COUNT || q->u + q->w > w || q->v + q->h > 256 || !q->w || !q->h)) {
            printf("quad %d: %dx%d from %d,%d of texture %d\n", k, q->w, q->h, q->u, q->v, q->tex);
            CHECK(!"quad leaves its texture");
        }
    }
    return change;
}
static void frames(int n, const MapPlayers *pl) {
    while (n--) frame(NULL, pl);
}

static void use(int s) {
    memcpy(ram, state[s], RAM);
    map_reset();
    frames(90, &one);
}

static void tap(int x, int y, const MapPlayers *pl) {
    MapInput in = {true, (int16_t)x, (int16_t)y};
    for (int i = 0; i < 4; i++) frame(&in, pl);
    frames(60, pl);
}

// --- Against the game's own pause map ------------------------------------------------

enum { PALETTES = 0x4000, OBJECTS = 0x4400, PICTURE = 0x4800 };

static bool as_original(const MapQuad *q) { // leaves out what the game does not have
    if (q->tex == MAP_PLAIN) return false;
    if (q->tex != MAP_TEX_ATLAS) return true;
    return !(q->v >= 96 || (q->u >= 448 && q->v < 8));
}

// The game draws hats with the colours its last animation left behind; the map uses the first ones.
// A hat pixel agrees if it is the same number in both sets of colours.
static bool same_hat(const uint8_t *pal, const uint8_t *was, const uint8_t *now) {
    for (int s = 0; s < 4; s++) {
        uint16_t mine[16] = {0};
        Anim hat = rd_anim(0x08350B30 + 4u * known.kirby[s].ability);
        if (!hat.anim) continue;
        sprite_palette(hat, mine);
        for (int i = 1; i < 16; i++) {
            const uint8_t *p = pal + 0x200 + 32 * (4 + s) + 2 * i;
            unsigned a = p[0] | p[1] << 8, b = mine[i];
            bool ok = true;
            for (int k = 0; k < 3; k++) ok &= was[k] >> 3 == (a >> 5 * k & 31) && now[k] >> 3 == (b >> 5 * k & 31);
            if (ok) return true;
        }
    }
    return false;
}

static int differs(const uint8_t *file, bool world) {
    const uint8_t *rgb = file + PICTURE;
    static Picture p;
    int bad = 0;
    draw_all();
    int kept = 0;
    for (int i = 0; i < quads; i++) { // the game shows no chests in its rooms
        bool chest = false;
        for (int k = 0; k < 3; k++) chest |= quad[i].tex == MAP_TEX_ATLAS && quad[i].u == cell_treasure(k).x && quad[i].v == cell_treasure(k).y;
        if (!chest) quad[kept++] = quad[i];
    }
    quads = kept;
    list = map_draw_list();
    view_draw(&p, &list, as_original);
    for (int y = 16; y < 144; y++) {
        for (int x = 0; x < 240; x++) {
            // The game's scroll arrows blink at the edges.
            if (!world && ((y >= 71 && y < 90 && (x < 20 || x >= 220)) || (x >= 110 && x < 130 && (y < 30 || y >= 130)))) continue;
            for (int k = 0; k < 3; k++)
                if (rgb[(y * 240 + x) * 3 + k] >> 3 != p.px[y + WIN_Y + 8][x + 40][k] >> 3) {
                    if (same_hat(file + PALETTES, &rgb[(y * 240 + x) * 3], p.px[y + WIN_Y + 8][x + 40])) break;
                    bad++;
                    break;
                }
        }
    }
    return bad;
}

// The number of an area stands in the middle of its badge, with the shadow on its right.
static void test_badges(void) {
    use(0);
    for (int a = 1; a <= 9; a++) {
        Box c = cell_badge(a);
        int from = c.w, to = -1;
        for (int y = 0; y < c.h; y++)
            for (int x = 0; x < c.w; x++) {
                if (view_texel(MAP_TEX_ATLAS, c.x + x, c.y + y) != 0xFFFF) continue;
                if (x < from) from = x;
                if (x > to) to = x;
            }
        CHECK(to >= from && from + to >= c.w - 2 && from + to <= c.w - 1);
    }
}

static void test_original(void) {
    int maps_seen = 0, exact = 0, no_map = 0, worlds = 0, tiles = 0;
    for (int s = 0; s < states; s++) {
        use(s);
        for (int a = 1; a <= 10; a++) {
            char file[512];
            size_t size;
            if (a < 10) snprintf(file, sizeof file, "%s/s%02d_%d.bin", dir, s, a);
            else snprintf(file, sizeof file, "%s/s%02d_world.bin", dir, s);
            uint8_t *o = load(file, &size);
            if (!o) continue;
            CHECK(size == PICTURE + 240 * 160 * 3);
            m.wanted = a < 10 ? (View){VIEW_AREA, (uint8_t)a} : (View){VIEW_WORLD, 0};
            m.alone = 10000;
            frames(60, &one);
            CHECK(m.prepared && !m.fade && same_view(m.shown, m.wanted));
            if (a == 10) {
                int bad = differs(o, true);
                if (bad) printf("state %d world map: %d pixels differ\n", s, bad);
                CHECK(!bad);
                worlds++;
                free(o);
                continue;
            }
            // Room tiles, whether or not the map was found.
            for (int i = area_first[a]; i < area_first[a] + area_count[a]; i++) {
                int c = room_cell(i), n = rooms[i].type == ROOM_NORMAL ? 2 : 4;
                bool lent = !known.seen[i] && !mapped((uint8_t)a) && c != CELL_CHEST; // own room, shown before it counts
                for (int k = 0; k < n * n; k++, tiles++)
                    CHECK(o[(rooms[i].row + k / n) * 128 + rooms[i].col + k % n] == (c < 0 || lent ? 0 : room_tile_of(c, k)));
            }
            // Path tiles.
            uint8_t *left = o;
            for (int i = area_first[a]; i < area_first[a] + area_count[a]; i++)
                for (int n = rooms[i].type == ROOM_NORMAL ? 2 : 4, k = 0; k < n * n; k++) left[(rooms[i].row + k / n) * 128 + rooms[i].col + k % n] = 0;
            for (int i = 0; i < paths; i++)
                for (int k = 0; k < 4; k++, tiles++) {
                    uint8_t *at = &left[(path[i].y * 2 + k / 2) * 128 + path[i].x * 2 + k % 2];
                    CHECK(*at == path_tile_of(i, k));
                    *at = 0;
                }
            for (int i = 0; i < 0x4000; i++) CHECK(!left[i]);
            maps_seen++;
            if (!mapped((uint8_t)a)) { // the game shows these at an odd scale: no picture to compare
                no_map++;
                free(o);
                continue;
            }
            // The whole picture, with the camera where the game has it.
            const KirbyView *me = &known.kirby[0];
            const uint32_t limits = 0x083611F1 + 4u * (unsigned)a;
            Point c = me->area == a ? room_mid(me->index) : (Point){rd8(limits + 2) * 4, rd8(limits + 3) * 4};
            m.cam_x = c.x * 256, m.cam_y = c.y * 256;
            int least = 99999;
            for (int turn = 0; turn < 4000 && least; turn++) { // until the colours pulse in step
                tex_animate();
                if (!pulse_matches(o + PALETTES)) continue;
                int bad = differs(o, false);
                if (bad < least) least = bad;
            }
            if (least) printf("state %d area %d: %d pixels differ\n", s, a, least);
            CHECK(!least);
            exact++;
            free(o);
        }
    }
    printf("original: %d area maps, %d tiles equal; %d pictures equal pixel by pixel; %d without a map; %d world maps equal\n", maps_seen, tiles, exact, no_map, worlds);
    CHECK(exact >= 40 && worlds >= 8 && no_map >= 5);
}

// --- Rooms, bounds, damaged memory ------------------------------------------------------

// Every room of every area: tiles exist, the map can go there, and tapping it selects it.
static void test_rooms(void) {
    int tapped = 0;
    use(1);
    put16(0x0203897C, 0x3FF);
    for (int i = 0; i < ROOMS; i++) see(i);
    for (int i = 0; i < ROOMS; i++) {
        CHECK(rooms[i].area >= 1 && rooms[i].area <= 9 && room_find(rooms[i].id) == i);
        set_room(0, rooms[i].id);
        for (int far = 0; far < 2; far++) {
            m.far = far;
            frames(i && rooms[i].area == rooms[i - 1].area ? 70 : 130, &one);
            CHECK(m.shown.kind == VIEW_AREA && m.shown.area == rooms[i].area && m.prepared);
            CHECK(known.kirby[0].index == i && room_cell(i) >= 0);
            Point c = room_mid(i), p = to_screen(c.x, c.y);
            CHECK(p.x >= 0 && p.x < 320 && p.y >= WIN_Y && p.y < WIN_Y + WIN_H);
            int first = area_first[rooms[i].area], end = first + area_count[rooms[i].area];
            bool alone = true; // no other room as close
            for (int k = first; k < end; k++) {
                Point o = room_mid(k);
                if (k != i && o.x == c.x && o.y == c.y) alone = false;
            }
            tap(p.x, p.y, &one);
            if (alone) CHECK(m.chosen == i);
            CHECK(m.note[0][0] && m.note[1][0] && m.note_w[0] && m.note_w[1]);
            choose(-1);
            automatic();
            tapped++;
        }
    }
    // Rooms without a place on any map, and numbers that are no rooms.
    for (int id = 0; id < 0x1000; id += id < 0x400 ? 1 : 97) {
        if (room_find((uint16_t)id) >= 0) continue;
        set_room(0, (unsigned)id);
        frames(STEADY + 4, &one);
        CHECK(known.kirby[0].index == -1);
    }
    printf("rooms: %d taps on %d rooms\n", tapped, ROOMS);
}

static void test_damage(void) {
    int runs = 0;
    for (int s = 0; s < states; s++) {
        use(s);
        for (int k = 0; k < 40; k++, runs++) {
            for (int n = 0; n < 200; n++) { // in what the map reads
                static const uint32_t at[][2] = {{0x02020EE0, 0x6A0}, {0x02023530, 0x19A0}, {0x02028C10, 0x2D0}, {0x02038960, 0x40}, {0x030019F0, 0xA00}};
                const uint32_t *r = at[rnd(5)];
                uint32_t a = r[0] + rnd(r[1]);
                ram[a >> 24 == 2 ? a - 0x02000000 : 0x40000 + a - 0x03000000] = (uint8_t)rnd(256);
            }
            for (int p = 0; p < 4; p++) set_room((unsigned)p, rnd(3) ? rnd(0x400) : rnd(0x10000));
            m.far = rnd(2);
            for (int n = 0; n < 40; n++) {
                MapInput in = {rnd(3) > 0, (int16_t)(rnd(400) - 40), (int16_t)(rnd(320) - 40)};
                MapPlayers pl = {(uint8_t)rnd(256), (uint8_t)rnd(256), {four.tag[rnd(4)], NULL, four.tag[rnd(4)], "\xff\x80\x01~"}, NULL};
                frame(&in, &pl);
            }
        }
        for (int k = 0; k < RAM; k++) ram[k] = (uint8_t)rnd(256);
        frames(60, &four);
    }
    // A ROM that is too short or full of noise is refused or shown without leaving it.
    int refused = 0;
    for (int k = 0; k < 60; k++) {
        MapMemory bad = {rom, k * rom_size / 60, ram, ram + 0x40000};
        refused += !map_init(&bad, view_back, view_atlas);
        memcpy(ram, state[1], RAM);
        frames(60, &one);
    }
    uint8_t *noisy = malloc(rom_size);
    CHECK(noisy);
    for (int k = 0; k < 140; k++) {
        memcpy(noisy, rom, rom_size);
        for (int n = 1 << rnd(12); n; n--) noisy[(k % 2 ? 0x350000 : 0xD60000) + rnd(0x20000)] = (uint8_t)rnd(256);
        MapMemory bad = {noisy, rom_size, ram, ram + 0x40000};
        refused += !map_init(&bad, view_back, view_atlas);
        memcpy(ram, state[1 + k % 9], RAM);
        frames(200, &one);
        for (int a = 1; a <= 9; a++) {
            if (!m.ready) break;
            m.wanted = (View){VIEW_AREA, (uint8_t)a}, m.alone = 1000;
            frames(60, &one);
        }
    }
    free(noisy);
    CHECK(map_init(&memory, view_back, view_atlas));
    printf("damage: %d damaged states; %d of 200 damaged ROMs refused, the others drawn within bounds\n", runs, refused);
}

// --- Touch ----------------------------------------------------------------------------------

static void drag(int x, int y, int dx, int dy, int steps) {
    for (int i = 0; i <= steps; i++) frame(&(MapInput){true, (int16_t)(x + dx * i), (int16_t)(y + dy * i)}, &one);
}

static bool door(int x0, int y0, int x1, int y1) { // down at one place, up at another
    bool early = false;
    for (int i = 0; i < 4; i++) frame(&(MapInput){true, (int16_t)x0, (int16_t)y0}, &one), early |= map_leave_tapped();
    for (int i = 0; i < 4; i++) frame(&(MapInput){true, (int16_t)x1, (int16_t)y1}, &one), early |= map_leave_tapped();
    CHECK(!early); // on release only
    int said = 0; // a finger that is lost for a moment has not lifted, so this takes a few frames
    for (int i = 0; i < 8; i++) frame(NULL, &one), said += map_leave_tapped();
    CHECK(said < 2);
    return said;
}

static void test_door(void) {
    for (int view = 0; view < 4; view++) { // near, far, the world, and without bars
        use(1);
        m.far = view == 1;
        if (view == 2) m.wanted = (View){VIEW_WORLD, 0}, m.alone = 1000;
        if (view == 3) memset(ram, 0, RAM), map_reset();
        frames(view == 3 ? 140 : 40, &one);
        CHECK(m.shown.kind == (view == 2 ? VIEW_WORLD : view == 3 ? VIEW_IDLE : VIEW_AREA));
        const bool alone = view == 3;
        const int left = alone ? 320 - BTN_W : LIST_W, right = left + BTN_W, mx = left + BTN_W / 2, my = BTN_Y + BAR_H / 2;
        for (int y = BTN_Y - 6; y < 240; y++) // the zone: from the list to WORLD or to the edge, and as high as the bar
            for (int x = left - 3; x < right; x += 1 + (x > left + 2 && x < right - 4) * 5)
                CHECK(door(x, y, x, y) == (x >= left && y >= BTN_Y));
        if (view == 2) m.wanted = (View){VIEW_WORLD, 0}, m.alone = 1000, frames(40, &one); // a tap above the bar opened an area
        const View was = m.shown;
        const bool far = m.far;
        CHECK(door(mx, my, mx + 9, my - 9));
        CHECK(!door(mx, my, mx, 120) && (alone || !door(mx, my, right + 9, my)) && !door(mx, my, left - 9, my)); // slid off
        frames(40, &one);
        CHECK(m.shown.kind == was.kind && m.far == far); // and none of that pressed a neighbour
        CHECK(!door(mx, 120, mx, my) && !door(left - 9, my, mx, my)); // slid on, also with the map in hand
        CHECK(alone ? !door(LIST_W + 20, my, LIST_W + 20, my) : !door(right, my, right, my) && !door(right + 9, my, mx, my)); // WORLD does its own work
        CHECK(!door(292, 10, 292, 10) && !door(245, 10, 245, 10)); // the R sign, the title
    }
    use(1);
    m.wanted = (View){VIEW_WORLD, 0}, m.alone = 1000; // in the white between two views
    frame(NULL, &one), frame(NULL, &one);
    CHECK(door(LIST_W + 20, BTN_Y + 20, LIST_W + 20, BTN_Y + 20));
    frames(40, &one);
    use(1); // the button moves away under a finger that holds it: that is no tap
    for (int i = 0; i < 4; i++) frame(&(MapInput){true, LIST_W + 20, BTN_Y + 20}, &one);
    memset(ram, 0, RAM);
    for (int i = 0; i < 40; i++) frame(&(MapInput){true, LIST_W + 20, BTN_Y + 20}, &one);
    CHECK(m.shown.kind == VIEW_IDLE);
    for (int i = 0; i < 8; i++) {
        frame(NULL, &one);
        CHECK(!map_leave_tapped());
    }
}

static void test_touch(void) {
    use(1);
    Point home = {m.cam_x >> 8, m.cam_y >> 8};
    // The map stays under the finger, and glides on a little after a fast move.
    drag(160, 120, 0, 0, 2);
    drag(160, 120, 4, -2, 20);
    int x = m.cam_x >> 8, y = m.cam_y >> 8;
    CHECK(x == home.x - 80 && y == home.y + 40);
    CHECK(m.follow == -1 && m.chosen == -1);
    frames(40, &one);
    CHECK(m.cam_x >> 8 < x && m.cam_x >> 8 > x - 60 && !m.run_x && !m.run_y);
    // Held still before lifting: it stays where it is.
    x = m.cam_x >> 8;
    drag(160, 120, 3, 0, 10);
    for (int i = 0; i < 10; i++) frame(&(MapInput){true, 190, 120}, &one);
    frames(30, &one);
    CHECK(m.cam_x >> 8 == x - 30);
    // Back to the player after a while without touch.
    frames(BACK_TO_ME + 100, &one);
    CHECK(m.cam_x >> 8 == home.x && m.cam_y >> 8 == home.y && m.follow == 0 && !m.alone);

    // A finger that is lost for a moment, or one wild sample, does not end or throw the drag.
    drag(160, 120, 4, 0, 10);
    x = m.cam_x >> 8;
    frame(NULL, &one);
    drag(204, 120, 4, 0, 5);
    CHECK(t.drag && m.cam_x >> 8 == x - 24);
    x = m.cam_x >> 8;
    frame(&(MapInput){true, 0, 0}, &one);
    CHECK(m.cam_x >> 8 == x);
    frames(100, &one);
    CHECK(m.cam_x >> 8 >= x - 60 && m.cam_x >> 8 <= x);

    // Limits: however long one drags, some room stays in sight.
    for (int far = 0; far < 2; far++) {
        m.far = far;
        for (int d = 0; d < 8; d++) {
            for (int k = 0; k < 40; k++) {
                drag(160, 120, -way[d].x * 9, -way[d].y * 9, 8);
                frames(6, &one);
            }
            int seen = 0;
            for (int i = area_first[1]; i < area_first[1] + area_count[1]; i++) {
                Box b = room_box(&rooms[i]);
                seen += in_window(to_screen(b.x + b.w / 2, b.y + b.h / 2), 0);
            }
            CHECK(seen);
        }
    }
    m.far = false;
    frames(BACK_TO_ME + 100, &one);

    // A tap with a trembling finger is a tap. The same room again lets go of it.
    Point p = to_screen(room_mid(known.kirby[0].index).x, room_mid(known.kirby[0].index).y);
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 8; i++) frame(&(MapInput){true, (int16_t)(p.x + (int)rnd(7) - 3), (int16_t)(p.y + (int)rnd(7) - 3)}, &one);
        frames(10, &one);
        CHECK(m.chosen == (k ? -1 : known.kirby[0].index));
    }
    // Lifting while the map glides, then tapping, stops it.
    drag(160, 120, 9, 0, 8);
    frames(GRACE + 2, &one);
    CHECK(m.run_x);
    frame(&(MapInput){true, 160, 120}, &one);
    CHECK(!m.run_x);
    frames(60, &one);

    // Buttons, once per press.
    automatic();
    frames(60, &one);
    for (int a = 2; a <= 10; a++) {
        MapInput in = {true, 319, 0}; // the very corner
        for (int i = 0; i < 70; i++) frame(&in, &one);
        frames(10, &one);
        CHECK(m.shown.kind == VIEW_AREA && m.shown.area == (a - 1) % 9 + 1);
    }
    tap(0, WIN_Y - 1, &one);
    CHECK(m.shown.area == 9);
    tap(230, 239, &one);
    CHECK(m.shown.kind == VIEW_WORLD);
    for (int at = WORLD_X; at < WORLD_X + 2 * BTN_W; at += 2 * BTN_W - 1) { // AREA is as wide as two buttons there
        if (m.shown.kind != VIEW_WORLD) tap(230, 208, &one);
        CHECK(m.shown.kind == VIEW_WORLD);
        tap(at, 220, &one);
        CHECK(m.shown.kind == VIEW_AREA && m.shown.area == 1 && !m.far);
    }
    tap(266, 220, &one);
    CHECK(m.far);
    tap(266, 220, &one);
    tap(319, 239, &one);
    CHECK(!m.far && !m.alone);
    tap(10, 10, &one);
    CHECK(m.shown.area == 9);
    frames(LOOK_AWAY + 100, &one);
    CHECK(m.shown.area == 1 && !m.alone);

    // The list: a player in another area.
    CHECK(known.kirby[2].area != 1);
    frames(20, &four);
    tap(20, 230, &four);
    CHECK(m.follow == 2 && m.shown.area == known.kirby[2].area);
    tap(20, 212, &four);
    CHECK(m.follow == 0 && m.shown.area == 1);

    // Kirby moves on to another area while an old one is open: back after two seconds without touch.
    static const char *const how[] = {"drag", "area", "held", "again", "world", "same"};
    for (int k = 0; k < 6; k++) {
        use(1);
        int to = area_first[4];
        if (k == 0 || k == 2) drag(160, 120, 3, 0, 10); // looks around in the old area
        if (k == 1 || k == 3) tap(10, 10, &one);
        if (k == 4) tap(230, 220, &one);
        if (k == 5) for (int a = 1; a < 4; a++) tap(310, 10, &one); // already looks where Kirby goes
        frames(5, &one);
        CHECK(m.alone);
        View was = m.wanted;
        MapInput held = {true, 190, 120};
        set_room(0, rooms[to].id);
        for (int i = 0; i < STEADY; i++) frame(k == 2 ? &held : NULL, &one);
        CHECK(known.kirby[0].index == to && same_view(m.wanted, was));
        if (k == 2) { // as long as the finger is down
            for (int i = 0; i < 900; i++) frame(&(MapInput){true, (int16_t)(190 + i / 4 % 9), 120}, &one);
            CHECK(same_view(m.wanted, was));
            frames(GRACE + 1, &one);
        }
        if (k == 3) { // a new choice after the move counts as before
            tap(10, 10, &one);
            was = m.wanted;
        }
        frames(MOVED_ON - 10 - (k == 3 ? 60 : 0), &one);
        CHECK(same_view(m.wanted, was));
        frames(12, &one);
        bool back = same_view(m.wanted, (View){VIEW_AREA, 4});
        if (back != (k < 3 || k == 5)) printf("%s\n", how[k]);
        CHECK(back == (k < 3 || k == 5));
        CHECK(k != 5 || m.alone > MOVED_ON); // looking where Kirby is now is no reason to hurry
        frames(LOOK_AWAY + 100, &one);
        CHECK(m.shown.area == 4 && !m.alone && !m.moved_on);
        // A bonus game and back is no move.
        tap(10, 10, &one);
        set_room(0, 0x3D4);
        frames(40, &one);
        set_room(0, rooms[to].id);
        frames(MOVED_ON + 60, &one);
        CHECK(m.shown.area == 3 && !m.moved_on);
    }
    use(1);

    // Doors on the world map.
    int opened = 0;
    for (unsigned d = 1; d < DOORS; d++) {
        automatic();
        frames(60, &one);
        tap(230, 220, &one);
        CHECK(m.shown.kind == VIEW_WORLD);
        int at = rd16(WORLD_DOT_MAP + 2 * d), room = room_find(rd16(WORLD_DOORS + 2 * d));
        tap(BACK_X + at % 32 * 8 + 4, WIN_Y + at / 32 * 8 + 4, &one);
        bool open = known.doors >> d & 1;
        CHECK((m.shown.kind == VIEW_AREA) == open && (!open || m.shown.area == rooms[room].area));
        opened += open;
    }
    CHECK(opened > 3);

    // Any touch at any time.
    for (int k = 0; k < 200000; k++) {
        static MapInput in;
        if (!rnd(4)) in = (MapInput){!rnd(3) ? !in.down : in.down, (int16_t)rnd(320), (int16_t)rnd(240)};
        if (!rnd(2)) in.x += (int16_t)(rnd(9) - 4), in.y += (int16_t)(rnd(9) - 4);
        if (!rnd(300)) set_room(rnd(4), rooms[rnd(ROOMS)].id);
        frame(&in, rnd(2000) ? &four : &one);
        CHECK(m.shown.kind != VIEW_AREA || (m.shown.area >= 1 && m.shown.area <= 9));
    }
    printf("touch: ok, %d doors opened\n", opened);
}

// --- Only looking, and no flicker ------------------------------------------------------------

static void test_read_only(void) {
    uint64_t rom_was = hash(rom, rom_size);
    int n = 0;
    for (int s = 0; s < states; s++) {
        use(s);
        uint64_t was = hash(ram, RAM);
        for (int k = 0; k < 2000; k++, n++) {
            MapInput in = {rnd(3) > 0, (int16_t)rnd(320), (int16_t)rnd(240)};
            frame(&in, &four);
        }
        CHECK(hash(ram, RAM) == was && !memcmp(ram, state[s], RAM));
    }
    CHECK(hash(rom, rom_size) == rom_was);
    printf("read only: RAM and ROM unchanged after %d updates\n", n);
}

// The rooms pulse and the shard turns, each in its own time and now and then in the same frame. Only
// what changed is drawn again. The map chest of the area is opened while the map shows it.
bool rooms_fresh(void);
static void test_animation(void) {
    int n = 0, opened = 0;
    for (int a = 1; a <= 9; a++) {
        use(a);
        m.wanted = (View){VIEW_AREA, (uint8_t)a}, m.alone = 10000;
        for (int k = 0; k < 1500; k++, n++) {
            if (k == 300) put16(0x0203897C, 0x3FF & ~(1u << a));
            if (k == 700) {
                CHECK(m.shown.area == a && !mapped((uint8_t)a));
                put16(0x0203897C, 0x3FF);
            }
            m.far = k / 200 % 2;
            frame(NULL, &four);
            CHECK(rooms_fresh());
        }
        CHECK(m.shown.area == a && mapped((uint8_t)a) && paths);
        opened++;
    }
    printf("animation: %d frames in %d areas, every room up to date, chest opened in view\n", n, opened);
}

static void test_flicker(void) {
    use(1);
    frames(60, &four);
    Known was = known;
    int room[4];
    for (int s = 0; s < 4; s++) room[s] = known.kirby[s].room;
    // Wrong guesses of up to 12 frames, back to back with the truth.
    for (int k = 0; k < 3000; k++) {
        int s = (int)rnd(4), n = 1 + (int)rnd(12), i = (int)rnd(ROOMS);
        uint32_t flag = 0x02028CA0 + 2u * rd16(0x089331AC + 0x28u * rooms[i].id + 0x24);
        uint16_t old = rd16(flag);
        set_room((unsigned)s, rooms[rnd(ROOMS)].id);
        put16(flag, old ^ 0x8000);
        for (int f = 0; f < n; f++) {
            frame(NULL, &four);
            for (int q = 0; q < 4; q++) CHECK(known.kirby[q].room == room[q]);
        }
        set_room((unsigned)s, (unsigned)room[s]);
        put16(flag, old);
        frames(1 + (int)rnd(3), &four);
        CHECK(!memcmp(was.area, known.area, sizeof was.area) && same_view(m.shown, m.wanted) && !m.fade);
    }
    // The room flags are looked at every 12 frames, three times.
    CHECK(!memcmp(was.seen, known.seen, sizeof was.seen));
    // A real change shows after STEADY frames, for the room itself too.
    int to = area_first[1];
    while (known.seen[to] || to == known.kirby[0].index) to++;
    set_room(0, rooms[to].id);
    see(to);
    frames(STEADY - 1, &four);
    CHECK(known.kirby[0].index != to);
    frames(1, &four);
    CHECK(known.kirby[0].index == to && known.seen[to]);

    // The same with everything that is drawn: 6000 frames with and without wrong guesses are equal.
    static uint64_t drawn[6000];
    for (int pass = 0; pass < 2; pass++) {
        CHECK(map_init(&memory, view_back, view_atlas)); // colours pulse from the start again
        use(1);
        for (int f = 0; f < 6000; f++) {
            if (pass && f % 16 == 0) {
                set_room(rnd(4), rooms[rnd(ROOMS)].id);
                see((int)rnd(ROOMS));
                put16(0x0203897C, rnd(0x400)); // maps
                put16(0x02038970, rnd(0x100)); // shards
                ram[0x20EE0 + 0x1A8 * rnd(4) + 0x103] = (uint8_t)rnd(27);
                if (!rnd(4)) memset(ram + 0x40000 + 0x19F0, 0, 0xA00);
            }
            if (pass && f % 16 == 12) memcpy(ram, state[1], RAM);
            bool change = frame(NULL, &four);
            uint64_t h = change;
            for (int k = 0; k < list.count; k++) {
                const MapQuad *q = &list.quads[k];
                const uint32_t all[] = {(uint32_t)(uint16_t)q->x << 16 | (uint16_t)q->y, (uint32_t)q->w << 16 | q->h, (uint32_t)q->u << 16 | q->v, (uint32_t)q->tex << 8 | q->flip, q->rgba};
                h = (h ^ hash((const uint8_t *)all, sizeof all)) * 31;
            }
            if (f % 100 == 0) h ^= hash((const uint8_t *)view_atlas, sizeof view_atlas);
            CHECK(!pass || drawn[f] == h);
            drawn[f] = h;
        }
    }
    printf("flicker: 6000 frames drawn the same with and without wrong guesses\n");
}

// Title, bonus game, Dimension Mirror, no level at all, and back.
static void test_scenes(void) {
    memset(ram, 0, RAM);
    map_reset();
    frames(200, &one);
    CHECK(m.shown.kind == VIEW_IDLE && m.prepared && !m.fade && list.count > 8);
    tap(230, 220, &one);
    tap(160, 120, &one);
    CHECK(m.shown.kind == VIEW_IDLE);
    memcpy(ram, state[1], RAM);
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_AREA && m.shown.area == 1);
    set_room(0, 0x3D4); // bonus game: the map of the area stays, without the player
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_AREA && m.shown.area == 1 && known.kirby[0].index < 0);
    set_room(0, 0x38F);
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_WORLD);
    set_room(0, 0x323); // the opening
    put16(0x0203897C, 0);
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_IDLE);
    MapDrawList full = list;
    int doors = 0;
    for (int k = 0; k < full.count; k++) { // no words and no bar; the door ends where the last button of the full bar ends
        const MapQuad *q = &full.quads[k];
        const Box c = cell_button(BTN_LEAVE), last = cell_button(BTN_FIND);
        CHECK(q->tex != MAP_PLAIN && !(q->tex == MAP_TEX_ATLAS && q->v >= 112 && q->v < 144));
        if (q->tex != MAP_TEX_ATLAS || q->u != c.x || q->v != c.y) continue;
        CHECK(q->x + q->w == WORLD_X + 2 * BTN_W + last.w && q->y == BTN_Y + 4);
        doors++;
    }
    CHECK(doors == 1);
    static const char *const who[][4] = {{"Ann", "Benjamin", "Mr. Yellow", "Lime"}, {"WWWWWWWWWWWW", "WWWWWWWWWWWW", "WWWWWWWWWWWW", "WWWWWWWWWWWW"}, {"A", "WWWWWWWWWWWW", "CPU", "CPU"}};
    for (int k = 0; k < 3; k++) { // online each Kirby has the name above it: all on the screen, none over another
        MapPlayers pl = {.people = 15};
        for (int i = 0; i < 4; i++) pl.tag[i] = who[k][i];
        frames(120, &pl);
        full = list;
        int names = 0, x[8], w[8];
        for (int i = 0; i < full.count; i++)
            for (int s = 0; s < 4; s++) {
                const MapQuad *q = &full.quads[i];
                if (q->tex != MAP_TEX_ATLAS || q->u != cell_tag(s).x || q->v != cell_tag(s).y) continue;
                CHECK(names < 8 && q->x >= 0 && q->x + q->w <= 320 && q->y > 0);
                x[names] = q->x, w[names++] = q->w;
            }
        CHECK(names == 4);
        for (int i = 1; i < names; i++) CHECK(x[i] >= x[i - 1] + w[i - 1] + 2);
    }
    for (int k = 0; k < 4; k++) { // a name takes the colour of its Kirby, also when only that changes, and back
        static const uint8_t painted[2][4] = {{0xFF, 6, 13, 3}, {14, 20, 23, 19}};
        MapPlayers pl = {.people = 15, .colour = k % 2 ? painted[k / 2] : NULL};
        for (int i = 0; i < 4; i++) pl.tag[i] = who[0][i];
        frames(12, &pl);
        for (int s = 0; s < 4; s++) {
            const uint8_t *c = name_letter(name_colour(s, k % 2 ? painted[k / 2][s] : 0xFF), 0, 3);
            const Box b = cell_tag(s);
            int body = 0;
            for (int i = 0; i < m.tag_w[s] * b.h; i++) body += view_texel(MAP_TEX_ATLAS, b.x + i % m.tag_w[s], b.y + i / m.tag_w[s]) == (uint16_t)(c[0] >> 3 << 11 | c[1] >> 3 << 6 | c[2] >> 3 << 1 | 1);
            CHECK(body > (k == 3 && s == 1 ? 3 : 15)); // RAINBOW: one letter of it
        }
    }
    CHECK(tex_text(cell_tag(0), "星之卡比", name_colour(0, 0xFF)) == 53); // four 12px glyphs, one pixel apart
    for (int x = 8; x < 320; x += 16) // nothing to press
        for (int y = 8; y < 240; y += 16) {
            tap(x, y, &one);
            CHECK(m.shown.kind == VIEW_IDLE && m.wanted.kind == VIEW_IDLE && !m.alone && m.chosen < 0 && !m.far);
        }
    put16(0x0203897C, 1); // with the chest of the opening the game shows the world map there
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_WORLD);
    memcpy(ram, state[2], RAM);
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_AREA && m.shown.area == 2);
    memset(ram + 0x40000 + 0x19F0, 0, 0xA00); // all tasks gone: back at the title
    frames(120, &one);
    CHECK(m.shown.kind == VIEW_IDLE);
    printf("scenes: ok\n");
}

// --- Nothing cut off, everything in the middle ----------------------------------------------------------

static bool texel_set(int u, int v) { return view_texel(MAP_TEX_ATLAS, u, v) & 1; }

static Box shown_pixels(const MapQuad *q) { // on the screen, without the see-through edge
    int x0 = 999, y0 = 999, x1 = -1, y1 = -1;
    for (int y = 0; y < q->h; y++)
        for (int x = 0; x < q->w; x++) {
            if (!texel_set(q->u + (q->flip & MAP_FLIP_X ? q->w - 1 - x : x), q->v + (q->flip & MAP_FLIP_Y ? q->h - 1 - y : y))) continue;
            if (x < x0) x0 = x;
            if (y < y0) y0 = y;
            if (x > x1) x1 = x;
            if (y > y1) y1 = y;
        }
    return x1 < 0 ? (Box){0, 0, 0, 0} : (Box){q->x + x0, q->y + y0, x1 - x0 + 1, y1 - y0 + 1};
}

static bool part_of(const MapQuad *q, Box c) { return q->tex == MAP_TEX_ATLAS && q->u >= c.x && q->v >= c.y && q->u < c.x + c.w && q->v < c.y + c.h; }

// True if the quad leaves out visible pixels of the cell.
static bool cuts(const MapQuad *q, Box c) {
    for (int y = c.y; y < c.y + c.h; y++)
        for (int x = c.x; x < c.x + c.w; x++)
            if (texel_set(x, y) && (x < q->u || y < q->v || x >= q->u + q->w || y >= q->v + q->h)) return true;
    return false;
}

static bool middle(Box in, Box of) { // to the pixel, as far as odd sizes allow
    int x = 2 * in.x + in.w - 2 * of.x - of.w, y = 2 * in.y + in.h - 2 * of.y - of.h;
    return x >= -1 && x <= 1 && y >= -1 && y <= 1;
}

static int head_of(const MapQuad *q) {
    for (int s = 0; s < 4; s++)
        if (part_of(q, cell_head(s))) return s;
    return -1;
}

static bool in_box(Box in, Box of) { return in.x >= of.x && in.y >= of.y && in.x + in.w <= of.x + of.w && in.y + in.h <= of.y + of.h; }

static unsigned looks; // pictures looked at
static unsigned signs_seen, signs_cut; // signs on the map; those whose place is only partly in the window
static int crowded, covered; // names on the map that had to lie on something

static void look_over(void) {
    static struct { Box b; int head, tag; } bar[80], map[200];
    int bars = 0, maps = 0, on_button = 0;
    bool over = false;
    Box find = {0, 0, 0, 0};
    draw_all();
    list = map_draw_list();
    looks++;
    for (int k = 0; k < list.count; k++) {
        const MapQuad *q = &list.quads[k];
        over |= q->tex == MAP_PLAIN;
        if (q->tex != MAP_TEX_ATLAS) continue;
        Box b = shown_pixels(q);
        int h = head_of(q), tag = -1;
        for (int s = 0; s < 4; s++) if (part_of(q, cell_tag(s))) tag = s;
        if (h >= 0) CHECK(!cuts(q, cell_head(h)));
        if (tag >= 0) CHECK(!cuts(q, cell_tag(tag)));
        if (tag >= 0) CHECK(b.x >= 0 && b.x + b.w <= 320);
        bool is_sign = false;
        for (int i = 0; i < 11; i++) {
            Box c = i < 10 && i ? cell_badge(i) : cell_label(0);
            if (part_of(q, cell_label(i))) c = cell_label(i);
            if (!part_of(q, c)) continue;
            CHECK(!cuts(q, c));
            is_sign = true;
        }
        if (is_sign && !over) {
            CHECK(in_box(b, (Box){0, WIN_Y, 320, WIN_H}));
            signs_seen++;
        }
        if (!over) { // the bars come later and hide what is left of the map there
            CHECK(maps < 200);
            if (h >= 0 && m.shown.kind == VIEW_AREA) CHECK(in_box(b, (Box){0, WIN_Y, 320, WIN_H}));
            if (tag >= 0) CHECK(in_box(b, (Box){0, WIN_Y, 320, WIN_H}));
            map[maps].b = b, map[maps].head = h, map[maps++].tag = tag;
            continue;
        }
        Box row = q->y < WIN_Y ? (Box){0, 0, 320, WIN_Y} : (Box){0, BTN_Y, 320, BAR_H};
        if (!in_box(b, row) || b.y <= row.y || b.y + b.h >= row.y + row.h) printf("quad at %d,%d from %d,%d %dx%d shows %d,%d %dx%d\n", q->x, q->y, q->u, q->v, q->w, q->h, b.x, b.y, b.w, b.h);
        CHECK(in_box(b, row) && b.y > row.y && b.y + b.h < row.y + row.h); // free of the edge of its bar
        if (part_of(q, cell_title(false)) || part_of(q, cell_title(true))) CHECK(middle(b, (Box){0, 0, 320, WIN_Y}));
        if (part_of(q, cell_button(BTN_FIND))) find = b;
        if (h >= 0 && b.x >= LIST_W) { // the Kirby on the last button
            CHECK(h == m.local && find.w && middle(b, find) && b.y >= find.y + 4);
            on_button++;
            continue;
        }
        CHECK(bars < 80);
        bar[bars].b = b, bar[bars].head = h, bar[bars++].tag = tag;
    }
    for (int i = 0; i < m.labels && m.shown.kind == VIEW_AREA && mapped(m.shown.area); i++) {
        Box l = label_box(i);
        Point p = to_screen(l.x, l.y);
        l.x = p.x, l.y = p.y;
        signs_cut += overlap(l, (Box){0, WIN_Y, 320, WIN_H}) && !in_box(l, (Box){0, WIN_Y, 320, WIN_H});
    }
    for (int i = 0; i < bars; i++)
        for (int k = 0; k < i; k++) CHECK(!overlap((Box){bar[i].b.x - 1, bar[i].b.y - 1, bar[i].b.w + 2, bar[i].b.h + 2}, bar[k].b)); // at least a pixel between
    CHECK(on_button == 1);
    if (m.chosen < 0) { // feet on one line per row, heads in one column
        int heads = 0;
        for (int i = 0; i < bars; i++) {
            if (bar[i].head < 0) continue;
            Box c = {bar[i].head % 2 ? list_layout().second : 0, BTN_Y + bar[i].head / 2 * LIST_ROW, 0, LIST_ROW};
            CHECK(in_box(bar[i].b, (Box){c.x + 2, c.y + 2, 16, 16}));
            heads++;
        }
        int bare = 0; // names without a head, only if no head fits
        for (int i = 0; i < 4; i++) bare += m.tag_w[i] != 0;
        CHECK(heads == (list_layout().heads ? 4 : 4 - bare));
    }
    for (int i = 0; i < maps; i++)
        for (int k = 0; k < maps; k++) {
            int a = map[i].head, b = map[k].head;
            if (a > b && b >= 0 && together() && known.kirby[a].area == known.kirby[b].area && (m.shown.kind == VIEW_WORLD || known.kirby[a].index == known.kirby[b].index))
                CHECK(!overlap(map[i].b, map[k].b)); // players in one place
            if (map[i].tag < 0 || i == k || !overlap(map[i].b, map[k].b)) continue;
            if (map[k].head >= 0) covered++;
            if (map[k].tag > map[i].tag) crowded++;
        }
}

static void test_looks(void) {
    looks = 0;
    use(1);
    int feet = 0;
    for (int ability = 0; ability <= 28; ability++) { // 27, 28: the flying saucer
        for (int color = 0; color < 14; color++) {
            for (unsigned s = 0; s < 4; s++) {
                uint32_t at = 0x20EE0 + 0x1A8 * s;
                ram[at + 0x103] = (uint8_t)(ability > 26 ? 14 : ability), ram[at + 0xDF] = (uint8_t)((unsigned)color + s) % 14;
                put16(0x02000000 + at + 0xD4, ability > 26 ? 0x37 : 0x100);
            }
            for (int view = 0; view < (color < 4 ? 3 : 1); view++) {
                m.wanted = view < 2 ? view_of(0) : (View){VIEW_WORLD, 0}, m.alone = 1000, m.far = view == 1;
                frames(view == 1 ? 2 : 36, color % 2 ? &four : &one);
                for (int press = 0; press < 2; press++) {
                    m.pressed = HIT_FIND, m.press_time = press;
                    look_over();
                }
            }
        }
        // The body of the plain Kirby and that of one with a hat end on the same line.
        Box b = tex_head_box(0);
        feet += b.y + b.h == HEAD_Y;
        CHECK(b.w <= 16 && b.h <= HAT_H && b.x >= HEAD_X - 8 && b.x + b.w <= HEAD_X + 8 && b.y + b.h <= HEAD_Y);
    }
    CHECK(feet >= 27);
    // Any people, places and scales, also together in one room and at the edges of the map.
    for (int k = 0; k < 1500; k++) {
        static const char *const names[] = {"I", "WWWWWWWWWWWW", "Mr. Yellow_9", "gjpqy-Lime", "CPU", "CPU"};
        int home = (int)rnd(ROOMS);
        for (unsigned s = 0; s < 4; s++) {
            int near = (int)rnd(3);
            int to = !near ? home : near == 1 ? area_first[rooms[home].area] + (int)rnd(area_count[rooms[home].area]) : (int)rnd(ROOMS);
            set_room(s, rooms[to].id);
            ram[0x20EE0 + 0x1A8 * s + 0x103] = (uint8_t)rnd(27);
        }
        MapPlayers pl = {.people = (uint8_t)(1u << rnd(4) | rnd(16)), .local = (uint8_t)rnd(4)};
        for (int s = 0; s < 4; s++) pl.tag[s] = names[rnd(6)];
        m.far = rnd(2);
        frames(60, &pl);
        look_over();
        if (rnd(2)) drag(160, 110, (int)rnd(17) - 8, (int)rnd(17) - 8, 10);
        else tap(20 + (int)rnd(280), 40 + (int)rnd(140), &pl);
        frames(30, &pl);
        if (m.shown.kind != VIEW_IDLE) look_over();
        m.wanted = (View){VIEW_WORLD, 0}, m.alone = 1000;
        frames(36, &pl);
        look_over();
    }
    CHECK(!covered && !crowded);
    CHECK(signs_seen > 1000 && signs_cut > 100);
    // Words on the buttons: at least 5 pixels of blue at both sides, inside the white edge.
    for (int b = 0; b < BTN_FIND; b++) {
        Box c = cell_button(b), ink = {99, 99, -1, -1};
        uint16_t blue = view_texel(MAP_TEX_ATLAS, c.x + 6, c.y + 3);
        for (int y = 4; y < c.h - 4; y++)
            for (int x = 5; x < c.w - 5; x++) {
                if (view_texel(MAP_TEX_ATLAS, c.x + x, c.y + y) == blue) continue;
                if (x < ink.x) ink.x = x;
                if (y < ink.y) ink.y = y;
                if (x > ink.w) ink.w = x;
                if (y > ink.h) ink.h = y;
            }
        ink.w += 1 - ink.x, ink.h += 1 - ink.y;
        CHECK(ink.w > 10 && ink.x >= 7 && ink.x + ink.w <= c.w - 7);
        CHECK(2 * ink.x + ink.w == c.w && 2 * ink.y + ink.h == c.h); // exactly in the middle, no half pixel
    }
    printf("looks: %u pictures, %u signs, %u of them at an edge; nothing cut off, off centre or in the way\n", looks, signs_seen, signs_cut);
}

// The small shard: exactly in the middle of its room in all four pictures of its turn, and the same shape on both sides.
static void test_small_shard(void) {
    unsigned widths = 0;
    use(2);
    frames(80, &one);
    for (int i = 0; i < 400; i++) {
        frame(NULL, &one);
        for (int k = 0; k < 3; k++) {
            const Box c = cell_shrunk(CELL_SHARD + k);
            const uint16_t ground = view_texel(MAP_TEX_ATLAS, c.x + 3, c.y + 3);
            Box ink = {99, 99, -1, -1};
            for (int y = 3; y < 13; y++)
                for (int x = 3; x < 13; x++) {
                    const bool on = view_texel(MAP_TEX_ATLAS, c.x + x, c.y + y) != ground;
                    CHECK(on == (view_texel(MAP_TEX_ATLAS, c.x + 15 - x, c.y + y) != ground));
                    if (!on) continue;
                    if (x < ink.x) ink.x = x;
                    if (y < ink.y) ink.y = y;
                    if (x > ink.w) ink.w = x;
                    if (y > ink.h) ink.h = y;
                }
            CHECK(ink.w > 0 && ink.x + ink.w == 15 && ink.y + ink.h == 15);
            widths |= 1u << (ink.w + 1 - ink.x);
        }
    }
    CHECK(widths == (1u << 2 | 1u << 4 | 1u << 6 | 1u << 8));
}

// Every room that was visited and still has a chest shows one in its middle, no other room does, at both scales.
static void test_chests(void) {
    int shown = 0, without = 0, by_switch = 0;
    for (int i = 0; i < ROOMS; i++) by_switch += room_switch(i);
    CHECK(by_switch == 4);
    for (int k = 1; k < 10; k++)
        for (int empty = 0; empty < 3; empty++)
            for (int far = 0; far < 2; far++) {
                map_init(&memory, view_back, view_atlas);
                use(k);
                for (int i = 0; i < ROOMS; i++) { // as saved, every chest closed again, every chest open
                    uint32_t at = 0x02028CA0 + 2 * rd16(0x089331AC + 0x28u * rooms[i].id + 0x24);
                    if (empty && rd16(at) >> 15) put16(at, empty == 1 ? 0x8000 : 0xFFFF);
                }
                m.far = far;
                frames(200, &one);
                m.far = far;
                frame(NULL, &one);
                CHECK(m.shown.kind == VIEW_AREA && m.far == far && list.count < MAP_QUADS / 2);
                int want = 0, got = 0;
                for (int i = area_first[k]; i < area_first[k] + area_count[k]; i++) {
                    const uint32_t record = rd16(0x089331AC + 0x28u * rooms[i].id + 0x24);
                    const unsigned v = rd16(0x02028CA0 + 2 * record), all = (1u << rd8(rd32(0x08D640A4 + 4 * record) + 4)) - 1;
                    const Box b = room_box(&rooms[i]);
                    const Point p = to_screen(b.x, b.y);
                    const int c = room_cell(i);
                    if (c < 0 || c >= CELL_STAR || !in_window((Point){p.x + b.w / 2, p.y + b.h / 2}, b.w)) continue;
                    if (!(v >> 15) || (v & all) == all || room_switch(i)) { without++; continue; }
                    const int half = cell_treasure(b.w >= 32 ? 0 : b.w >= 16 ? 1 : 2).w / 2, mx = p.x + b.w / 2, my = p.y + b.h / 2;
                    if (mx + half <= 0 || mx - half >= 320 || my + half <= 0 || my - half >= 240) continue; // only an edge of the room is in sight
                    want++;
                    for (int q = 0; q < list.count; q++)
                        for (int s = 0; s < 3; s++) {
                            const MapQuad *u = &list.quads[q];
                            const Box chest = cell_treasure(s);
                            got += u->tex == MAP_TEX_ATLAS && u->u == chest.x && u->v == chest.y && 2 * u->x + u->w == 2 * p.x + b.w && 2 * u->y + u->h == 2 * p.y + b.h;
                        }
                }
                int all_quads = 0;
                for (int q = 0; q < list.count; q++)
                    for (int s = 0; s < 3; s++) all_quads += list.quads[q].tex == MAP_TEX_ATLAS && list.quads[q].u == cell_treasure(s).x && list.quads[q].v == cell_treasure(s).y;
                if (got != want || all_quads != want) printf("area %d, case %d, far %d: %d chests wanted, %d in place, %d drawn\n", k, empty, far, want, got, all_quads);
                CHECK(got == want && all_quads == want && (empty < 2 || !want));
                shown += want;
            }
    CHECK(shown > 50 && without > 500);
    printf("chests: %d shown where one is left, none in %d other rooms\n", shown, without);
}

// Whom the CPU plays has the name CPU, and nothing but the name changes when a player drops out.
static void test_cpu(void) {
    for (int k = 0; k < 12; k++) {
        MapPlayers two = {.people = 3, .local = (uint8_t)(k & 1), .tag = {"Ann", "Benjamin", "CPU", "CPU"}};
        MapQuad before[4][8];
        int heads[4] = {0};
        use(3);
        const int at = area_first[3];
        for (unsigned s = 0; s < 4; s++) set_room(s, rooms[k % 3 == 0 ? at : k % 3 == 1 ? at + (int)s : at + (int)s / 2].id), see(at + (int)s);
        m.far = k & 2;
        frames(80, &two);
        if (k > 5) m.wanted = (View){VIEW_WORLD, 0}, m.alone = 1000, frames(36, &two);
        for (int s = 0; s < 4; s++) CHECK(m.tag_w[s] && !strcmp(m.tag[s], two.tag[s]));
        for (int turn = 0; turn < 2; turn++) {
            for (int step = 0; step < (turn ? 30 : 1); step++) {
                if (turn) frame(NULL, &two);
                int named[4] = {0}, head_n[4] = {0};
                for (int i = 0; i < list.count; i++) {
                    const MapQuad *q = &list.quads[i];
                    if (q->tex != MAP_TEX_ATLAS || q->w > 200) continue;
                    for (int s = 0; s < 4; s++) {
                        const Box c = cell_tag(s), h = cell_head(s);
                        named[s] += part_of(q, c) && q->y >= BTN_Y && q->x < LIST_W;
                        if (!part_of(q, h) || q->y + HEAD_Y >= BTN_Y || head_n[s] >= 8) continue; // the feet: not in the list
                        if (turn) CHECK(q->x == before[s][head_n[s]].x && abs(q->y - before[s][head_n[s]].y) < 2); // it may bob
                        else before[s][head_n[s]] = *q;
                        head_n[s]++;
                    }
                }
                for (int s = 0; s < 4; s++) {
                    CHECK(named[s] == 1); // a name on every picture, never the sign of the area
                    if (turn) CHECK(head_n[s] == heads[s] || (s == !two.local && !head_n[s])); // only players wait at the edge with an arrow
                    else heads[s] = head_n[s];
                }
            }
            two.people = (uint8_t)(1 << two.local), two.tag[!two.local] = "CPU";
        }
        CHECK(!strcmp(m.tag[!two.local], "CPU"));
    }
    MapPlayers alone = one;
    use(3), frames(80, &alone);
    for (int s = 0; s < 4; s++) CHECK(!m.tag_w[s]); // one player: no names
    CHECK(!together());
}

// --- Cost, counted on this computer ------------------------------------------------------------------

#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
static uint64_t instructions(void) {
    struct rusage_info_v4 r;
    return proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&r) ? 0 : r.ri_instructions;
}
#else
static uint64_t instructions(void) { return 0; }
#endif

// Instructions per update, the least of several equal runs. Areas change every 400 frames, the finger
// drags half of the time, rooms are chosen, and four persons have names.
static void test_cost(void) {
    enum { N = 6000, RUNS = 7 };
    static uint32_t least[N];
    static uint8_t kind[N], redrawn[N];
    static const char *const what[] = {"map shown", "preparing a view", "fading"};
    uint64_t own = ~0ull;
    int drawn = 0, quads_most = 0;
    for (int k = 0; k < 1000; k++) {
        uint64_t a = instructions(), b = instructions();
        if (b - a < own) own = b - a;
    }
    memset(least, 0xFF, sizeof least);
    for (int run = 0; run < RUNS; run++) {
        seed = 77;
        CHECK(map_init(&memory, view_back, view_atlas));
        memcpy(ram, state[1], RAM);
        for (int k = 0; k < N; k++) {
            MapInput in = {k / 40 % 2, (int16_t)(160 + k % 40 * (k / 80 % 2) * 3), 120};
            if (k % 400 == 0) set_room(0, rooms[rnd(ROOMS)].id);
            if (k % 1600 == 1200) m.wanted = (View){VIEW_WORLD, 0}, m.alone = 200;
            kind[k] = !m.prepared ? 1 : m.fade ? 2 : 0;
            uint64_t a = instructions();
            redrawn[k] = map_update(&in, &four);
            uint64_t used = instructions() - a - own;
            if (used < least[k]) least[k] = (uint32_t)used;
            list = map_draw_list();
            if (list.count > quads_most) quads_most = list.count;
        }
    }
    uint64_t total = 0;
    for (int w = 0; w < 3; w++) {
        uint64_t sum = 0, n = 0, most = 0;
        for (int k = 0; k < N; k++) {
            if (kind[k] != w) continue;
            sum += least[k], n++;
            if (least[k] > most) most = least[k];
        }
        total += sum;
        if (n) printf("cost: %-16s %5d frames, %7d instructions on average, %7d at most\n", what[w], (int)n, (int)(sum / n), (int)most);
    }
    for (int k = 0; k < N; k++) drawn += redrawn[k];
    printf("cost: all %d instructions on average; %d of %d frames redrawn, at most %d quads\n", (int)(total / N), drawn, N, quads_most);
}

// --- Pictures to look at ---------------------------------------------------------------------------

static void picture(const char *name) {
    static Picture p;
    char file[512];
    draw_all();
    list = map_draw_list();
    view_draw(&p, &list, NULL);
    snprintf(file, sizeof file, "%s/%s.ppm", pictures, name);
    view_save(file, p.px[0][0], 320, 240);
}

// The game's pause map on the left, 240x160 in the middle of a black screen, and this map on the right.
static void beside(int s, int a) {
    static uint8_t two[240][640][3];
    static Picture p;
    char file[512];
    size_t size;
    snprintf(file, sizeof file, "%s/s%02d_%d.bin", dir, s, a);
    uint8_t *o = load(file, &size);
    if (!o) return;
    use(s);
    if (known.kirby[0].area != a) m.wanted = (View){VIEW_AREA, (uint8_t)a}, m.alone = 1000;
    frames(70, &one);
    draw_all();
    list = map_draw_list();
    view_draw(&p, &list, NULL);
    memset(two, 0, sizeof two);
    for (int y = 0; y < 240; y++) {
        if (y >= 40 && y < 200) memcpy(two[y][40], o + PICTURE + (y - 40) * 720, 720);
        memcpy(two[y][320], p.px[y], 960);
    }
    snprintf(file, sizeof file, "%s/original_%02d_%d.ppm", pictures, s, a);
    view_save(file, two[0][0], 640, 240);
    free(o);
}

static void make_pictures(void) {
    for (int a = 1; a <= 9; a++) beside(a, a);
    beside(10, 1), beside(4, 7), beside(7, 3);
    static const char *const kind[] = {"near", "far", "world"};
    char name[40];
    for (int s = 0; s < states; s++) {
        const MapPlayers *pl = s % 2 ? &four : &one;
        use(s);
        for (int k = 0; k < 3; k++) {
            m.far = k == 1;
            if (k == 2) tap(230, 220, pl);
            frames(80, pl);
            snprintf(name, sizeof name, "%s_%02d", kind[k], s);
            picture(name);
        }
        m.far = false;
    }
    use(1);
    for (int a = 0; a < 28; a++) { // every hat in the list and on the button
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t at = 0x20EE0 + 0x1A8 * k;
            ram[at + 0x103] = (uint8_t)(a > 26 ? 14 : a), ram[at + 0xDF] = (uint8_t)k;
            put16(0x02000000 + at + 0xD4, a > 26 ? 0x37 : 0x100);
        }
        frames(80, a % 2 ? &four : &one);
        snprintf(name, sizeof name, "hats_%02d", a);
        picture(name);
    }
    for (int k = 0; k < 24; k++) { // many in one place, and at the edges
        int home = k * 11 % ROOMS, first = area_first[rooms[home].area], n = area_count[rooms[home].area];
        for (unsigned p = 0; p < 4; p++) {
            set_room(p, rooms[k % 2 ? home : first + (home - first + (int)p * (k / 2) * 3) % n].id);
            ram[0x20EE0 + 0x1A8 * p + 0x103] = (uint8_t)((k * 4 + (int)p) % 27);
        }
        m.far = k % 4 > 1;
        frames(80, &four);
        snprintf(name, sizeof name, "crowd_%02d", k);
        picture(name);
    }
    static const char *const called[3][4] = {{"Ann", "Benjamin", "Mr. Yellow", "Lime"}, {"Mr. Yellow_9", "WWWWWWWWWWWW", "Ann", "gjpqy-Lime"}, {"WWWWWWWWWWWW", "WWWWWWWWWWWW", "Mr. Yellow_9", "Ann"}};
    for (int k = 0; k < 3; k++) { // the three layouts of the list
        MapPlayers pl = {.people = 15};
        for (int i = 0; i < 4; i++) pl.tag[i] = called[k][i];
        use(3);
        set_room(1, 0x323);
        frames(80, &pl);
        snprintf(name, sizeof name, "names_%d", k + 1);
        picture(name);
    }
    static const char *const cpus[3][4] = {{"Ann", "Ben", "CPU", "CPU"}, {"Ann", "CPU", "CPU", "CPU"}, {"WWWWWWWWWWWW", "WWWWWWWWWWWW", "Mr. Yellow_9", "CPU"}};
    for (int k = 0; k < 6; k++) {
        MapPlayers pl = {.people = (uint8_t[]){3, 1, 7}[k / 2]};
        for (int i = 0; i < 4; i++) pl.tag[i] = cpus[k / 2][i];
        use(3);
        frames(80, &pl);
        if (k % 2) tap(230, 220, &pl), frames(80, &pl);
        snprintf(name, sizeof name, "cpu_%d%s", k / 2 + 1, k % 2 ? "_world" : "");
        picture(name);
    }
    m.far = false;
    use(1);
    frames(80, &one);
    tap(160, 120, &one);
    picture("note_1");
    use(3);
    frames(10, &one);
    choose(area_first[3]);
    frames(8, &one);
    picture("note_2");
    use(1);
    set_room(0, 0x323), set_room(1, 0x323), set_room(2, 0x323), set_room(3, 0x323);
    put16(0x0203897C, 0);
    frames(140, &one);
    picture("opening");
    for (int k = 0; k < 4; k++) { // the same online, with a game going on and names
        static const char *const who[4][4] = {{"Ann", "Benjamin", "Mr. Yellow", "Lime"}, {"Ann", "CPU", "CPU", "CPU"}, {"WWWWWWWWWWWW", "WWWWWWWWWWWW", "WWWWWWWWWWWW", "WWWWWWWWWWWW"}, {"Mr. Yellow_9", "gjpqy-Lime", "Al", "CPU"}};
        MapPlayers pl = {.people = 15};
        for (int i = 0; i < 4; i++) pl.tag[i] = who[k][i];
        frames(140, &pl);
        snprintf(name, sizeof name, "opening_%d", k + 1);
        picture(name);
    }
    memset(ram, 0, RAM);
    map_reset();
    frames(140, &one);
    picture("title");
}

// The heads in our own spray paints, with every ability and as a UFO: the same dots as another program draws by the same rule.
static void test_heads(void) {
    static const uint64_t want[PAINT_COUNT] = {
        0x29a0f19b98693a4du, 0x4803561a9a30ae52u, 0x91f80ee75d660a79u,
        0x31d36f759db58279u, 0xd8741e46eca654c7u, 0xc9d12dce1cc5ff8fu,
        0x1daf20e3161610beu, 0xc6b8132db8be223cu, 0xa5803810e544b5abu,
        0x7751dda3d2a62e83u,
    };
    static uint16_t dots[28][32 * 32];
    for (int c = 0; c < PAINT_COUNT; c++) {
        for (int a = 0; a < 28; a++) { // the last one is the UFO
            KirbyView k[MAP_PLAYERS] = {{.color = (uint8_t)(PAINT_OURS + c), .ability = a < 27 ? (uint8_t)a : 14, .ufo = a == 27}};
            while (tex_heads(k)) {}
            for (int i = 0; i < 32 * 32; i++) {
                const uint16_t v = view_texel(MAP_TEX_ATLAS, cell_head(0).x + i % 32, cell_head(0).y + i / 32);
                dots[a][i] = v ? (uint16_t)(0x8000 | v >> 11 | (v >> 1 & 0x3E0) | (v & 0x3E) << 9) : 0;
            }
        }
        CHECK(hash((const uint8_t *)dots, sizeof dots) == want[c]);
    }
}

int main(int argc, char **argv) {
    size_t n;
    if (argc < 3) return 2;
    rom = load(argv[1], &rom_size), dir = argv[2];
    CHECK(rom);
    memory = (MapMemory){rom, rom_size, ram, ram + 0x40000};
    for (; states < STATES; states++) {
        char f[512];
        snprintf(f, sizeof f, "%s/s%02d.bin", dir, states);
        if (!(state[states] = load(f, &n))) break;
        CHECK(n == RAM);
    }
    CHECK(states > 9 && map_init(&memory, view_back, view_atlas));
    if (argc > 3) {
        pictures = argv[3];
        make_pictures();
        return 0;
    }
#ifndef COST_ONLY
    test_original();
    test_badges();
    test_rooms();
    test_door();
    test_small_shard();
    test_chests();
    test_cpu();
    test_touch();
    test_scenes();
    test_looks();
    test_heads();
    test_animation();
    test_flicker();
    test_read_only();
    test_damage();
#endif
    test_cost();
    CHECK(!view_errors);
    printf("%lu checks passed\n", checks);
}

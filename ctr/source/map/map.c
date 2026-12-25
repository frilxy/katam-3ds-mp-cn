// The map screen: which view is shown, touch, the camera, and the list of things to draw.
#include "map.h"
#include "../nametag.h"
#include "map_int.h"
#include <string.h>

enum {
    WIN_Y = 32,
    WIN_H = 176, // the map, exactly as high as the game's picture behind it
    BAR_H = 32,
    BACK_X = 32, // the picture is 256 wide. It goes on mirrored at the sides and below the bars
    MID_X = 160,
    MID_Y = WIN_Y + WIN_H / 2,
    FADE = 8, // frames
    LIST_W = 176,
    BTN_W = 48,
    BTN_Y = 208,

    DRAG_FROM = 6, // pixels a finger may slip and still tap
    GRACE = 2, // frames a finger may be lost
    BACK_TO_ME = 10 * 60, // frames without touch until the map follows the player again
    LOOK_AWAY = 20 * 60, // the same while another area or the world is open
    MOVED_ON = 2 * 60, // the same once the player has gone to another area meanwhile

    LABEL_FIRST = 0x08361A58,
    LABEL_COUNT = 0x08361A6E,
    LABEL_LIST = 0x08361A7C,
    HEADS_NORMAL = 0x08363A90, // where four Kirbys stand in a room
    HEADS_BIG = 0x08363A98,
    BONUS_ROOMS = 0x3D4,
    WORLD_SPOTS = 0x08D6115C,
    WORLD_DOT_MAP = 0x08359C28,
    WORLD_DOORS = 0x08359C08,
};

typedef struct {
    int x, y;
} Point;
typedef struct {
    int16_t x, y;
    uint8_t what;
} Label;

static struct {
    bool ready;
    View shown, wanted;
    bool prepared; // the textures belong to `shown`
    int fade; // 0 = visible, FADE = white
    bool far; // the small scale: 8 px steps instead of 16
    int32_t cam_x, cam_y; // middle of the window in map pixels of the present scale, 24.8
    int32_t run_x, run_y; // 24.8 per frame, after a drag
    int lo_x, hi_x, lo_y, hi_y; // limits of the camera, at the large scale
    int follow; // slot, or -1
    int alone; // frames until the map is automatic again, 0 = it is
    bool moved_on; // the player changed areas while an area without them was open
    uint8_t my_area; // last area of the player that has a place on a map
    bool opening; // before the first area: no map yet
    int chosen; // room, or -1
    Label label[20];
    int labels;
    uint8_t local, people;
    char tag[MAP_PLAYERS][MAP_TAG_MAX + 1];
    uint8_t tag_w[MAP_PLAYERS], tag_new; // bits
    uint8_t note_new; // bits
    char note[2][28];
    uint8_t note_w[2];
    uint32_t version;
    unsigned clock;
    int pressed, press_time;
} m;

static struct {
    bool down, drag;
    int lost, held;
    Point start, last;
    Point trail[4];
    int target;
} t;

static MapQuad quad[MAP_QUADS];
static int quads;

// --- Geometry ----------------------------------------------------------------------

static int scale(int v) { return m.far ? v >> 1 : v; }

static Box room_box(const Room *r) {
    int size = r->type == ROOM_NORMAL ? 16 : 32;
    return (Box){scale(r->col * 8), scale(r->row * 8), scale(size), scale(size)};
}

static Point room_mid(int i) {
    Box b = room_box(&rooms[i]);
    return (Point){b.x + b.w / 2, b.y + b.h / 2};
}

static Point to_screen(int x, int y) {
    return (Point){MID_X + x - ((m.cam_x + 128) >> 8), MID_Y + y - ((m.cam_y + 128) >> 8)};
}

// 0 = up, then clockwise.
static int direction(int dx, int dy) {
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (ax * 5 < ay * 2) return dy < 0 ? 0 : 4;
    if (ay * 5 < ax * 2) return dx < 0 ? 6 : 2;
    return dx > 0 ? (dy < 0 ? 1 : 3) : (dy < 0 ? 7 : 5);
}

static const Point way[8] = {{0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};

// --- What may be shown ----------------------------------------------------------------

static bool mapped(uint8_t area) { return area < AREAS && known.area[area] == AREA_MAPPED; }

// The picture of a room as the game would choose it, or -1 if the player does not know the room.
static int room_cell(int i) {
    const Room *r = &rooms[i];
    int seen = known.seen[i];
    if (!mapped(r->area)) {
        if (r->id == area_map_room(r->area)) return CELL_CHEST;
        if (!seen && i != known.kirby[m.local].index) return -1;
    } else if (r->id == area_boss_room(r->area) && !(known.shards >> area_shard(r->area) & 1)) {
        return CELL_SHARD + seen;
    }
    return (r->type == ROOM_NORMAL ? CELL_NORMAL : r->type == ROOM_BIG ? CELL_BIG : CELL_STAR) + seen;
}

// Where the world map shows a Kirby in this room.
static bool world_spot(int slot, Point *p) {
    const KirbyView *k = &known.kirby[slot];
    if (k->area >= AREAS) return false;
    uint32_t at = rd32(WORLD_SPOTS + 4u * k->area);
    for (int n = 0; n < 80; n++, at += 12) {
        uint32_t room = rd32(at);
        if (!room) return false;
        if (room == k->room) {
            if (!rd16(at + 4 + 2u * (unsigned)slot)) return false; // the Dimension Mirror is not on it
            *p = (Point){BACK_X + 8 + rd8(at + 4 + 2u * (unsigned)slot), WIN_Y + 8 + 7 + rd8(at + 5 + 2u * (unsigned)slot)};
            return true;
        }
    }
    return false;
}

static bool in_bonus_game(const KirbyView *k) { return k->area == 10 && k->room >= BONUS_ROOMS; }

static View view_of(int slot) {
    const KirbyView *k = &known.kirby[slot];
    Point p;
    if (!known.playing) return (View){VIEW_IDLE, 1};
    if (k->index >= 0) return (View){VIEW_AREA, k->area};
    if (k->area == 0 && !mapped(0)) return (View){VIEW_IDLE, 1}; // the game has no map there either
    if (world_spot(slot, &p) || (k->area == 10 && !in_bonus_game(k))) return (View){VIEW_WORLD, 0};
    return m.wanted; // a bonus game or a scene: stay where the player came from
}

static bool same_view(View a, View b) { return a.kind == b.kind && a.area == b.area; }

static int areas_known(void) {
    int n = 0;
    for (int a = 1; a <= 9; a++) n += known.area[a] != AREA_HIDDEN;
    return n;
}

// --- Camera ---------------------------------------------------------------------------

static void find_limits(void) {
    m.lo_x = m.lo_y = 9999, m.hi_x = m.hi_y = -9999;
    if (m.shown.kind != VIEW_AREA) return;
    for (int i = area_first[m.shown.area]; i < area_first[m.shown.area] + area_count[m.shown.area]; i++) {
        if (room_cell(i) < 0) continue;
        int size = rooms[i].type == ROOM_NORMAL ? 16 : 32, x = rooms[i].col * 8, y = rooms[i].row * 8;
        if (x < m.lo_x) m.lo_x = x;
        if (y < m.lo_y) m.lo_y = y;
        if (x + size > m.hi_x) m.hi_x = x + size;
        if (y + size > m.hi_y) m.hi_y = y + size;
    }
    if (m.lo_x > m.hi_x) m.lo_x = m.lo_y = 0, m.hi_x = m.hi_y = 32;
}

static int32_t clamp_axis(int32_t v, int lo, int hi, int window, int margin) {
    int32_t from = (scale(lo) - margin + window / 2) * 256, to = (scale(hi) + margin - window / 2) * 256;
    if (from > to) from = to = (from + to) / 2;
    return v < from ? from : v > to ? to : v;
}

static Point clamp_camera(int32_t x, int32_t y) {
    return (Point){clamp_axis(x, m.lo_x, m.hi_x, 320, 32), clamp_axis(y, m.lo_y, m.hi_y, WIN_H, 24)};
}

static Point follow_point(void) {
    if (m.follow >= 0) {
        const KirbyView *k = &known.kirby[m.follow];
        if (k->index >= 0 && k->area == m.shown.area) {
            Point p = room_mid(k->index);
            return clamp_camera(p.x * 256, p.y * 256);
        }
    }
    return clamp_camera(m.cam_x, m.cam_y);
}

static void camera_jump(void) {
    if (m.follow < 0 || known.kirby[m.follow].index < 0 || known.kirby[m.follow].area != m.shown.area)
        m.cam_x = scale(m.lo_x + m.hi_x) * 128, m.cam_y = scale(m.lo_y + m.hi_y) * 128;
    Point p = follow_point();
    m.cam_x = p.x, m.cam_y = p.y;
}

static int32_t glide(int32_t from, int32_t to) {
    int32_t d = to - from;
    return d > -192 && d < 192 ? to : from + d / 8 + (d > 0 ? 64 : -64);
}

static void camera_step(void) {
    if (m.shown.kind != VIEW_AREA || (t.down && t.drag)) return;
    if (m.run_x || m.run_y) {
        Point p = clamp_camera(m.cam_x + m.run_x, m.cam_y + m.run_y);
        m.cam_x = p.x, m.cam_y = p.y;
        m.run_x = m.run_x * 14 / 16, m.run_y = m.run_y * 14 / 16;
        if (m.run_x < 64 && m.run_x > -64) m.run_x = 0;
        if (m.run_y < 64 && m.run_y > -64) m.run_y = 0;
        return;
    }
    Point p = follow_point();
    m.cam_x = glide(m.cam_x, p.x), m.cam_y = glide(m.cam_y, p.y);
}

// --- Notes about a room ------------------------------------------------------------------

static void choose(int room) {
    m.chosen = room;
    m.note[0][0] = m.note[1][0] = 0;
    m.note_new = 3;
    if (room < 0) return;
    const Room *r = &rooms[room];
    const char *kind = r->type == ROOM_STAR ? "STAR ROOM" : r->type == ROOM_BIG ? "BIG ROOM" : "ROOM";
    int cell = room_cell(room);
    if (mapped(r->area)) {
        if (r->id == area_boss_room(r->area)) kind = "BOSS";
        for (int i = 0; i < m.labels; i++) { // a sign belongs to the room it touches
            int dx = m.label[i].x - r->col * 8 - 16, dy = m.label[i].y - r->row * 8 - 32;
            if (m.label[i].what == 1 && dx > -12 && dx < 12 && dy > -12 && dy < 12) kind = "GOAL";
        }
    }
    strcpy(m.note[0], cell == CELL_CHEST ? "MAP CHEST" : kind);
    strcpy(m.note[1], known.seen[room] == DONE ? "ALL FOUND HERE" : known.seen[room] == SEEN ? "CHESTS LEFT HERE" : "NOT VISITED YET");
}

// --- Touch ---------------------------------------------------------------------------------

enum { HIT_NONE, HIT_MAP, HIT_LEFT, HIT_RIGHT, HIT_LIST, HIT_WORLD = HIT_LIST + MAP_PLAYERS, HIT_ZOOM, HIT_FIND };

static int hit(Point p) {
    if (m.shown.kind == VIEW_IDLE || p.x < 0 || p.x >= 320 || p.y < 0 || p.y >= 240) return HIT_NONE;
    if (p.y >= WIN_Y && p.y < WIN_Y + WIN_H) return HIT_MAP;
    if (p.y < BAR_H) {
        if (m.shown.kind != VIEW_AREA || areas_known() < 2) return HIT_NONE;
        return p.x < 48 ? HIT_LEFT : p.x >= 272 ? HIT_RIGHT : HIT_NONE;
    }
    if (p.x < LIST_W) return HIT_LIST + (p.y >= BTN_Y + 16) * 2 + (p.x >= LIST_W / 2);
    int b = HIT_WORLD + (p.x - LIST_W) / BTN_W;
    return b == HIT_ZOOM && m.shown.kind != VIEW_AREA ? HIT_NONE : b;
}

static void look_at(View v, int follow) {
    m.wanted = v;
    m.follow = follow;
    m.run_x = m.run_y = 0;
    m.moved_on = false;
    if (m.chosen >= 0) choose(-1);
}

static void automatic(void) {
    m.alone = 0;
    look_at(view_of(m.local), m.local);
}

static void next_area(int by) {
    int a = m.wanted.area;
    if (m.wanted.kind != VIEW_AREA) return;
    do {
        a = (a + by + 8) % 9 + 1;
    } while (known.area[a] == AREA_HIDDEN && a != m.wanted.area);
    look_at((View){VIEW_AREA, (uint8_t)a}, m.local);
}

static void press(int what) {
    m.pressed = what, m.press_time = 8;
    switch (what) {
    case HIT_LEFT: next_area(-1); break;
    case HIT_RIGHT: next_area(1); break;
    case HIT_FIND: automatic(); return;
    case HIT_ZOOM:
        m.cam_x = m.far ? m.cam_x * 2 : m.cam_x / 2, m.cam_y = m.far ? m.cam_y * 2 : m.cam_y / 2;
        m.run_x = m.run_y = 0;
        m.far = !m.far;
        return;
    case HIT_WORLD:
        if (m.shown.kind == VIEW_AREA) {
            look_at((View){VIEW_WORLD, 0}, m.local);
        } else {
            View v = view_of(m.local);
            for (int a = 1; a <= 9 && v.kind != VIEW_AREA; a++)
                if (known.area[a] != AREA_HIDDEN) v = (View){VIEW_AREA, (uint8_t)a};
            look_at(v, m.local);
        }
        break;
    default:
        if (what < HIT_LIST || what >= HIT_WORLD) break;
        if (m.chosen >= 0) { // the list is behind the note
            choose(-1);
        } else if (what - HIT_LIST == m.local) {
            automatic();
            return;
        } else {
            View v = view_of(what - HIT_LIST);
            if (v.kind == VIEW_AREA && known.area[v.area] == AREA_HIDDEN) v = (View){VIEW_WORLD, 0};
            if (v.kind != VIEW_IDLE) look_at(v, what - HIT_LIST);
        }
    }
    m.alone = same_view(m.wanted, view_of(m.local)) ? BACK_TO_ME : LOOK_AWAY;
}

static void tap_map(Point p) {
    int best = -1, near = 20 * 20;
    m.alone = m.alone > BACK_TO_ME ? m.alone : BACK_TO_ME;
    if (m.shown.kind == VIEW_WORLD) { // a door opens the map of the area behind it
        for (unsigned d = 1; d < DOORS; d++) {
            int at = rd16(WORLD_DOT_MAP + 2 * d), dx = BACK_X + at % 32 * 8 + 4 - p.x, dy = WIN_Y + at / 32 * 8 + 4 - p.y;
            int room = room_find(rd16(WORLD_DOORS + 2 * d));
            if (dx * dx + dy * dy >= near || room < 0 || !(known.doors >> d & 1)) continue;
            near = dx * dx + dy * dy, best = room;
        }
        if (best < 0 || known.area[rooms[best].area] == AREA_HIDDEN) return;
        look_at((View){VIEW_AREA, rooms[best].area}, -1);
        m.alone = LOOK_AWAY;
        return;
    }
    for (int i = area_first[m.shown.area]; i < area_first[m.shown.area] + area_count[m.shown.area]; i++) {
        if (room_cell(i) < 0) continue;
        Box b = room_box(&rooms[i]);
        Point s = to_screen(b.x + b.w / 2, b.y + b.h / 2);
        int dx = s.x - p.x, dy = s.y - p.y, reach = b.w / 2 > 16 ? b.w / 2 : 16;
        if (dx > reach || dx < -reach || dy > reach || dy < -reach || dx * dx + dy * dy >= near) continue;
        near = dx * dx + dy * dy, best = i;
    }
    choose(best == m.chosen ? -1 : best);
}

static void touch_step(const MapInput *in) {
    Point p = {in->x, in->y};
    if (in->down && p.x >= 0 && p.x < 320 && p.y >= 0 && p.y < 240) {
        t.lost = 0;
        if (!t.down) {
            memset(&t, 0, sizeof t);
            t.down = true;
            t.start = t.last = p;
            for (int i = 0; i < 4; i++) t.trail[i] = p;
            t.target = m.fade ? HIT_NONE : hit(p);
            m.run_x = m.run_y = 0;
            if (t.target > HIT_MAP) press(t.target);
            return;
        }
        t.held++;
        if (t.target != HIT_MAP || m.shown.kind != VIEW_AREA || m.fade) return;
        int dx = p.x - t.last.x, dy = p.y - t.last.y;
        if ((dx > 80 || dx < -80 || dy > 80 || dy < -80) && t.held > 1) { // a bad sample of a lifting finger
            t.held = 0;
            return;
        }
        if (!t.drag) {
            int sx = p.x - t.start.x, sy = p.y - t.start.y;
            if (sx <= DRAG_FROM && sx >= -DRAG_FROM && sy <= DRAG_FROM && sy >= -DRAG_FROM) return;
            t.drag = true;
            m.follow = -1;
        }
        Point c = clamp_camera(m.cam_x - dx * 256, m.cam_y - dy * 256);
        m.cam_x = c.x, m.cam_y = c.y;
        memmove(t.trail + 1, t.trail, 3 * sizeof *t.trail);
        t.trail[0] = t.last = p;
        m.alone = m.alone > BACK_TO_ME ? m.alone : BACK_TO_ME;
        return;
    }
    if (!t.down || ++t.lost <= GRACE) return;
    t.down = false;
    if (t.target != HIT_MAP || m.fade) return;
    if (t.drag) { // the newest sample is left out: it is often wrong
        m.run_x = -(t.trail[1].x - t.trail[3].x) * 128;
        m.run_y = -(t.trail[1].y - t.trail[3].y) * 128;
    } else {
        tap_map(t.start);
    }
}

// --- Drawing ---------------------------------------------------------------------------------

static void put(MapQuad q) {
    if (quads < MAP_QUADS && q.w && q.h && q.x < 320 && q.y < 240 && q.x + q.w > 0 && q.y + q.h > 0) quad[quads++] = q;
}

static void cell_part(Box c, int u, int v, int w, int h, int x, int y, int flip) {
    put((MapQuad){.x = (int16_t)x, .y = (int16_t)y, .w = (uint16_t)w, .h = (uint16_t)h, .u = (uint16_t)(c.x + u),
                  .v = (uint16_t)(c.y + v), .tex = MAP_TEX_ATLAS, .flip = (uint8_t)flip});
}

static void cell(Box c, int x, int y) { cell_part(c, 0, 0, c.w, c.h, x, y, 0); }
static void plain(int x, int y, int w, int h, uint32_t rgba) {
    put((MapQuad){.x = (int16_t)x, .y = (int16_t)y, .w = (uint16_t)w, .h = (uint16_t)h, .tex = MAP_PLAIN, .rgba = rgba});
}

static void back_band(int y, int v, int h, int flip) {
    MapQuad q = {.y = (int16_t)y, .h = (uint16_t)h, .v = (uint16_t)v, .tex = MAP_TEX_BACK};
    q.x = 0, q.w = BACK_X, q.u = 0, q.flip = (uint8_t)(flip | MAP_FLIP_X);
    put(q);
    q.x = BACK_X, q.w = 256, q.flip = (uint8_t)flip;
    put(q);
    q.x = BACK_X + 256, q.w = BACK_X, q.u = 256 - BACK_X, q.flip = (uint8_t)(flip | MAP_FLIP_X);
    put(q);
}

static bool in_window(Point p, int margin) {
    return p.x > -margin && p.x < 320 + margin && p.y > WIN_Y - margin && p.y < WIN_Y + WIN_H + margin;
}

static void head(int slot, int x, int y) { cell(cell_head(slot), x - HEAD_X, y - HEAD_Y); }

static void draw_paths(void) {
    int step = m.far ? 8 : 16, cut = m.far ? 4 : 0;
    Point o = to_screen(0, 0);
    for (int i = 0; i < paths; i++) {
        int x = o.x + path[i].x * step, y = o.y + path[i].y * step;
        // At the small scale the middle of each piece is shown, so lines stay whole and sharp.
        if (in_window((Point){x + step / 2, y + step / 2}, step)) cell_part(cell_path(path[i].cell), cut, cut, step, step, x, y, 0);
    }
}

static void draw_room(int i) {
    int c = room_cell(i);
    if (c < 0) return;
    Box b = room_box(&rooms[i]), from = cell_room(c);
    Point p = to_screen(b.x, b.y);
    if (!in_window((Point){p.x + b.w / 2, p.y + b.h / 2}, b.w)) return;
    if (!m.far) {
        cell(from, p.x, p.y);
    } else if (c >= CELL_STAR) {
        cell_part(from, 8, 8, 16, 16, p.x, p.y, 0); // the star, chest or shard in the middle
    } else if (c >= CELL_BIG) {
        cell(cell_room(c - CELL_BIG), p.x, p.y); // looks like a normal room at the large scale
    } else {
        cell(cell_small(c), p.x, p.y);
    }
}

static void draw_frame(Box b, bool chosen, int out) {
    Point p = to_screen(b.x, b.y);
    Box c = cell_corner(chosen);
    int x0 = p.x - out, y0 = p.y - out, x1 = p.x + b.w + out - 8, y1 = p.y + b.h + out - 8;
    cell(c, x0, y0);
    cell_part(c, 0, 0, 8, 8, x1, y0, MAP_FLIP_X);
    cell_part(c, 0, 0, 8, 8, x0, y1, MAP_FLIP_Y);
    cell_part(c, 0, 0, 8, 8, x1, y1, MAP_FLIP_X | MAP_FLIP_Y);
}

// Which way the exits of a room lead: bits 0-7 = directions, 8-15 = the same if nobody was there yet.
static unsigned exit_ways(int from) {
    unsigned ways = 0;
    Point a = room_mid(from);
    for (int i = 0; i < known.exits; i++) {
        const Exit *e = &known.exit[i];
        if (e->index < 0 || (!mapped(m.shown.area) && !known.seen[e->index])) continue;
        Point b = room_mid(e->index);
        if (e->area != m.shown.area) { // another area: towards its sign
            int near = 90 * 90, found = -1;
            for (int k = 0; k < m.labels && mapped(m.shown.area); k++) {
                int dx = m.label[k].x - rooms[from].col * 8 - 8, dy = m.label[k].y - rooms[from].row * 8 - 8;
                if (m.label[k].what == e->area + 1 && dx * dx + dy * dy < near) near = dx * dx + dy * dy, found = k;
            }
            if (found < 0) continue;
            b = (Point){scale(m.label[found].x), scale(m.label[found].y)};
        }
        ways |= 1u << (direction(b.x - a.x, b.y - a.y) + (known.seen[e->index] ? 0 : 8));
    }
    return ways;
}

static void draw_exits(int room, unsigned ways) {
    Box b = room_box(&rooms[room]);
    Point mid = to_screen(b.x + b.w / 2, b.y + b.h / 2);
    int beat = (int)(m.clock >> 3 & 3);
    for (int d = 0; d < 8; d++) {
        bool fresh = ways >> (d + 8) & 1;
        if (!fresh && !(ways >> d & 1)) continue;
        int off = b.w / 2 + (d % 2 ? 6 : 8) + (fresh ? (beat == 3 ? 1 : beat) : 0);
        cell(cell_exit(d, fresh), mid.x + way[d].x * off - 8, mid.y + way[d].y * off - 8);
    }
}

static Point head_spot(int slot) {
    const Room *r = &rooms[known.kirby[slot].index];
    uint32_t at = (r->type == ROOM_NORMAL ? HEADS_NORMAL : HEADS_BIG) + 2u * (unsigned)slot;
    return to_screen(scale(r->col * 8 + rd8(at)), scale(r->row * 8 + rd8(at + 1)));
}

static void draw_tag(int slot, int mid, int y) {
    int w = m.tag_w[slot], x = mid - w / 2;
    if (!w) return;
    x = x < 1 ? 1 : x > 319 - w ? 319 - w : x;
    cell_part(cell_tag(slot), 0, 0, w, 11, x, y, 0);
}

static bool is_person(int slot) { return m.people >> slot & 1; }

static void draw_area(void) {
    const KirbyView *me = &known.kirby[m.local];
    bool here = me->index >= 0 && me->area == m.shown.area;
    int first = area_first[m.shown.area], end = first + area_count[m.shown.area];
    draw_paths();
    for (int i = first; i < end; i++) draw_room(i);
    if (mapped(m.shown.area)) {
        for (int i = 0; i < m.labels; i++) {
            Point p = to_screen(scale(m.label[i].x), scale(m.label[i].y));
            if (in_window(p, 24)) cell(cell_label(m.label[i].what), p.x - 24, p.y - 4);
        }
    }
    unsigned ways = here && !m.far ? exit_ways(me->index) : 0; // no room for arrows at the small scale
    if (here) {
        draw_exits(me->index, ways);
        draw_frame(room_box(&rooms[me->index]), false, 3 + (int)(m.clock >> 4 & 1));
    }
    if (m.chosen >= 0) draw_frame(room_box(&rooms[m.chosen]), true, 3);

    for (int n = 0; n <= MAP_PLAYERS; n++) { // slot 0 above slot 3, and the own Kirby above all
        int s = n == MAP_PLAYERS ? m.local : MAP_PLAYERS - 1 - n;
        const KirbyView *k = &known.kirby[s];
        if ((s == m.local) != (n == MAP_PLAYERS) || k->index < 0 || k->area != m.shown.area) continue;
        Point p = head_spot(s);
        if (in_window(p, 0) || !is_person(s)) {
            if (in_window(p, 16)) head(s, p.x, p.y);
            continue;
        }
        Point e = p; // out of the window: at its edge, with an arrow
        e.x = e.x < 24 ? 24 : e.x > 296 ? 296 : e.x;
        e.y = e.y < WIN_Y + 28 ? WIN_Y + 28 : e.y > WIN_Y + WIN_H - 22 ? WIN_Y + WIN_H - 22 : e.y;
        int d = direction(p.x - e.x, p.y - e.y);
        head(s, e.x, e.y);
        cell(cell_exit(d, false), e.x + way[d].x * 15 - 8, e.y - 1 + way[d].y * 15 - 8);
    }
    for (int s = 0; s < MAP_PLAYERS; s++) { // names above the room, one per line, or below it at the top edge
        const KirbyView *k = &known.kirby[s];
        if (!is_person(s) || k->index < 0 || k->area != m.shown.area) continue;
        Box b = room_box(&rooms[k->index]);
        Point p = to_screen(b.x + b.w / 2, b.y);
        int line = 0, lines = 0, arrow_up = 0, arrow_down = 0;
        for (int o = 0; o < MAP_PLAYERS; o++) {
            bool with = is_person(o) && known.kirby[o].index == k->index;
            line += with && o < s, lines += with;
        }
        if (here && k->index == me->index) arrow_up = ways & 0x101 ? 14 : 0, arrow_down = ways & 0x1010 ? 14 : 0;
        if (!in_window((Point){p.x, p.y + b.h / 2}, 0)) continue;
        if (p.y - 4 - arrow_up - 11 * lines > WIN_Y) draw_tag(s, p.x, p.y - 15 - arrow_up - 11 * line);
        else draw_tag(s, p.x, p.y + b.h + 5 + arrow_down + 11 * line);
    }
}

static void draw_world(void) {
    Point p;
    for (int n = 0; n <= MAP_PLAYERS; n++) {
        int s = n == MAP_PLAYERS ? m.local : MAP_PLAYERS - 1 - n;
        if ((s == m.local) == (n == MAP_PLAYERS) && world_spot(s, &p)) head(s, p.x, p.y);
    }
    Point at[MAP_PLAYERS];
    for (int s = 0; s < MAP_PLAYERS; s++) { // names go up line by line until they are free
        at[s] = (Point){-999, 0};
        if (!is_person(s) || !world_spot(s, &p)) continue;
        for (int up = 1; up >= -1; up -= 2) { // or down, if there is no room at the top
            at[s] = (Point){p.x, up > 0 ? p.y - 28 : p.y + 8};
            for (int o = 0; o < s; o++) {
                int dx = at[o].x - at[s].x, dy = at[o].y - at[s].y, room = (m.tag_w[o] + m.tag_w[s]) / 2 + 2;
                if (dx < room && dx > -room && dy < 11 && dy > -11) at[s].y = at[o].y - 11 * up, o = -1;
            }
            if (at[s].y > WIN_Y) break;
        }
        draw_tag(s, p.x, at[s].y);
    }
}

static void draw_list(void) {
    for (int s = 0; s < MAP_PLAYERS; s++) {
        int x = s % 2 * (LIST_W / 2), y = BTN_Y + s / 2 * 16;
        uint8_t area = known.kirby[s].area;
        bool sign = area >= 1 && area <= 9;
        cell_part(cell_head(s), 6, 8, 22, 16, x, y, 0);
        if (is_person(s) && m.tag_w[s]) {
            int w = m.tag_w[s] < 68 ? m.tag_w[s] : 68;
            cell_part(cell_tag(s), 0, 0, w, 11, x + 19, y + 3, 0);
            if (sign && !(m.shown.kind == VIEW_AREA && m.shown.area == area)) cell(cell_badge(area), x + 10, y + 8);
        } else if (sign) {
            cell(cell_label(area + 1), x + 20, y + 4);
        }
    }
}

static void draw_note(void) {
    int c = room_cell(m.chosen);
    if (c < 0) return;
    Box b = cell_room(c);
    cell(b, 2 + (32 - b.w) / 2, BTN_Y + (32 - b.h) / 2);
    for (int i = 0; i < 2; i++)
        if (!(m.note_new >> i & 1)) cell_part(cell_note(i), 0, 0, m.note_w[i], 11, 38, BTN_Y + 4 + i * 13, 0);
}

static void draw_opening(void) {
    int x = MID_X - (m.note_w[0] + 3 + m.note_w[1]) / 2;
    plain(0, WIN_Y + WIN_H, 320, BAR_H, 0x70FFFFFF);
    if (m.note_new) return;
    cell_part(cell_note(0), 0, 0, m.note_w[0], 11, x, BTN_Y + 11, 0);
    cell_part(cell_note(1), 0, 0, m.note_w[1], 11, x + m.note_w[0] + 3, BTN_Y + 11, 0);
}

static void draw_button(int what, int b, int x) {
    int down = m.press_time && m.pressed == what;
    cell(cell_button(b), x, BTN_Y + down);
    if (b == BTN_FIND) head(m.local, x + BTN_W / 2, BTN_Y + 19 + down);
}

static void draw_all(void) {
    bool level = m.shown.kind != VIEW_IDLE;
    quads = 0;
    if (m.fade < FADE) {
        back_band(WIN_Y, 0, WIN_H, 0);
        if (m.shown.kind == VIEW_AREA) draw_area();
        if (m.shown.kind == VIEW_WORLD) draw_world();
        back_band(0, 0, BAR_H, MAP_FLIP_Y);
        back_band(WIN_Y + WIN_H, WIN_H - BAR_H, BAR_H, MAP_FLIP_Y);
        if (level) {
            plain(0, 0, 320, BAR_H, 0x70FFFFFF);
            plain(0, WIN_Y + WIN_H, 320, BAR_H, 0x70FFFFFF);
            Box title = cell_title(m.shown.kind == VIEW_WORLD);
            cell(title, MID_X - title.w / 2, 8);
            if (m.shown.kind == VIEW_AREA && areas_known() > 1) {
                cell(cell_side(false), 4 - (m.press_time && m.pressed == HIT_LEFT), 8);
                cell(cell_side(true), 284 + (m.press_time && m.pressed == HIT_RIGHT), 8);
            }
            if (m.chosen >= 0) draw_note();
            else draw_list();
            draw_button(HIT_WORLD, m.shown.kind == VIEW_WORLD ? BTN_AREA : BTN_WORLD, LIST_W);
            if (m.shown.kind == VIEW_AREA) draw_button(HIT_ZOOM, BTN_ZOOM, LIST_W + BTN_W);
            draw_button(HIT_FIND, BTN_FIND, LIST_W + 2 * BTN_W);
        } else {
            if (m.opening) draw_opening();
            static const int8_t hop[8] = {0, 2, 3, 3, 2, 0, 0, 0};
            for (int s = 0; s < MAP_PLAYERS; s++)
                head(s, 112 + s * 32, 160 - hop[((m.clock >> 2) + 24 - (unsigned)s * 2) & 7] * ((m.clock >> 5) % 4 == 0));
        }
    }
    if (m.fade) plain(0, 0, 320, 240, (uint32_t)(m.fade * 255 / FADE) << 24 | 0xFFFFFF);
}

// --- Every frame --------------------------------------------------------------------------------

static void read_labels(uint8_t area) {
    unsigned first = rd16(LABEL_FIRST + 2u * area), n = rd8(LABEL_COUNT + area);
    m.labels = 0;
    for (unsigned i = first; i < first + n && m.labels < 20; i++) {
        uint32_t p = LABEL_LIST + 12 * i;
        uint8_t what = rd8(p + 3);
        if (what < 11) m.label[m.labels++] = (Label){(int16_t)rd32(p + 4), (int16_t)rd32(p + 8), what};
    }
}

static bool players_step(const MapPlayers *pl) {
    static const char none[1] = "";
    bool change = pl->people != m.people || pl->local % MAP_PLAYERS != m.local;
    m.people = pl->people;
    if (pl->local % MAP_PLAYERS != m.local) {
        if (m.follow == m.local) m.follow = pl->local % MAP_PLAYERS;
        m.local = pl->local % MAP_PLAYERS;
    }
    for (int s = 0; s < MAP_PLAYERS; s++) {
        const char *tag = pl->tag[s] && is_person(s) ? pl->tag[s] : none;
        if (!strncmp(tag, m.tag[s], MAP_TAG_MAX)) continue;
        strncpy(m.tag[s], tag, MAP_TAG_MAX);
        m.tag_new |= (uint8_t)(1 << s);
    }
    // One piece of lettering or one head per frame.
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (!(m.tag_new >> s & 1)) continue;
        m.tag_new &= (uint8_t)~(1 << s);
        m.tag_w[s] = (uint8_t)tex_text(cell_tag(s), m.tag[s], player_colour[s]);
        return true;
    }
    for (int i = 0; i < 2; i++) {
        if (!(m.note_new >> i & 1)) continue;
        m.note_new &= (uint8_t)~(1 << i);
        m.note_w[i] = (uint8_t)tex_text(cell_note(i), m.note[i], NULL);
        return true;
    }
    return tex_heads(known.kirby) || change;
}

static bool view_step(void) {
    bool leave = !same_view(m.shown, m.wanted);
    if (leave && m.prepared && m.fade < FADE) {
        m.fade++;
        return true;
    }
    if (leave) {
        m.shown = m.wanted;
        m.prepared = false;
        m.fade = FADE;
        read_labels(m.shown.area);
        find_limits();
        camera_jump();
        tex_view(m.shown);
        return true;
    }
    if (!m.prepared) {
        m.prepared = tex_step();
        return false;
    }
    if (m.fade) {
        m.fade--;
        return true;
    }
    return !tex_step(); // a map found just now is drawn in without a fade
}

// Before the first area the game has no map. Says so instead of looking broken.
static bool opening_step(void) {
    bool now = known.playing && known.kirby[m.local].area == 0 && !mapped(0) && m.shown.kind == VIEW_IDLE;
    if (now == m.opening) return false;
    m.opening = now;
    if (now) {
        strcpy(m.note[0], "THE MAP OPENS IN");
        strcpy(m.note[1], "RAINBOW ROUTE");
        m.note_new = 3;
    }
    return true;
}

static void notice_new_area(void) {
    const KirbyView *k = &known.kirby[m.local];
    if (k->area == NO_AREA || in_bonus_game(k) || k->area == m.my_area) return;
    m.my_area = k->area;
    m.moved_on = m.alone && m.wanted.kind == VIEW_AREA && !same_view(m.wanted, view_of(m.local));
}

bool map_update(const MapInput *in, const MapPlayers *players) {
    if (!m.ready) return false;
    int32_t x = (m.cam_x + 128) >> 8, y = (m.cam_y + 128) >> 8;
    bool was_down = t.down, far = m.far;
    int chosen = m.chosen, pressed = m.press_time, room = known.kirby[m.local].index;
    m.clock++;
    bool change = players_step(players);
    change |= state_update(m.local);
    if (known.kirby[m.local].index != room) find_limits();
    if (known.version != m.version) {
        m.version = known.version;
        change = true;
        find_limits();
        tex_world_changed();
        tex_area_changed();
        if (m.chosen >= 0) choose(m.chosen);
    }
    notice_new_area();
    touch_step(in);
    if (m.moved_on && m.alone > MOVED_ON) m.alone = MOVED_ON;
    if (m.press_time) m.press_time--;
    if (!known.playing) {
        m.alone = 0, m.chosen = -1, m.follow = m.local;
        m.wanted = (View){VIEW_IDLE, 1};
    } else if (!m.alone || (!t.down && !--m.alone)) {
        if (m.chosen >= 0) choose(-1);
        m.follow = m.local;
        m.wanted = view_of(m.local);
        m.moved_on = false;
    }
    change |= view_step();
    change |= opening_step();
    if (m.prepared) camera_step();
    change |= tex_animate();
    // The hopping frame, arrows and idle Kirbys move in steps of 8 or 4 frames.
    change |= m.clock % (m.shown.kind == VIEW_IDLE ? 4 : 8) == 0;
    change |= was_down != t.down || chosen != m.chosen || (pressed != m.press_time && (pressed == 1 || m.press_time == 7)) || far != m.far;
    change |= x != (m.cam_x + 128) >> 8 || y != (m.cam_y + 128) >> 8;
    if (change) draw_all();
    return change;
}

MapDrawList map_draw_list(void) {
    MapDrawList l = {.quads = quad, .count = quads};
    if (m.ready) tex_dirty(&l);
    return l;
}

void map_reset(void) {
    bool ready = m.ready;
    memset(&m, 0, sizeof m);
    memset(&t, 0, sizeof t);
    state_reset();
    m.ready = ready;
    m.fade = FADE;
    m.chosen = -1;
    m.shown = m.wanted = (View){VIEW_IDLE, 1};
    m.version = known.version;
    m.my_area = NO_AREA;
    quads = 0;
    if (!ready) return;
    find_limits();
    tex_view(m.shown);
}

bool map_init(const MapMemory *mem, uint16_t *back, uint16_t *atlas) {
    rom_use(mem);
    m.ready = state_init() && tex_init(back, atlas);
    map_reset();
    return m.ready;
}

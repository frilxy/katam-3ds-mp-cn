// The map screen: which view is shown, touch, the camera, and the list of things to draw.
#include "map.h"
#include "../nametag.h"
#include "map_int.h"
#include <string.h>

enum {
    WIN_Y = 24, // below the title
    WIN_H = 176, // the map, exactly as high as the game's picture behind it
    BAR_H = 40, // list and buttons
    BACK_X = 32, // the picture is 256 wide. It goes on mirrored at the sides and below the bars
    MID_X = 160,
    MID_Y = WIN_Y + WIN_H / 2,
    FADE = 8, // frames
    LIST_W = 167, // two columns and two rows of Kirbys
    LIST_ROW = BAR_H / 2,
    BTN_W = 41, // the door, WORLD and ZOOM; the rest is for the own Kirby, who needs less
    WORLD_X = LIST_W + BTN_W,
    ALONE_X = 320 - BTN_W, // the door where there are no other buttons
    BTN_Y = WIN_Y + WIN_H,
    HAT_H = 16, // a head with the highest hat above its origin, 16 wide
    TAG_H = 11,
    TAG_H_CN = 14,
    BADGE_GAP = 2, // from a name in the list to the number of an area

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
    int chosen; // room, or -1
    Label label[20];
    int labels;
    uint8_t local, people;
    char tag[MAP_PLAYERS][MAP_TAG_MAX + 1];
    uint8_t tag_w[MAP_PLAYERS], tag_h[MAP_PLAYERS], paint[MAP_PLAYERS], tag_new; // bits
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
    bool away; // the finger has left the button it began on
} t;
static bool leave_tapped;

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

static bool is_person(int slot) { return m.people >> slot & 1; }
static bool together(void) { // several players, also when only one of them is left: nothing on the map moves then
    int n = 0;
    for (int s = 0; s < MAP_PLAYERS; s++) n += m.tag[s][0] != 0;
    return n > 1;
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
    const char *kind = r->type == ROOM_STAR ? "星星房间" : r->type == ROOM_BIG ? "大房间" : "房间";
    int cell = room_cell(room);
    if (mapped(r->area)) {
        if (r->id == area_boss_room(r->area)) kind = "首领房间";
        for (int i = 0; i < m.labels; i++) { // a sign belongs to the room it touches
            int dx = m.label[i].x - r->col * 8 - 16, dy = m.label[i].y - r->row * 8 - 32;
            if (m.label[i].what == 1 && dx > -12 && dx < 12 && dy > -12 && dy < 12) kind = "终点";
        }
    }
    strcpy(m.note[0], cell == CELL_CHEST ? "地图宝箱" : kind);
    strcpy(m.note[1], known.seen[room] == DONE ? "已全部找到" : known.seen[room] == SEEN ? room_switch(room) ? "还有开关未按" : "还有宝箱未开" : "尚未到访");
}

// --- Touch ---------------------------------------------------------------------------------

// The list: two columns with an even gap between them and before the buttons. A Kirby without a name stands beside its area.
// A name has the head before it and the number of the area behind it. If long names leave no room for that, the numbers
// go for all four, and with two very wide names side by side the heads too: the colour of the name has to do then.
typedef struct {
    int second;   // x of the right column
    int text;     // from the start of a column to a name
    bool heads, badges;
} List;
static List list_layout(void) {
    List l = {0};
    for (int step = 0; step < 3; step++) {
        int w[2] = {0, 0};
        l.badges = step < 1, l.heads = step < 2, l.text = l.heads ? 19 : 3;
        for (int s = 0; s < MAP_PLAYERS; s++) {
            int need = m.tag_w[s] ? l.text + m.tag_w[s] + (l.badges ? BADGE_GAP + 11 : 0) : 62;
            if (need > w[s % 2]) w[s % 2] = need;
        }
        l.second = w[0] + (LIST_W - w[0] - w[1]) / 2;
        if (l.second >= w[0]) break; // a head has 2 free pixels before it
    }
    return l;
}

enum { HIT_NONE, HIT_MAP, HIT_LEFT, HIT_RIGHT, HIT_LIST, HIT_WORLD = HIT_LIST + MAP_PLAYERS, HIT_ZOOM, HIT_FIND, HIT_LEAVE };

int map_door_x(void) { return m.shown.kind == VIEW_IDLE ? ALONE_X : LIST_W; }

static int hit(Point p) {
    if (p.x >= map_door_x() && p.x < map_door_x() + BTN_W && p.x < 320 && p.y >= BTN_Y && p.y < 240) return HIT_LEAVE; // in every view
    if (m.shown.kind == VIEW_IDLE || p.x < 0 || p.x >= 320 || p.y < 0 || p.y >= 240) return HIT_NONE;
    if (p.y >= WIN_Y && p.y < WIN_Y + WIN_H) return HIT_MAP;
    if (p.y < WIN_Y) {
        if (m.shown.kind != VIEW_AREA || areas_known() < 2) return HIT_NONE;
        return p.x < 48 ? HIT_LEFT : p.x >= 272 ? HIT_RIGHT : HIT_NONE;
    }
    if (p.x < LIST_W) return HIT_LIST + (p.y >= BTN_Y + LIST_ROW) * 2 + (p.x >= list_layout().second);
    int b = p.x >= WORLD_X + 2 * BTN_W ? HIT_FIND : HIT_WORLD + (p.x - WORLD_X) / BTN_W;
    return b == HIT_ZOOM && m.shown.kind != VIEW_AREA ? HIT_WORLD : b; // the button is wider there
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
            t.target = hit(p);
            if (m.fade && t.target != HIT_LEAVE) t.target = HIT_NONE;
            m.run_x = m.run_y = 0;
            if (t.target > HIT_MAP && t.target != HIT_LEAVE) press(t.target);
            return;
        }
        t.held++;
        if (t.target == HIT_LEAVE && hit(p) != HIT_LEAVE) t.away = true;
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
    if (t.target == HIT_LEAVE && !t.away) leave_tapped = true; // the only one that waits for the finger to lift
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

// A closed chest in a room that was visited and still has one.
static void draw_treasure(int i, int c, Box room) {
    if (c >= CELL_STAR || known.seen[i] != SEEN || room_switch(i)) return;
    Box chest = cell_treasure(room.w >= 32 ? 0 : room.w >= 16 ? 1 : 2);
    cell(chest, room.x + (room.w - chest.w) / 2, room.y + (room.h - chest.h) / 2);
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
        cell(cell_shrunk(c), p.x, p.y);
    } else if (c >= CELL_BIG) {
        cell(cell_room(c - CELL_BIG), p.x, p.y); // looks like a normal room at the large scale
    } else {
        cell(cell_small(c), p.x, p.y);
    }
    draw_treasure(i, c, (Box){p.x, p.y, b.w, b.h});
}

static bool overlap(Box a, Box b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }

static Box label_box(int i) { // in map pixels. At the small scale only the number of an area fits
    int w = m.label[i].what < 2 ? 32 : m.far ? 11 : 40;
    return (Box){scale(m.label[i].x) - w / 2, scale(m.label[i].y) - 4, w, 8};
}

static struct {
    bool on, moved;
    Box b; // on the screen
} placed[20];

static void draw_label(int i) {
    Box b = placed[i].b, c = cell_label(m.label[i].what);
    if (!placed[i].on) return;
    if (m.far && m.label[i].what >= 2) cell(cell_badge(m.label[i].what - 1), b.x, b.y);
    else cell_part(c, (c.w - b.w) / 2, 0, b.w, b.h, b.x, b.y, 0);
}

// The room with the sign that lies on its lower edge.
static Box framed(int room) {
    Box b = room_box(&rooms[room]);
    for (int i = 0; i < m.labels && mapped(m.shown.area); i++) {
        Box l = label_box(i);
        if (m.label[i].what > 1 || !placed[i].on || placed[i].moved || !overlap(b, l)) continue;
        int right = b.x + b.w > l.x + l.w ? b.x + b.w : l.x + l.w, x = b.x < l.x ? b.x : l.x;
        b = (Box){x, b.y, right - x, l.y + l.h - b.y};
    }
    return b;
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

// What is on the screen already and must stay free: heads, arrows, names, then the signs.
static Box busy[40];
static int busy_count, busy_signs; // signs come last and may be left out
static void keep_free(Box b) {
    if (busy_count < 40) busy[busy_count++] = b;
}

static const Box *in_the_way(Box b, int count) {
    for (int i = 0; i < count; i++)
        if (overlap(b, busy[i])) return &busy[i];
    return NULL;
}

static const Box arrow_size[2] = {{-7, -4, 14, 8}, {-5, -5, 11, 11}}; // around the middle: up or down, slanting
static Box arrow_box(int d, Point mid) {
    Box b = arrow_size[d % 2];
    if (d % 4 == 2) b = (Box){-4, -7, 8, 14};
    return (Box){mid.x + b.x, mid.y + b.y, b.w, b.h};
}

static void draw_arrow(int d, bool fresh, Point mid) { cell(cell_exit(d, fresh), mid.x - 8, mid.y - 8); }

// Arrows give way to a head: first along the wall of the room, then away from it.
static void draw_exits(int room, unsigned ways) {
    Box b = room_box(&rooms[room]);
    Point mid = to_screen(b.x + b.w / 2, b.y + b.h / 2);
    int beat = (int)(m.clock >> 3 & 3);
    for (int d = 0; d < 8; d++) {
        bool fresh = ways >> (d + 8) & 1;
        if (!fresh && !(ways >> d & 1)) continue;
        Point at, best = {0, 0};
        int off = b.w / 2 + (d % 2 ? 6 : 8);
        int along = d % 2 ? 0 : b.w + 4; // tries along the wall
        for (int k = 0; k < along + 30; k++) {
            int side = k > along ? 0 : (k + 1) / 2 * (k % 2 ? 1 : -1), out = off + (k > along ? k - along : 0);
            at = (Point){mid.x + way[d].x * out + (d % 4 ? 0 : side), mid.y + way[d].y * out + (d % 4 == 2 ? side : 0)};
            Box all = arrow_box(d, at); // with the way it moves
            if (way[d].x < 0) all.x -= 2;
            if (way[d].y < 0) all.y -= 2;
            all.w += way[d].x ? 2 : 0, all.h += way[d].y ? 2 : 0;
            if (!k) best = at;
            if (in_the_way(all, busy_count)) continue;
            best = at;
            keep_free(all);
            break;
        }
        int step = fresh ? (beat == 3 ? 1 : beat) : 0;
        draw_arrow(d, fresh, (Point){best.x + way[d].x * step, best.y + way[d].y * step});
    }
}

// The game's four places in a room. Online, players in one room stand a whole head apart instead.
static bool shares_room(int slot) {
    if (!together()) return false;
    for (int o = 0; o < MAP_PLAYERS; o++)
        if (o != slot && known.kirby[o].index == known.kirby[slot].index) return true;
    return false;
}

static Point head_spot(int slot) {
    const Room *r = &rooms[known.kirby[slot].index];
    if (shares_room(slot)) {
        Box b = room_box(r);
        Point p = to_screen(b.x + b.w / 2, b.y + b.h / 2);
        return (Point){p.x + (slot % 2 ? 8 : -8), p.y + (slot / 2 ? HAT_H + 1 : 0)};
    }
    uint32_t at = (r->type == ROOM_NORMAL ? HEADS_NORMAL : HEADS_BIG) + 2u * (unsigned)slot;
    return to_screen(scale(r->col * 8 + rd8(at)), scale(r->row * 8 + rd8(at + 1)));
}

static Box head_box(int slot, Point p) { // its visible pixels
    Box b = tex_head_box(slot);
    return (Box){p.x - HEAD_X + b.x, p.y - HEAD_Y + b.y, b.w, b.h};
}

// A sign that would be cut off waits whole at the edge of the window until its own place is in sight. If a room, a head or
// another sign is there, it is left out.
static void place_signs(void) {
    int first = area_first[m.shown.area], end = first + area_count[m.shown.area], n = mapped(m.shown.area) ? m.labels : 0;
    for (int i = 0; i < n; i++) {
        Box l = label_box(i);
        Point p = to_screen(l.x, l.y);
        placed[i].b = (Box){p.x, p.y, l.w, l.h};
        placed[i].on = p.x >= 0 && p.x + l.w <= 320 && p.y >= WIN_Y && p.y + l.h <= WIN_Y + WIN_H;
        placed[i].moved = false;
    }
    for (int i = 0; i < n; i++) {
        Box l = label_box(i), b = placed[i].b;
        if (placed[i].on || !overlap(b, (Box){0, WIN_Y, 320, WIN_H})) continue;
        b.x = b.x < 0 ? 0 : b.x + b.w > 320 ? 320 - b.w : b.x;
        b.y = b.y < WIN_Y ? WIN_Y : b.y + b.h > WIN_Y + WIN_H ? WIN_Y + WIN_H - b.h : b.y;
        bool free = !in_the_way(b, busy_count);
        for (int k = 0; k < n && free; k++) free = !placed[k].on || !overlap(b, placed[k].b);
        for (int k = first; k < end && free; k++) {
            Box r = room_box(&rooms[k]);
            Point p = to_screen(r.x, r.y);
            if (room_cell(k) < 0) continue;
            if (m.label[i].what < 2 && overlap(r, l)) free = b.x == placed[i].b.x || (p.x >= 0 && p.x + r.w <= 320); // its own room
            else free = !overlap(b, (Box){p.x, p.y, r.w, r.h});
        }
        if (free) placed[i].on = placed[i].moved = true, placed[i].b = b;
    }
}

// Moves a name up (or down) until nothing is in its way.
static bool find_place(Box *b, int by, int count, int far) {
    int from = b->y;
    for (int n = 0; n < 60; n++) {
        const Box *o = in_the_way(*b, count);
        if (!o) return b->y > WIN_Y && b->y + b->h < WIN_Y + WIN_H && b->y - from < far && from - b->y < far;
        b->y = by < 0 ? o->y - b->h : o->y + o->h;
    }
    return false;
}

#define TAG_AIR 2 // pixels kept free left and right of a name
static void draw_tag(int slot, int mid, int above, int below, bool low) { // rows just above and below of what it names; low: the lower of two rows of heads
    int w = m.tag_w[slot], x = mid - w / 2;
    if (!w) return;
    const int h = m.tag_h[slot];
    x = x < 2 ? 2 : x > 318 - w ? 318 - w : x;
    Box b = {x, 0, w, h};
    b.y = below;
    for (int k = low && find_place(&b, 1, busy_count, 2 * h) ? 4 : 0; k < 4; k++) { // low: right below, or else as everybody
        b.y = k % 2 ? below : above - h;
        if (find_place(&b, k % 2 ? 1 : -1, k < 2 ? busy_count : busy_signs, k < 2 ? 48 : WIN_H)) break;
    }
    if (b.y <= WIN_Y) b.y = WIN_Y + 1;
    if (b.y + b.h > WIN_Y + WIN_H) b.y = WIN_Y + WIN_H - b.h;
    cell_part(cell_tag(slot), 0, 0, w, h, b.x, b.y, 0);
    if (busy_count < 40) { // before the signs
        busy[busy_count++] = busy[busy_signs];
        busy[busy_signs++] = (Box){b.x - TAG_AIR, b.y, b.w + 2 * TAG_AIR, b.h}; // two names side by side never read as one word
    }
}

typedef struct {
    bool on, arrow;
    int dir;
    Point at;
} Shown;

// Where a head goes. That of a player outside of the window waits at its edge, with an arrow.
static Shown show_head(int slot, const Shown *others) { // others: also the slot's own earlier place, which does not count
    const KirbyView *k = &known.kirby[slot];
    Shown s = {0};
    if (k->index < 0 || k->area != m.shown.area) return s;
    Point p = head_spot(slot), e = p;
    bool group = shares_room(slot); // these move together
    int right = group && slot % 2 ? 16 : 0, left = group && !(slot % 2) ? 16 : 0;
    int low = group && slot / 2 ? HAT_H + 1 : 0, high = group && slot < 2 ? HAT_H + 1 : 0;
    for (int arrow = 0; arrow < 2; arrow++) {
        int x = arrow ? 20 : 9, up = arrow ? HAT_H + 11 : HAT_H + 1, down = arrow ? 11 : 1;
        int x0 = x + right, x1 = 319 - x - left, y0 = WIN_Y + up + low, y1 = WIN_Y + WIN_H - down - high;
        e.x = p.x < x0 ? x0 : p.x > x1 ? x1 : p.x;
        e.y = p.y < y0 ? y0 : p.y > y1 ? y1 : p.y;
        int dx = p.x - e.x, dy = p.y - e.y;
        if (!arrow && dx <= 12 && dx >= -12 && dy <= 12 && dy >= -12) break; // a little cut off: just moved in
        s.arrow = arrow;
        s.dir = direction(dx, dy);
    }
    s.on = is_person(slot) || !s.arrow;
    if (!s.on) s.arrow = false;
    int across = e.x > MID_X ? -20 : 20, along = e.y > MID_Y ? -26 : 26; // towards the middle, always the same way
    for (int o = 0; s.arrow && o < MAP_PLAYERS; o++) { // side by side, not on each other
        int dx = e.x - others[o].at.x, dy = e.y - others[o].at.y;
        if (o == slot || !others[o].on || dx > 19 || dx < -19 || dy > 25 || dy < -25) continue;
        if (s.dir % 4 == 2) e.y = others[o].at.y + along;
        else e.x = others[o].at.x + across;
        o = -1; // each round moves it on, so this ends
    }
    s.at = e;
    return s;
}

static void draw_head_arrow(const Shown *s) {
    Point d = way[s->dir], mid = {s->at.x + d.x * 14, s->at.y - 8 + (d.y < 0 ? -14 : d.y > 0 ? 14 : 0)};
    if (!s->dir) mid.y = s->at.y - HAT_H - 6;
    draw_arrow(s->dir, false, mid);
}

static void draw_area(void) {
    const KirbyView *me = &known.kirby[m.local];
    bool here = me->index >= 0 && me->area == m.shown.area;
    int first = area_first[m.shown.area], end = first + area_count[m.shown.area];
    Shown show[MAP_PLAYERS] = {{0}};
    for (int s = 0; s < MAP_PLAYERS; s++) show[s] = show_head(s, show);
    for (int s = 0; s < MAP_PLAYERS; s++) // again: a head at the edge gives way to every head, also to those of higher slots in their rooms
        if (show[s].arrow) show[s] = show_head(s, show);
    busy_count = 0;
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (!show[s].on) continue;
        keep_free(head_box(s, show[s].at));
        if (show[s].arrow) keep_free((Box){show[s].at.x - 18, show[s].at.y - HAT_H - 10, 36, HAT_H + 20});
    }
    busy_signs = busy_count;
    draw_paths();
    for (int i = first; i < end; i++) draw_room(i);
    place_signs();
    for (int i = 0; i < m.labels && mapped(m.shown.area); i++) {
        draw_label(i);
        if (placed[i].on) keep_free(placed[i].b);
    }
    if (here) {
        int signs = busy_count - busy_signs;
        if (!m.far) draw_exits(me->index, exit_ways(me->index)); // no room for arrows at the small scale
        for (; busy_count - busy_signs > signs; busy_signs++) { // the new arrows go before the signs
            Box last = busy[busy_signs + signs];
            for (int k = busy_signs + signs; k > busy_signs; k--) busy[k] = busy[k - 1];
            busy[busy_signs] = last;
        }
        draw_frame(framed(me->index), false, 3 + (int)(m.clock >> 4 & 1));
    }
    if (m.chosen >= 0) draw_frame(framed(m.chosen), true, 3);

    for (int n = 0; n <= MAP_PLAYERS; n++) { // slot 0 above slot 3, and the own Kirby above all
        int s = n == MAP_PLAYERS ? m.local : MAP_PLAYERS - 1 - n;
        if ((s == m.local) != (n == MAP_PLAYERS) || !show[s].on) continue;
        head(s, show[s].at.x, show[s].at.y);
        if (show[s].arrow) draw_head_arrow(&show[s]);
    }
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (!show[s].on || show[s].arrow) continue;
        Box b = framed(known.kirby[s].index);
        Point p = to_screen(b.x + b.w / 2, b.y);
        draw_tag(s, p.x, p.y - 4, p.y + b.h + 4, s / 2 && shares_room(s)); // the lower row of heads: the name below the room
    }
}

// Online, players in the same area stand a whole head apart, around the middle of their places.
static bool world_head(int slot, Point *p) {
    if (!world_spot(slot, p)) return false;
    if (!together()) return true;
    int n = 0, x = 0, y = 0;
    for (int o = 0; o < MAP_PLAYERS; o++) {
        Point q;
        if (known.kirby[o].area == known.kirby[slot].area && world_spot(o, &q)) n++, x += q.x, y += q.y;
    }
    if (n > 1) *p = (Point){x / n + (slot % 2 ? 8 : -8), y / n + (slot / 2 ? HAT_H / 2 + 1 : -HAT_H / 2)};
    return true;
}

static bool world_group(int slot) { // as in world_head(): several heads around one place
    int n = 0;
    Point q;
    for (int o = 0; o < MAP_PLAYERS && together(); o++) n += known.kirby[o].area == known.kirby[slot].area && world_spot(o, &q);
    return n > 1;
}

static void draw_world(void) {
    Point p;
    for (int n = 0; n <= MAP_PLAYERS; n++) {
        int s = n == MAP_PLAYERS ? m.local : MAP_PLAYERS - 1 - n;
        if ((s == m.local) == (n == MAP_PLAYERS) && world_head(s, &p)) head(s, p.x, p.y);
    }
    busy_count = 0;
    for (int s = 0; s < MAP_PLAYERS; s++)
        if (world_head(s, &p)) keep_free(head_box(s, p));
    busy_signs = busy_count;
    for (int s = 0; s < MAP_PLAYERS; s++)
        if (world_head(s, &p)) draw_tag(s, p.x, p.y - HAT_H, p.y + 1, s / 2 && world_group(s));
}

// Every head stands on the same line of its row, whatever it wears; text is level with the body.
static void draw_list(void) {
    const List l = list_layout();
    for (int s = 0; s < MAP_PLAYERS; s++) {
        int x = s % 2 ? l.second : 0, y = BTN_Y + s / 2 * LIST_ROW;
        uint8_t area = known.kirby[s].area;
        bool sign = area >= 1 && area <= 9, named = m.tag_w[s];
        bool badge = named && sign && !(m.shown.kind == VIEW_AREA && m.shown.area == area);
        if (!named || l.heads) head(s, x + 10, y + LIST_ROW - 2);
        if (named) {
            const int h = m.tag_h[s];
            cell_part(cell_tag(s), 0, 0, m.tag_w[s], h, x + l.text, y + 8 - (h - TAG_H), 0);
            if (badge && l.badges) cell(cell_badge(area), x + l.text + m.tag_w[s] + BADGE_GAP, y + 8);
        } else if (sign) {
            cell(cell_area_tag(area), x + 22, y + 2);
        }
    }
}

static void draw_note(void) {
    int c = room_cell(m.chosen);
    if (c < 0) return;
    Box b = cell_room(c);
    const Box at = {4 + (32 - b.w) / 2, BTN_Y + (BAR_H - b.h) / 2, b.w, b.h};
    cell(b, at.x, at.y);
    draw_treasure(m.chosen, c, at);
    for (int i = 0; i < 2; i++)
        if (!(m.note_new >> i & 1)) cell_part(cell_note(i), 0, 0, m.note_w[i], 14, 42, BTN_Y + 5 + i * 16, 0);
}

// Where there is no map, before the first area and without a game: the four Kirbys in the picture, side by side with their
// names. No bars, because there is nothing for them to hold. The picture stands on the lower edge, and its first rows,
// all sky, go on up to the upper one.
static void draw_idle(void) {
    enum { SKY = 8, GROUND = 184 };
    static const int8_t hop[8] = {0, 2, 3, 3, 2, 0, 0, 0};
    int w[MAP_PLAYERS], gap = 320 - 2 * 4;
    for (int y = 0; y < 240 - WIN_H; y += SKY) back_band(y, 0, SKY, 0);
    back_band(240 - WIN_H, 0, WIN_H, 0);
    for (int s = 0; s < MAP_PLAYERS; s++) w[s] = m.tag_w[s] > 16 ? m.tag_w[s] : 16, gap -= w[s];
    gap = gap / 3 > 16 ? 16 : gap / 3;
    int x = (320 - w[0] - w[1] - w[2] - w[3] - 3 * gap) / 2;
    for (int s = 0; s < MAP_PLAYERS; x += w[s++] + gap) {
        const int mid = x + w[s] / 2;
        head(s, mid, GROUND - hop[((m.clock >> 2) + 24 - (unsigned)s * 2) & 7] * ((m.clock >> 5) % 4 == 0));
        if (m.tag_w[s]) {
            const int h = m.tag_h[s];
            cell_part(cell_tag(s), 0, 0, m.tag_w[s], h, mid - m.tag_w[s] / 2, GROUND - HAT_H - h - 4, 0);
        }
    }
}

static void draw_button(int what, int b, int x) {
    int down = what == HIT_LEAVE ? t.down && t.target == HIT_LEAVE && !t.away : m.press_time && m.pressed == what, y = BTN_Y + 4 + down;
    Box c = cell_button(b), h = tex_head_box(m.local);
    cell(c, x, y);
    if (b == BTN_FIND) cell_part(cell_head(m.local), h.x, h.y, h.w, h.h, x + (c.w - h.w) / 2, y + (c.h - h.h) / 2, 0);
}

static void draw_all(void) {
    quads = 0;
    if (m.fade < FADE && m.shown.kind == VIEW_IDLE) {
        draw_idle();
    } else if (m.fade < FADE) {
        back_band(WIN_Y, 0, WIN_H, 0);
        if (m.shown.kind == VIEW_AREA) draw_area();
        if (m.shown.kind == VIEW_WORLD) draw_world();
        back_band(0, 0, WIN_Y, MAP_FLIP_Y);
        back_band(WIN_Y + WIN_H, WIN_H - BAR_H, BAR_H, MAP_FLIP_Y);
        plain(0, 0, 320, WIN_Y, 0x70FFFFFF);
        plain(0, WIN_Y + WIN_H, 320, BAR_H, 0x70FFFFFF);
        Box title = cell_title(m.shown.kind == VIEW_WORLD), v = tex_title_box(m.shown.kind == VIEW_WORLD);
        cell_part(title, v.x, v.y, v.w, v.h, MID_X - v.w / 2, (WIN_Y - v.h + 1) / 2, 0);
        if (m.shown.kind == VIEW_AREA && areas_known() > 1) {
            cell(cell_side(false), 4 - (m.press_time && m.pressed == HIT_LEFT), (WIN_Y - 16) / 2);
            cell(cell_side(true), 284 + (m.press_time && m.pressed == HIT_RIGHT), (WIN_Y - 16) / 2);
        }
        if (m.chosen >= 0) draw_note();
        else draw_list();
        draw_button(HIT_WORLD, m.shown.kind == VIEW_WORLD ? BTN_AREA : BTN_WORLD, WORLD_X);
        if (m.shown.kind == VIEW_AREA) draw_button(HIT_ZOOM, BTN_ZOOM, WORLD_X + BTN_W);
        draw_button(HIT_FIND, BTN_FIND, WORLD_X + 2 * BTN_W);
    }
    if (m.fade) plain(0, 0, 320, 240, (uint32_t)(m.fade * 255 / FADE) << 24 | 0xFFFFFF);
    draw_button(HIT_LEAVE, BTN_LEAVE, map_door_x()); // always there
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
        const char *tag = pl->tag[s] ? pl->tag[s] : none;
        const uint8_t paint = pl->colour ? pl->colour[s] : 0xFF;
        if (paint == m.paint[s] && !strncmp(tag, m.tag[s], MAP_TAG_MAX)) continue;
        strncpy(m.tag[s], tag, MAP_TAG_MAX);
        m.paint[s] = paint;
        m.tag_new |= (uint8_t)(1 << s);
    }
    // One piece of lettering or one head per frame.
    for (int s = 0; s < MAP_PLAYERS; s++) {
        if (!(m.tag_new >> s & 1)) continue;
        m.tag_new &= (uint8_t)~(1 << s);
        m.tag_w[s] = (uint8_t)tex_text(cell_tag(s), m.tag[s], name_colour(s, m.paint[s]));
        bool han = false;
        for (const char *p = m.tag[s]; *p; p++)
            if ((unsigned char)*p >= 128) han = true;
        m.tag_h[s] = (uint8_t)(han ? TAG_H_CN : TAG_H);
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

static void notice_new_area(void) {
    const KirbyView *k = &known.kirby[m.local];
    if (k->area == NO_AREA || in_bonus_game(k) || k->area == m.my_area) return;
    m.my_area = k->area;
    m.moved_on = m.alone && m.wanted.kind == VIEW_AREA && !same_view(m.wanted, view_of(m.local));
}

bool map_update(const MapInput *in, const MapPlayers *players) {
    if (!m.ready) return false;
    int32_t x = (m.cam_x + 128) >> 8, y = (m.cam_y + 128) >> 8;
    bool was_down = t.down, far = m.far, away = t.away;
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
    if (m.prepared) camera_step();
    change |= tex_animate();
    // The hopping frame, arrows and idle Kirbys move in steps of 8 or 4 frames.
    change |= m.clock % (m.shown.kind == VIEW_IDLE ? 4 : 8) == 0;
    change |= was_down != t.down || chosen != m.chosen || (pressed != m.press_time && (pressed == 1 || m.press_time == 7)) || far != m.far || away != t.away;
    change |= x != (m.cam_x + 128) >> 8 || y != (m.cam_y + 128) >> 8;
    if (change) draw_all();
    return change;
}

MapDrawList map_draw_list(void) {
    MapDrawList l = {.quads = quad, .count = quads};
    if (m.ready) tex_dirty(&l);
    return l;
}

bool map_leave_tapped(void) {
    bool was = leave_tapped;
    leave_tapped = false;
    return was;
}

void map_reset(void) {
    bool ready = m.ready;
    memset(&m, 0, sizeof m);
    memset(m.paint, 0xFF, sizeof m.paint);
    memset(&t, 0, sizeof t);
    leave_tapped = false;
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

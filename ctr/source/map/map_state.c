// What the player may know, read from the running game: where everybody is, which rooms were
// visited, which maps were found.
//
// Online, the state may be a guess that is corrected a few frames later. A change is therefore
// shown only once it has lasted longer than a correction can take.
#include "map_int.h"
#include "../../../port/core/paints.h"
#include <string.h>

enum {
    KIRBYS = 0x02020EE0,
    KIRBY_SIZE = 0x1A8,
    LEVELS = 0x02023530, // gCurLevelInfo
    LEVEL_SIZE = 0x668,
    WORLD_SLOTS = 0x02028C10,
    VISITED = 0x02028CA0, // u16 per record: bit 15 = visited, the rest = chests opened
    TREASURES = 0x02038960,
    TASKS = 0x030019F0,

    ROOM_PROPS = 0x089331AC,
    ROOM_PROPS_SIZE = 0x28,
    ROOM_RECORDS = 0x08D640A4,
    ROOM_LEVELS = 0x08D6CD0C, // per room; +0x46 = area
    ROOM_OBJECTS = 0x08D63330,
    ROOM_THINGS = 0x08D637AC, // what is put into a room: enemies, chests, switches
    THING_LISTS = 287,
    ROOM_IDS = 0x400,
    MAP_FIRST = 0x083611D0,
    MAP_COUNT = 0x083611E6,
    MAP_ROOMS = 0x08361220,
    SPECIAL = 0x08D61AE4, // per area: room with the map, boss room, number of its shard
    WORLD_DOORS = 0x08359C08,
};

Room rooms[ROOMS];
uint16_t area_first[AREAS];
uint8_t area_count[AREAS];
Known known;

static uint16_t record[ROOMS]; // index into VISITED
static uint8_t chests[ROOMS];
static bool switches[ROOMS];
static int16_t by_id[ROOM_IDS];

static struct {
    KirbyView kirby[MAP_PLAYERS];
    uint8_t kirby_age[MAP_PLAYERS];
    bool playing;
    uint8_t playing_age;
    uint8_t seen[ROOMS], seen_looks[ROOMS];
    uint16_t maps, shards, doors, lines;
    uint8_t looks[4]; // of these four
    uint8_t turn; // which part is looked at next
    bool polled[AREAS + 1];
    uint32_t object; // next object of the room to search for exits, 0 = done
    int objects_left;
} next;

static uint16_t maps; // bit = the area's map was found

// The four large switches count as chests in the game: the same object with 0x63 instead of a treasure.
static bool has_switch(uint16_t id) {
    unsigned list = rd16(ROOM_PROPS + ROOM_PROPS_SIZE * id + 0x20);
    uint32_t p = list < THING_LISTS ? rd32(rd32(ROOM_THINGS + 4u * list)) : 0;
    for (int n = 0; n < 200 && rd8(p + 1); n++, p += rd8(p + 1))
        if (rd8(p + 12) == 0x81 && rd8(p + 14) == 0x63) return true;
    return false;
}

bool state_init(void) {
    memset(by_id, 0xFF, sizeof by_id);
    for (int a = 0; a < AREAS; a++) {
        area_first[a] = rd16(MAP_FIRST + 2u * (unsigned)a);
        area_count[a] = rd8(MAP_COUNT + (unsigned)a);
        if (area_first[a] + area_count[a] > ROOMS || area_count[a] > AREA_ROOMS) return false;
    }
    for (unsigned i = 0; i < ROOMS; i++) {
        uint32_t p = MAP_ROOMS + 8 * i;
        rooms[i] = (Room){rd16(p), rd8(p + 2), rd8(p + 3), rd8(p + 4), rd8(p + 5)};
        Room *r = &rooms[i];
        if (r->id >= ROOM_IDS || r->area >= AREAS || r->type > ROOM_STAR || r->col > 124 || r->row > 124) return false;
        by_id[r->id] = (int16_t)i;
        record[i] = rd16(ROOM_PROPS + ROOM_PROPS_SIZE * r->id + 0x24);
        chests[i] = rd8(rd32(ROOM_RECORDS + 4u * record[i]) + 4);
        if (chests[i] > 15) return false;
        switches[i] = chests[i] && has_switch(r->id);
    }
    state_reset();
    return true;
}

void state_reset(void) {
    uint32_t v = known.version;
    memset(&known, 0, sizeof known);
    memset(&next, 0, sizeof next);
    maps = 0;
    known.version = v + 1;
    for (int s = 0; s < MAP_PLAYERS; s++) known.kirby[s] = next.kirby[s] = (KirbyView){.area = NO_AREA, .index = -1, .color = (uint8_t)s};
}

bool room_switch(int i) { return switches[i]; }
int room_find(uint16_t id) { return id < ROOM_IDS ? by_id[id] : -1; }
bool area_map_found(uint8_t area) { return area < AREAS && maps >> area & 1; }
uint16_t area_map_room(uint8_t area) { return area < 10 ? rd16(SPECIAL + 6u * area) : 0; }
uint16_t area_boss_room(uint8_t area) { return area < 10 ? rd16(SPECIAL + 6u * area + 2) : 0; }
uint8_t area_shard(uint8_t area) { return area < 10 ? rd8(SPECIAL + 6u * area + 4) & 15 : 0; }

static uint8_t area_of(uint16_t id) {
    static const uint8_t order[11] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 10};
    uint32_t level = id < ROOM_IDS ? rd32(ROOM_LEVELS + 4u * id) : 0;
    uint8_t n = level >> 24 == 8 ? rd8(level + 0x46) : 0xFF;
    return n < 11 ? order[n] : NO_AREA;
}

static bool visited(uint16_t id) {
    return id < ROOM_IDS && rd16(VISITED + 2u * rd16(ROOM_PROPS + ROOM_PROPS_SIZE * id + 0x24)) >> 15;
}

static uint8_t room_now(int i) {
    unsigned v = rd16(VISITED + 2u * record[i]), all = (1u << chests[i]) - 1;
    return !(v >> 15) ? UNSEEN : (v & all) == all ? DONE : SEEN;
}

// Each Kirby is run by a task of its own as long as a level is being played.
static bool playing_now(uint8_t slot) {
    uint32_t t = rd32(KIRBYS + KIRBY_SIZE * slot + 0xCC), at = t - TASKS;
    return at < 0x80 * 0x14 && at % 0x14 == 0 && rd16(t + 0x10) == 0x3000 && rd16(t + 6);
}

static KirbyView kirby_now(unsigned slot) {
    uint32_t p = KIRBYS + KIRBY_SIZE * slot;
    KirbyView k = {.room = rd16(LEVELS + LEVEL_SIZE * slot + 0x5F8), .ability = rd8(p + 0x103), .color = rd8(p + 0xDF)};
    k.area = area_of(k.room);
    k.index = k.area >= 1 && k.area <= 9 ? (int16_t)room_find(k.room) : -1;
    if (k.ability > 26) k.ability = 0;
    if (k.color >= PAINT_END) k.color = (uint8_t)slot;
    k.ufo = k.ability == 14 && rd16(p + 0xD4) <= 0x37;
    return k;
}

static bool same(const KirbyView *a, const KirbyView *b) {
    return a->room == b->room && a->ability == b->ability && a->color == b->color && a->ufo == b->ufo;
}

static void exits_begin(uint16_t room) {
    known.exits = 0;
    next.object = rd32(rd32(ROOM_OBJECTS + 4u * rd16(ROOM_PROPS + ROOM_PROPS_SIZE * room + 0x1A)) + 4);
    next.objects_left = 1000;
}

static bool exits_step(uint16_t room) {
    bool found = false;
    for (int i = 0; i < 100 && next.object; i++) {
        uint32_t p = next.object, kind = rd8(p), len = rd16(p + 4);
        if (kind < 1 || kind > 3 || !len || next.objects_left-- <= 0) {
            next.object = 0;
            break;
        }
        next.object = p + len;
        if (kind != 3) continue;
        Exit e = {.to = rd16(p + 8)};
        bool known_already = e.to == room;
        for (int k = 0; k < known.exits; k++) known_already |= known.exit[k].to == e.to;
        if (known_already || known.exits == EXITS) continue;
        e.area = area_of(e.to);
        e.index = (int16_t)room_find(e.to);
        known.exit[known.exits++] = e;
        found = true;
    }
    return found;
}

// Counts how often in a row the same new value was found. Looks are 12 frames apart, so three of
// them cannot all fall into one wrong guess, and hardly into two.
static bool settled(bool changed, uint8_t *looks, bool first) {
    *looks = changed ? 1 : (uint8_t)(*looks < 3 ? *looks + 1 : 3);
    return first || *looks == 3;
}

static bool settle16(uint16_t *shown, uint16_t *last, uint8_t *looks, uint16_t now, bool first) {
    bool sure = settled(now != *last, looks, first), change = sure && now != *shown;
    if (change) *shown = now;
    *last = now;
    return change;
}

// One area, or the things that belong to no area, per frame.
static bool look_around(void) {
    static const uint8_t line_slot[DOORS] = {0, 2, 1, 6, 5, 9, 10, 13, 15, 7, 8, 11, 12, 3, 4, 14};
    unsigned a = next.turn;
    bool first = !next.polled[a], change = false;
    next.turn = (uint8_t)(a >= AREAS ? 0 : a + 1);
    next.polled[a] = true;
    if (a < AREAS) {
        uint8_t reach = area_map_found((uint8_t)a) ? AREA_MAPPED : AREA_HIDDEN;
        for (int i = area_first[a]; i < area_first[a] + area_count[a]; i++) {
            uint8_t now = room_now(i);
            if (settled(now != next.seen[i], &next.seen_looks[i], first) && now != known.seen[i]) known.seen[i] = now, change = true;
            next.seen[i] = now;
            if (known.seen[i] && !reach) reach = AREA_NO_MAP;
        }
        if (reach != known.area[a]) known.area[a] = reach, change = true;
        return change;
    }
    uint16_t doors = 0, lines = 0;
    for (unsigned d = 1; d < DOORS; d++) {
        doors |= (uint16_t)(visited(rd16(WORLD_DOORS + 2 * d)) << d);
        lines |= (uint16_t)((rd32(WORLD_SLOTS + 4u * line_slot[d]) != 0) << d);
    }
    change |= settle16(&maps, &next.maps, &next.looks[0], rd16(TREASURES + 0x1C), first);
    change |= settle16(&known.shards, &next.shards, &next.looks[1], rd16(TREASURES + 0x10), first);
    change |= settle16(&known.doors, &next.doors, &next.looks[2], doors, first);
    change |= settle16(&known.lines, &next.lines, &next.looks[3], lines, first);
    return change;
}

bool state_update(uint8_t local) {
    bool change = false, now = playing_now(local);
    if (now != next.playing) next.playing = now, next.playing_age = 0;
    if (next.playing_age < STEADY) next.playing_age++;
    if (next.playing_age == STEADY && known.playing != now) {
        if (now) state_reset(), next.playing = true, next.playing_age = STEADY;
        known.playing = now;
        change = true;
    }
    if (!now || !known.playing) return change;

    for (unsigned s = 0; s < MAP_PLAYERS; s++) {
        KirbyView k = kirby_now(s);
        if (!same(&k, &next.kirby[s])) next.kirby[s] = k, next.kirby_age[s] = 0;
        if (next.kirby_age[s] < STEADY) next.kirby_age[s]++;
        if (next.kirby_age[s] < STEADY || same(&k, &known.kirby[s])) continue;
        bool moved = k.room != known.kirby[s].room;
        known.kirby[s] = k;
        change = true;
        if (!moved) continue;
        if (s == local) exits_begin(k.room);
        if (k.index >= 0) { // the room is on the map at the same moment as the Kirby
            uint8_t r = room_now(k.index);
            if (r && r != known.seen[k.index]) known.seen[k.index] = next.seen[k.index] = r, known.version++;
            if (r && !known.area[k.area]) known.area[k.area] = AREA_NO_MAP;
        }
    }
    if (exits_step(known.kirby[local].room)) change = true;
    // The first frames of a level look at everything, so that no half-known map is shown.
    int looks = next.polled[AREAS] ? 1 : AREAS + 1;
    if (looks > 1) next.turn = AREAS;
    while (looks--)
        if (look_around()) known.version++, change = true;
    return change;
}

// See ppu_wide_ahead.h.
#include <stddef.h>
#include <string.h>

#include "ppu_wide_ahead.h"
#include "data.h"
#include "functions.h"
#include "kirby.h"
#include "object.h"
#include "palette_effects.h"
#include "treasures.h"
#include "constants/kirby.h"
#include "port/port.h"
#include "port/backend.h"

struct AheadPicture {
    u32 frame, bits;  // Sprite.unk4 and unk8
    u16 anim, cursor, order;
    u8 variant, clipped, palette; // palette: 0xFF is the object's own
};

#if __has_include("ahead_table.h")
#include "ahead_table.h"
#else
#define AHEAD_ROOMS 0
static const u16 kAheadRoom[1], kAheadFirst[1], kAheadLook[1], kAheadOther[1];
static const s16 kAheadData[1];
static const struct AheadPicture kAheadPicture[1];
#endif

#define OBJECTS 128
#define REACH 72 // no picture is further away from its object than this
#define SPRITES 5
#define JUMP 64

static struct {
    const struct ObjectTemplate *list;
    u16 room, count;
    struct {
        const struct ObjectTemplate *obj;
        const s16 *look;  // NULL: nothing to show
        const s16 *other; // the same after what Changed() looks for
    } object[OBJECTS];
} sRoom;

static int TableOf(u16 room, int *count)
{
    int lo = 0, hi = AHEAD_ROOMS;

    while (lo < hi) {
        int mid = (lo + hi) >> 1;

        if (kAheadRoom[mid] < room)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == AHEAD_ROOMS || kAheadRoom[lo] != room)
        return 0;
    *count = kAheadFirst[lo + 1] - kAheadFirst[lo];
    return kAheadFirst[lo];
}

static const s16 *LookAt(u16 at) { return at ? &kAheadData[at] : NULL; }

static bool32 InRom(const void *p) { return (u32)p >= 0x08000000 && (u32)p < 0x09000000 - 0x40 && !((u32)p & 3); }
static bool32 InMemory(u32 p)
{
    return !(p & 3) && ((p >= 0x02000000 && p < 0x02040000 - 0xB4) || (p >= 0x03000000 && p < 0x03008000 - 0xB4));
}
static bool32 IsTemplate(const struct ObjectTemplate *t) { return (u32)t >= 0x08000000 && (u32)t < 0x09000000 - 0x40 && !((u32)t & 1); }

// The numbers and pointers of the game that everything here goes by.
static bool32 Sound(void)
{
    return gLocalPlayerId < 4 && gNumKirbys <= 4 && gCurLevelInfo[gLocalPlayerId].unk65E < 4
        && (InRom(gSpriteTables) || InMemory((u32)gSpriteTables));
}

static void EnterRoom(const struct LevelInfo *level)
{
    const struct ObjectTemplate *obj = level->objlistPtr->unk0;
    int count = 0, i, first = TableOf(level->currentRoom, &count);

    memset(&sRoom, 0, sizeof sRoom);
    sRoom.list = obj;
    sRoom.room = level->currentRoom;
    if (count > OBJECTS)
        return;
    for (i = 0; IsTemplate(obj) && obj->unk1 != 0 && i < count; obj = (const void *)obj + obj->unk1, i++) {
        sRoom.object[i].obj = obj;
        sRoom.object[i].look = LookAt(kAheadLook[first + i]);
        sRoom.object[i].other = LookAt(kAheadOther[first + i]);
    }
    if (IsTemplate(obj) && obj->unk1 == 0 && i == count) // else not the list that the table was made from
        sRoom.count = i;
}

// The frame that a sprite shows, or NULL.
static const struct SpriteAttributes_Sub *FrameOf(const struct Sprite *s)
{
    const struct SpriteAttributes_Sub *f;

    if (!InRom(&gSpriteTables->attrs[s->animId]) || !InRom(f = gSpriteTables->attrs[s->animId].sub))
        return NULL;
    f = s->unk4 >> 28 ? &gSpriteTables->attrs[s->animId].full[s->unk4 & 0xFFFFFFF].sub : &f[s->unk4];
    return InRom(f) ? f : NULL;
}

// ---- Colours ----------------------------------------------------------------------------------

#define COLOURS 8
static u16 sColours[COLOURS][16];
static int sColoursUsed;

// How the game changes all colours at the moment: by adding to each channel, within its limits.
static bool32 Fade(s8 *add)
{
    const struct PaletteEffectManager *m = &gPaletteEffectManager;
    const u16 *from = (const u16 *)&gSourcePalettes + 0x100, *to = gObjPalette;
    int i, c;
    bool32 active = FALSE;

    for (i = 0; i < 8; i++)
        active |= m->unk80[i] != NULL;
    if (!active)
        return FALSE;
    for (c = 0; c < 15; c += 5) {
        int low = 31, high = -31, sum = 0;

        for (i = 0x81; i < 0x100; i++) {
            int a, b;

            if (!(i & 15))
                continue;
            a = from[i] >> c & 31;
            b = to[i] >> c & 31;
            if (b != 0 && b != 31) {
                sum = b - a;
                break;
            }
            // At a limit it is at least or at most this much.
            if (b == 31 && 31 - a > high)
                high = 31 - a;
            if (b == 0 && -a < low)
                low = -a;
        }
        if (i == 0x100)
            sum = high > 0 ? high : low < 0 ? low : 0;
        add[c / 5] = sum;
    }
    return add[0] || add[1] || add[2];
}

// Colours from ROM as the game would have them in its palette now: changed when loaded, then faded.
static const u16 *Now(const u16 *colours, const s8 *add)
{
    bool32 map = gMainFlags & MAIN_FLAG_OBJ_PALETTE_TRANSFORMATION_ENABLE;
    u16 *to;
    int i, c;

    if ((!add && !map) || sColoursUsed == COLOURS)
        return colours;
    to = sColours[sColoursUsed++];
    for (i = 0; i < 16; i++) {
        u16 from = colours[i];

        if (map)
            from = gRgbMap[0][from & 31] | gRgbMap[1][from >> 5 & 31] | gRgbMap[2][from >> 10 & 31];
        to[i] = add ? 0 : from;
        for (c = 0; add && c < 15; c += 5) {
            int v = (from >> c & 31) + add[c / 5];

            to[i] |= (v < 0 ? 0 : v > 31 ? 31 : v) << c;
        }
    }
    return to;
}

// The colours that the game would load for an object, or NULL and the palette that has them.
static const u16 *ColoursOf(const struct ObjectTemplate *obj, u8 *palette)
{
    u16 key = gUnk_08351648[obj->type].unk8;
    const s32 *w;
    int i;

    if (obj->type <= OBJ_DROPPY && (obj->unk22 & 0x8000))
        key = gUnk_08351648[OBJ_DROPPY].unk8;
    *palette = 15;
    if (!key)
        return NULL;
    for (i = 0; i < gUnk_02022EA0; i++)
        if (gUnk_02022E60[i] == key) {
            *palette = i + 8;
            return NULL;
        }
    w = gSpriteTables->anims[key & 0xFFF][obj->unkF].words;
    for (i = 0; i < 4 && w[0] == -1; i++)
        w += 3;
    return w[0] == -2 ? gSpriteTables->palette + 0x10 * w[1] : NULL;
}

// ---- The objects ------------------------------------------------------------------------------

// Has the player opened, freed or used it, so that it looks different from the start?
static bool32 Changed(const struct ObjectTemplate *obj, u8 slot)
{
    switch (obj->type) {
    case OBJ_SMALL_CHEST:
    case OBJ_BIG_CHEST:
        return HasChest(obj->unk11);
    case OBJ_BIG_BUTTON:
        return *GetStateSlot(STATE_SLOT_WORLD, obj->unk4, slot) != 0;
    case OBJ_MIRROR_SHARD:
        return NumShardsCollected() >= 8;
    case OBJ_JACK:
    case OBJ_VERTICAL_SLIDING_DOOR:
        return *GetStateSlot(STATE_SLOT_ROOM, obj->unk4, slot) != 0;
    }
    return FALSE;
}

static struct Sprite *Add(PpuAhead *out, const struct ObjectTemplate *obj, int dx, int dy)
{
    memset(out, 0, sizeof *out);
    out->sprite.x = obj->x + dx;
    out->sprite.y = obj->y + dy;
    out->sprite.unk1C = 0x10;
    out->sprite.palId = 15;
    return &out->sprite;
}

// A sprite after its first animation step.
static const u8 kWords[] = { 0, 3, 3, 2, 1, 2, 3, 2, 3, 2, 4, 2, 2 }; // of the commands -1 to -12
static void Start(PpuAhead *out, u16 anim, u8 variant, u32 bits, u16 order)
{
    struct Sprite *s = &out->sprite;
    const s32 *w = gSpriteTables->anims[anim][variant].words;
    u32 at = 0;

    while (w[at] < 0 && w[at] >= -12 && at < 40)
        at += kWords[-w[at]];
    s->animId = anim;
    s->variant = variant;
    s->unk4 = w[at + 1];
    s->animCursor = at + 2;
    s->unk8 = bits;
    s->unk14 = order;
    out->clipped = TRUE;
}

// Where a door leads: is it open, does it lead to one of the special rooms, has the player been there?
struct Door { bool8 open, special, visited; };
static struct Door DoorAt(const struct LevelInfo *level, int x, int y)
{
    struct Door d = { FALSE, FALSE, FALSE };
    union LevelInfo_1E0 at = level->unk1E0;
    const struct Unk_08930E00_2 *list;
    int width = level->roomWidth / 16, i, tile;

    if (x < 0 || y < 0 || x >= width || y >= level->roomHeight / 16)
        return d;
    tile = gUnk_02024ED0[level->unk65E][y * width + x];
    if (!(gCollisionAttributes[tile] & 0x4000))
        return d;
    for (i = 0; at.pat1->unk01 != tile || at.pat1->unk02 != x || at.pat1->unk03 != y; i++) {
        if (i == 500 || !at.pat1->unk04)
            return d;
        at.pat1 = (void *)at.pat1 + at.pat1->unk04;
    }
    d.open = TRUE;
    d.special = at.pat3->unk08 >= 0x3D4 && at.pat3->unk08 <= 0x3DD;
    list = gUnk_08D640A4[gRoomProps[level->currentRoom].doorsIdx]->unk00.pat2;
    for (i = 0; i < 16 && list->unk01; i++, list = (const void *)list + list->unk01)
        if (list->unk00 == 2 && list->unk04 == at.pat3->unk08 && list->unk06 == at.pat3->unk0A && list->unk07 == at.pat3->unk0B)
            d.visited = gVisitedDoors[gRoomProps[level->currentRoom].doorsIdx] >> i & 1;
    return d;
}

#define MIRROR 0x294   // the glow of a mirror: variants by where it leads
#define NEW_MARK 0x2CF // above a door that nobody has used yet

// The doors change with the game's progress. As in CreateMirrorDoor() and CreateAreaDoor().
static int Doors(PpuAhead *out, const struct ObjectTemplate *obj, const struct LevelInfo *level)
{
    const struct AnimInfo *look = gUnk_08351648[obj->type].unk14;
    int n = 0;

    if (obj->type == OBJ_DOOR) {
        struct Door d = DoorAt(level, obj->x >> 4, obj->y >> 4);
        int state = d.special ? 2 : 0;

        if (obj->subtype1 == 2) {
            d.open = !*GetStateSlot(STATE_SLOT_SESSION, obj->unk4, 0);
            state = 0;
        }
        if (!d.open && obj->subtype1 == 1)
            return 0;
        if (!d.open)
            state = 1;
        Add(&out[n], obj, 0, 8);
        Start(&out[n++], look[state].animId, look[state].variant, 0x40C2400, 0x7C0);
        if (!d.open)
            return n;
        Add(&out[n], obj, 0, 8);
        Start(&out[n++], MIRROR, d.special ? (d.visited ? 8 : 4) : obj->unk22 & 0x100 ? (d.visited ? 9 : 10) : d.visited ? 2 : 3, 0x40C2000, 0x780);
        if (obj->unk22 & 1) {
            Add(&out[n], obj, 0, 8);
            Start(&out[n++], MIRROR, 7, 0x40C2000, 0x780);
        }
    } else if (obj->type == OBJ_HUB_MIRROR) {
        if (!*GetStateSlot(STATE_SLOT_WORLD, obj->unk4, level->unk65E)
         || DoorAt(level, obj->x >> 4, (obj->y >> 4) + 1).visited)
            return 0;
        Add(&out[n], obj, 0, -16);
        Start(&out[n++], NEW_MARK, 0, 0x40C2400, 0x780);
    } else {
        struct Door d = DoorAt(level, obj->x >> 4, (obj->y - 8) >> 4), to = DoorAt(level, obj->x >> 4, (obj->y * 256 - 0xFFF) >> 12);

        if (!d.open)
            return 0;
        Add(&out[n], obj, 0, 0);
        Start(&out[n++], look[0].animId, look[0].variant, 0x4042400, 0x7C0);
        out[0].clipped = FALSE;
        if (obj->unk22 & 0x100) {
            Add(&out[n], obj, 0, -10);
            Start(&out[n++], MIRROR, to.visited ? 9 : 10, 0x40C2000, 0x780);
        } else if (!to.visited) {
            Add(&out[n], obj, 0, -40);
            Start(&out[n++], NEW_MARK, 0, 0x40C2400, 0x780);
        }
    }
    return n;
}

// own: a bit for each sprite with the object's own colours.
static int FromTable(PpuAhead *out, const struct ObjectTemplate *obj, const s16 *look, u32 *own)
{
    const s16 *form;
    struct ObjectBase from;
    const struct Kirby *k;
    int i, n, dy;

    // The game turns an object to the nearest player when it creates it.
    memset(&from, 0, sizeof from);
    from.roomId = sRoom.room;
    from.x = obj->x * 0x100;
    from.y = obj->y * 0x100;
    k = FindTargetKirby(&from);
    dy = (k->base.y >> 8) - obj->y;
    // Both sides: a count, then [least distance downwards, form] by distance.
    n = look[0];
    look++;
    if (from.x <= k->base.x) {
        look += n * 2;
        n = *look++;
    }
    form = &kAheadData[(u16)look[1]];
    for (i = 1; i < n && dy >= look[i * 2]; i++)
        form = &kAheadData[(u16)look[i * 2 + 1]];
    n = *form++;
    *own = 0;
    for (i = 0; i < n && i < SPRITES; i++, form += 3) {
        const struct AheadPicture *p = &kAheadPicture[form[0]];
        struct Sprite *s = Add(&out[i], obj, form[1], form[2]);

        s->unk4 = p->frame;
        s->unk8 = p->bits;
        s->animId = p->anim;
        s->animCursor = p->cursor;
        s->unk14 = p->order;
        s->variant = p->variant;
        s->palId = p->palette;
        out[i].clipped = p->clipped;
        if (p->palette == 0xFF) {
            out[i].palette = ColoursOf(obj, &s->palId);
            *own |= 1u << i;
        }
    }
    return i;
}

// ---- What the game has removed ----------------------------------------------------------------
//
// The game creates an object again where it was at first, as soon as that place comes near the original view.
// So a removed one goes there, out of the reach of the players, and is there in time. If its place is in their
// reach already, it goes out of the picture instead, and comes back in from the side when the place is out of
// reach. What does not walk or fly waits, and goes to its place only when the view comes back.

// The game removes what is further than this from the middle of the view of every player in the room; see
// sub_0803D6B4(). A little less here, for what moved in the meantime.
#define FAR_X (168 - 4)
#define FAR_Y (128 - 4)
#define LET_BE 3 // what was displayed that long beyond, and goes while no view moves, does not go for the distance
#define NEAR 16 // a last picture is not shown this close to the original view
#define PAST 48

struct Past {
    PpuAhead part;
    const struct Sprite *at;
    s16 x, y;          // of the object that decides
    s16 from_x, from_y; // of the object in the list, when it was removed
    s16 pace;          // of its walk, in 1/256 pixels
    bool8 left, own;   // looks to the left; has the object's own colours
    bool8 leaves;      // on its way out of the picture
    u8 beyond;         // frames in which the game displayed it further away than it lets things be
    s16 speed_x, speed_y; // in 1/256 pixels, for what does not come from the room's list
    s32 way_x, way_y;     // that it has made since the game removed it
    s16 index;         // in the list, or -1
    s16 line;          // what flies ends there
    bool8 gone, flies;
};

// What is remembered of a frame. More frames than a rollback goes back.
#define FRAMES 16
#define DUST_AHEAD 24 // frames that dust needs through the margin, at most
static struct Memory {
    bool8 known;
    u16 room;
    u32 frame;
    const struct ObjectTemplate *list;
    int x, y;                  // of the picture
    s16 cam_x[4], cam_y[4];    // of the players who create objects; AWAY: in another room
    u32 there[OBJECTS / 32];   // the game had it
    u32 held[OBJECTS / 32];    // it is gone, and its place has been in the picture since then
    u16 chance[DUST_AHEAD];    // random numbers of this frame and those before it, see DustAhead()
    u8 beat;                   // 0 to STAR_FRAMES - 1, stands still with the game
    int count;
    struct Past past[PAST];
} sMemory[FRAMES];

// The star at a door, and the light that goes on and off around it.
#define STAR_ANIM 660
#define STAR_LIGHT 3
#define STAR_FRAMES 12
#define AWAY 0x7000
#define BIT(set, i) ((set)[(i) >> 5] >> ((i) & 31) & 1)
#define SET(set, i) ((set)[(i) >> 5] |= 1u << ((i) & 31))
#define CLEAR(set, i) ((set)[(i) >> 5] &= ~(1u << ((i) & 31)))

static int Between(int v, int least, int most) { return v < least ? least : v > most ? most : v; }

static bool32 FarAway(int x, int y, int far_x, int far_y)
{
    int i;

    for (i = 0; i < gNumKirbys; i++) {
        const struct LevelInfo *l = &gCurLevelInfo[i];

        if (l->currentRoom == sRoom.room && abs(x - 120 - (l->viewportPosition.x >> 8)) <= far_x
         && abs(y - 80 - (l->viewportPosition.y >> 8)) <= far_y)
            return FALSE;
    }
    return TRUE;
}

static int IndexOf(const struct ObjectTemplate *t)
{
    int lo = 0, hi = sRoom.count;

    while (lo < hi) {
        int mid = (lo + hi) >> 1;

        if (sRoom.object[mid].obj < t)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < sRoom.count && sRoom.object[lo].obj == t ? lo : -1;
}

static int Distance(int x, int y)
{
    const struct LevelInfo *l = &gCurLevelInfo[gLocalPlayerId];
    int dx = abs(x - 120 - (l->viewportPosition.x >> 8)) - FAR_X, dy = abs(y - 80 - (l->viewportPosition.y >> 8)) - FAR_Y;

    return dx > dy ? dx : dy;
}

// The objects that a sprite goes with: its own, and those that made it, unless that is a Kirby. The furthest
// decides when it is removed. FALSE for a spark or dust of nothing in the list: it would only hang there.
static bool32 OwnerOf(struct Past *p, u32 object)
{
    int depth;
    bool32 part = TRUE; // still the same thing, not something that it has thrown
    bool32 spark = FALSE;

    p->x = p->part.sprite.x;
    p->y = p->part.sprite.y;
    p->index = -1;
    p->speed_x = p->speed_y = 0;
    p->way_x = p->way_y = 0;
    p->own = p->leaves = FALSE;
    if ((u32)p->at < object || (u32)p->at - object > 0x400)
        return FALSE;
    for (depth = 0; depth < 4 && InMemory(object); depth++) {
        const struct ObjectBase *o = (const void *)object;
        const struct EffectObject *e = (const void *)object;
        u8 kind = o->header.kind;
        int x, y;

        if (kind == 0 || kind > 3)
            break;
        x = (kind == 3 ? e->x : o->x) >> 8;
        y = (kind == 3 ? e->y : o->y) >> 8;
        if (depth == 0 || Distance(x, y) > Distance(p->x, p->y)) {
            p->x = x;
            p->y = y;
        }
        if (depth == 0 && kind != 3) {
            p->speed_x = o->xspeed;
            p->speed_y = -o->yspeed;
        }
        if (kind == 1 && part) {
            const struct Object *of = (const void *)o;

            if (of->unk80 <= 0 && of->type >= OBJ_MR_FROSTY && of->type <= OBJ_DARK_META_KNIGHT_W8)
                return FALSE; // beaten for good
            // One that is beaten goes on as it flies. It is another one that comes back.
            p->index = of->unk80 > 0 || of->type > OBJ_WADDLE_DEE_2 ? IndexOf(of->objTemplate) : -1;
            p->from_x = x;
            p->from_y = y;
            p->pace = Between(abs(o->xspeed), 0x80, 0x180);
            p->left = o->flags & 1;
            p->own = p->part.sprite.palId == o->sprite.palId;
        }
        spark |= depth == 0 && kind == 3;
        part = part && kind == 3;
        object = (u32)(kind == 3 ? e->parent : o->parent);
    }
    return !spark || p->index >= 0;
}

#define REMOVED 0x1000 // ObjectBase.flags: its task ends

// The dust of a wind ends 28 pixels outside the original view, or where the wind does. See sub_080AA108().
static bool32 IsDust(struct Past *p, u32 object)
{
    const struct EffectObject *e = (const void *)object;
    const struct Object *wind;

    if (!InMemory(object) || e->header.kind != 3)
        return FALSE;
    wind = e->parent;
    if (!InMemory((u32)wind) || wind->base.header.kind != 1 || wind->type != OBJ_WIND_EFFECT)
        return FALSE;
    p->x = p->part.sprite.x;
    p->y = p->part.sprite.y;
    p->index = -1;
    p->speed_x = e->unk3C;
    p->speed_y = -e->unk3E;
    p->way_x = p->way_y = 0;
    p->line = e->unk4;
    return TRUE;
}

// Meta Knight, called by the ability Magic, crosses the original view three times and is put to the start of the
// next pass as soon as he has left it. See sub_08083B04().
#define KNIGHT 0x209
static bool32 IsKnight(struct Past *p, u32 object)
{
    const struct ObjectBase *o = (const void *)object;

    if (p->part.sprite.animId != KNIGHT || !InMemory(object) || o->header.kind != 2)
        return FALSE;
    p->x = p->part.sprite.x;
    p->y = p->part.sprite.y;
    p->index = -1;
    p->speed_x = o->xspeed;
    p->speed_y = -o->yspeed;
    p->way_x = p->way_y = 0;
    p->line = p->speed_x > 0 ? 0x7FFF : -0x8000;
    return TRUE;
}

static bool32 BehindLine(const struct Past *p)
{
    int x = p->part.sprite.x, y = p->part.sprite.y;

    return p->speed_x > 0 ? x > p->line : p->speed_x < 0 ? x < p->line : p->speed_y > 0 ? y > p->line : y < p->line;
}

// The local view stands still: a pause, or a scene.
static bool32 Still(void) { return gUnk_03000510.unk4 & (1 << gLocalPlayerId | 0x10); }

// The object of an entry in the list of a room, or NULL.
static const struct Object *ObjectOf(const struct Unk_02023720 *n)
{
    u32 o = (u32)n->unk08 - offsetof(struct Object, base.unk56);

    return InMemory(o) ? (const void *)o : NULL;
}

static bool32 Alive(const struct ObjectTemplate *t)
{
    const struct Unk_02023720 *n;
    int i, k;

    for (i = 0; i < gNumKirbys; i++) {
        if (gCurLevelInfo[i].currentRoom != sRoom.room)
            continue;
        for (n = gCurLevelInfo[i].unk1F0.first, k = 0; InMemory((u32)n) && k < 64; n = n->next, k++) {
            const struct Object *o = ObjectOf(n);

            if (o && o->objTemplate == t && !(o->base.flags & REMOVED))
                return TRUE;
        }
    }
    return FALSE;
}

#define WIDE_W 400
#define WIDE_H 240
#define SKY_ROOM 919 // its picture follows the view up and down without a limit

static bool32 Outside(const struct Memory *m, int x, int y)
{
    return x < m->x - REACH || x >= m->x + WIDE_W + REACH || y < m->y - REACH || y >= m->y + WIDE_H + REACH;
}

// Can the sprite be seen in the picture? The place of the picture is not known to the pixel.
#define SLACK 16
static bool32 InPicture(const struct Memory *m, const struct Sprite *s)
{
    const struct SpriteAttributes_Sub *f = FrameOf(s);
    int x, y;

    if (!f)
        return FALSE;
    x = s->x - (s->unk8 & 0x400 ? f->width - f->offsetX : f->offsetX);
    y = s->y - (s->unk8 & 0x800 ? f->height - f->offsetY : f->offsetY);
    return x + f->width > m->x - SLACK && x < m->x + WIDE_W + SLACK && y + f->height > m->y - SLACK && y < m->y + WIDE_H + SLACK;
}

// How far the nearest view has to move until the game creates what starts there. 0 or less: that place is in reach
// already, and nothing is created before it has been out of it. Above -BESIDE it is still beside the view.
// See sub_0800A2B4().
#define BESIDE 16
static int ToReach(const struct Memory *m, const struct ObjectTemplate *t)
{
    int i, best = AWAY, x = t->x >> 4 << 4, y = t->y >> 4 << 4;

    for (i = 0; i < 4; i++) {
        int dx, dy;

        if (m->cam_x[i] == AWAY)
            continue;
        dx = x < m->cam_x[i] ? m->cam_x[i] - x - 47 : x - 272 - m->cam_x[i];
        dy = y < m->cam_y[i] ? m->cam_y[i] - y - 47 : y - 192 - m->cam_y[i];
        dx = dx > dy ? dx : dy;
        if (dx < best)
            best = dx;
    }
    return best;
}

static bool32 Walks(const struct ObjectTemplate *t)
{
    switch (t->type) {
    case OBJ_GLUNK: case OBJ_BLOCKIN: case OBJ_JACK: case OBJ_SHOTZO_1:
        return FALSE;
    }
    return t->type <= OBJ_WADDLE_DEE_2;
}

static void Move(struct Past *p, s32 dx, s32 dy)
{
    struct Sprite *s = &p->part.sprite;

    s->x -= p->way_x >> 8;
    s->y -= p->way_y >> 8;
    p->way_x += dx;
    p->way_y += dy;
    s->x += p->way_x >> 8;
    s->y += p->way_y >> 8;
}

static void Turn(struct Past *p, bool32 left)
{
    struct Sprite *s = &p->part.sprite;

    if (p->left == left)
        return;
    p->left = left;
    s->unk8 ^= 0x400;
    s->x = 2 * (p->from_x + (p->way_x >> 8)) - s->x;
}

// One frame of its animation, as sub_08155128() does it, without loading anything.
static void Animate(struct Sprite *s)
{
    int i;

    if (s->unk8 & 0x4000)
        return;
    if (s->unk16 > 0) {
        s->unk16 -= 0x10 * s->unk1C;
        return;
    }
    for (i = 0; i < 16; i++) {
        const union AnimCmd *variants = gSpriteTables->anims[s->animId];
        const s32 *w = InRom(variants) && InRom(&variants[s->variant]) ? variants[s->variant].words + s->animCursor : NULL;

        if (!InRom(w)) {
            s->unk8 |= 0x4000;
            return;
        }
        if (w[0] >= 0) {
            s->unk16 += (w[0] << 8) - 0x10 * s->unk1C;
            s->unk4 = w[1];
            s->animCursor += 2;
            return;
        }
        if (w[0] == -3) {
            s->animCursor -= w[1];
        } else if (w[0] == -9) {
            s->animId = (u16)w[1];
            s->variant = w[1] >> 16;
            s->animCursor = 0;
        } else if (w[0] == -4 || w[0] < -12) {
            s->unk8 |= 0x4000;
            return;
        } else {
            s->animCursor += kWords[-w[0]];
        }
    }
}

// The next step of what is gone and in the list. FALSE: it is where it starts, and is shown as that from now on.
static bool32 Walk(struct Past *p, const struct Memory *now, const struct Memory *old, const struct LevelInfo *level)
{
    const struct ObjectTemplate *t = sRoom.object[p->index].obj;
    int x = p->from_x + (p->way_x >> 8), y = p->from_y + (p->way_y >> 8), reach = ToReach(now, t), closer = ToReach(old, t) - reach;
    s32 dx = (t->x - p->from_x) * 256 - p->way_x, dy = (t->y - p->from_y) * 256 - p->way_y, far, step = p->pace;
    int side_x, side_y;

    if (!BIT(now->there, p->index)) {
        int fine = abs(dx) < 0xB0000 && abs(dy) < 0xB0000 ? 4 : 10; // so that the squares fit

        far = Sqrt((u32)(dx >> fine) * (dx >> fine) + (u32)(dy >> fine) * (dy >> fine)) << fine;
        if (far <= 0x200 && reach > 0)
            return FALSE;
        if (reach > 0)
            p->leaves = FALSE;
        else if (closer > 0)
            p->leaves = TRUE;
        if (far <= 0x200 && reach > -BESIDE && !p->leaves)
            return TRUE;
        if (reach > 0 || (reach > -BESIDE && !p->leaves)) {
            if (!Walks(t) && closer <= 0) // what fell down does not rise without need
                return TRUE;
            // In little more than half a second if it could be needed at any moment.
            if (reach < 48 && far / 32 > step)
                step = Between(far / 32, 0, 0x300);
            if (closer > 0 && reach > 0) {
                long long need = (long long)(far / reach) * closer;

                if (need > step)
                    step = need < far ? need : far;
            }
            if (step > far)
                step = far;
            if (Walks(t) && abs(dx) > 0x200)
                Turn(p, dx < 0);
            Move(p, (long long)dx * step / far, (long long)dy * step / far);
            return TRUE;
        }
    }
    if (!Walks(t))
        return TRUE;
    // Away from the view, and faster than it follows.
    x -= level->viewportPosition.x >> 8;
    y -= level->viewportPosition.y >> 8;
    side_x = x < 0 ? -1 : x >= 240 ? 1 : 0;
    side_y = side_x ? 0 : y < 80 ? -1 : 1;
    closer = side_x * (now->x - old->x) + side_y * (now->y - old->y);
    step += closer > 0 ? closer * 256 + 0x100 : 0;
    if (side_x)
        Turn(p, side_x < 0);
    Move(p, side_x * step, side_y * step);
    return TRUE;
}

// One that will come back, but not from its last place: it comes in from the side.
static int ComeIn(struct Memory *now, int i, const struct LevelInfo *level)
{
    const struct ObjectTemplate *t = sRoom.object[i].obj;
    const s16 *look = Changed(t, level->unk65E) ? sRoom.object[i].other : sRoom.object[i].look;
    PpuAhead part[SPRITES];
    u32 own;
    int k, n, side, dx, dy = 0, cam_x = level->viewportPosition.x >> 8;

    if (!look || !Walks(t) || ToReach(now, t) <= -BESIDE)
        return 0;
    n = FromTable(part, t, look, &own);
    if (now->count + n > PAST)
        return 0;
    side = t->x < cam_x + 120 ? -1 : 1;
    dx = side < 0 ? now->x - 40 - t->x : now->x + WIDE_W + 40 - t->x;
    if (t->x >= cam_x && t->x < cam_x + 240) {
        dx = 0;
        dy = t->y < (level->viewportPosition.y >> 8) + 80 ? now->y - 40 - t->y : now->y + WIDE_H + 40 - t->y;
    }
    for (k = 0; k < n; k++) {
        struct Past *p = &now->past[now->count++];

        memset(p, 0, sizeof *p);
        p->part = part[k];
        p->part.palette = NULL;
        p->index = i;
        p->from_x = t->x;
        p->from_y = t->y;
        p->pace = 0x100;
        p->left = !(part[0].sprite.unk8 & 0x400);
        p->own = own >> k & 1;
        p->gone = TRUE;
        Move(p, dx * 256, dy * 256);
    }
    return n;
}

// Whose start may not be shown yet: until neither that nor the last picture is to be seen.
static void Hold(struct Memory *now, const struct LevelInfo *level)
{
    u32 seen[OBJECTS / 32] = { 0 }, any[OBJECTS / 32] = { 0 };
    int i, k, count = 0;

    for (i = 0; i < now->count; i++) {
        const struct Past *p = &now->past[i];

        if (!p->gone || p->index < 0)
            continue;
        SET(any, p->index);
        if (InPicture(now, &p->part.sprite))
            SET(seen, p->index);
    }
    for (i = 0; i < sRoom.count; i++) {
        const struct ObjectTemplate *t = sRoom.object[i].obj;
        const s16 *look;
        PpuAhead part[SPRITES];
        u32 own;
        int n;

        if (!BIT(now->held, i) || BIT(seen, i))
            continue;
        look = Changed(t, level->unk65E) ? sRoom.object[i].other : sRoom.object[i].look;
        n = look ? FromTable(part, t, look, &own) : 0;
        for (k = 0; k < n && !InPicture(now, &part[k].sprite); k++)
            ;
        if (k == n && (n || Outside(now, t->x, t->y)))
            CLEAR(now->held, i);
        else if (!BIT(any, i) && !Still())
            ComeIn(now, i, level);
    }
    for (i = 0; i < now->count; i++) {
        const struct Past *p = &now->past[i];

        if (!p->gone || p->index < 0 || BIT(now->there, p->index) || BIT(now->held, p->index))
            now->past[count++] = *p;
    }
    now->count = count;
}

// What is gone, and what is near the distance of removal.
static void RememberPast(struct Memory *now, const struct Memory *old, const struct LevelInfo *level)
{
    int cam_x = level->viewportPosition.x >> 8, cam_y = level->viewportPosition.y >> 8;
    int i, k, count = 0, before = old ? old->count : 0;
    bool8 again[PAST] = { 0 }; // the game displays it in this frame
    bool32 still = Still(), stand = old && !memcmp(now->cam_x, old->cam_x, sizeof now->cam_x + sizeof now->cam_y);
    u32 object;

    // In the first frame of a room there can still be sprites of the one before.
    for (i = 0; old && count < PAST && PpuWideNoted(i, &now->past[count].part, &now->past[count].at, &object); i++) {
        struct Past *p = &now->past[count];
        const struct Sprite *s = &p->part.sprite;
        int beyond = 0;

        for (k = 0; k < before; k++)
            if (old->past[k].at == p->at && !again[k] && abs(old->past[k].part.sprite.x - s->x) < 48
             && abs(old->past[k].part.sprite.y - s->y) < 48) {
                again[k] = TRUE;
                beyond = old->past[k].beyond;
                break;
            }
        if ((const void *)p->at >= (const void *)gKirbys && (const void *)p->at < (const void *)&gKirbys[4])
            continue;
        p->flies = IsDust(p, object) || IsKnight(p, object);
        if (p->flies) {
            p->gone = FALSE;
            p->beyond = 0;
            count += s->x < cam_x || s->x >= cam_x + 240 || s->y < cam_y || s->y >= cam_y + 160;
            continue;
        }
        if (Distance(s->x, s->y) < -24 - REACH) // what it belongs to is not far from it
            continue;
        if (!OwnerOf(p, object) || !FarAway(p->x, p->y, FAR_X - 24, FAR_Y - 24))
            continue;
        p->gone = FALSE;
        p->beyond = !FarAway(p->x, p->y, FAR_X + 4, FAR_Y + 4) ? 0 : beyond < LET_BE ? beyond + 1 : beyond;
        count++;
    }
    for (k = 0; k < before && count < PAST; k++) {
        struct Past *p = &now->past[count];
        const struct Sprite *s = &p->part.sprite;

        if (again[k])
            continue;
        *p = old->past[k];
        if (p->index >= sRoom.count)
            continue;
        if (!p->gone && !p->flies && ((p->beyond == LET_BE && stand) || !FarAway(p->x, p->y, FAR_X, FAR_Y)))
            continue;
        if (p->index >= 0 && BIT(now->there, p->index) && Alive(sRoom.object[p->index].obj))
            continue; // the game has made it again
        p->gone = TRUE;
        if (!still) {
            if (!p->flies)
                Animate(&p->part.sprite);
            if (p->index < 0) {
                Move(p, p->speed_x, p->speed_y);
            } else if (!Walk(p, now, old, level) && (sRoom.object[p->index].look || sRoom.object[p->index].other)) {
                CLEAR(now->held, p->index);
                continue;
            }
        }
        if (p->flies && BehindLine(p))
            continue;
        if (Outside(now, s->x, s->y)
         || (s->x >= cam_x - NEAR && s->x < cam_x + 240 + NEAR && s->y >= cam_y - NEAR && s->y < cam_y + 160 + NEAR)) {
            continue;
        }
        count++;
    }
    now->count = count;
}

// The state of this frame, from the frame before it and the game. NULL: not in a room.
static const struct Memory *Remember(void)
{
    const struct LevelInfo *level = &gCurLevelInfo[gLocalPlayerId];
    u32 frame = PortFrameNumber();
    struct Memory *now = &sMemory[frame % FRAMES];
    const struct Memory *old = &sMemory[(frame - 1) % FRAMES];
    int i, cam_x, cam_y;

    now->known = FALSE;
    if (!Sound() || level->currentRoom == 0xFFFF || !InRom(level->objlistPtr))
        return NULL;
    if (sRoom.room != level->currentRoom || sRoom.list != level->objlistPtr->unk0)
        EnterRoom(level);
    now->frame = frame;
    now->list = sRoom.list;
    now->room = sRoom.room;
    // As in Build() in ppu_wide_game.c.
    cam_x = level->viewportPosition.x >> 8;
    cam_y = level->viewportPosition.y >> 8;
    now->x = level->roomWidth < WIDE_W + 16 ? (level->roomWidth - WIDE_W) / 2 : Between(cam_x - 80, 8, level->roomWidth - 8 - WIDE_W);
    now->y = level->roomHeight < WIDE_H + 48 ? level->roomHeight - 32 - WIDE_H : Between(cam_y - 40, 8, level->roomHeight - 40 - WIDE_H);
    if (level->currentRoom == SKY_ROOM)
        now->y = cam_y - 40;
    now->x = Between(now->x, cam_x + 240 - WIDE_W, cam_x);
    now->y = Between(now->y, cam_y + 160 - WIDE_H, cam_y);
    if (!old->known || old->frame != frame - 1 || old->list != now->list || old->room != now->room
     || abs(old->x - now->x) > JUMP || abs(old->y - now->y) > JUMP) // another place in the room, not a movement
        old = NULL;
    for (i = 0; i < 4; i++) {
        const struct LevelInfo *l = &gCurLevelInfo[i];
        bool32 here = i < gNumHumanPlayers && l->currentRoom == level->currentRoom;

        now->cam_x[i] = here ? l->viewportPosition.x >> 8 : AWAY;
        now->cam_y[i] = here ? l->viewportPosition.y >> 8 : AWAY;
    }
    memset(now->there, 0, sizeof now->there);
    memset(now->held, 0, sizeof now->held);
    for (i = 0; i < sRoom.count; i++) {
        const struct ObjectTemplate *obj = sRoom.object[i].obj;

        if (sub_080027E8(obj->unk2, obj->unk3, level->unk65E))
            SET(now->there, i);
        else if (old && (BIT(old->there, i) || BIT(old->held, i)))
            SET(now->held, i);
    }
    for (i = 0; i < DUST_AHEAD; i++)
        now->chance[i] = old && i ? old->chance[i - 1] : gRngVal >> 16;
    now->beat = old ? (old->beat + !Still()) % STAR_FRAMES : 0;
    RememberPast(now, old, level);
    Hold(now, level);
    now->known = TRUE;
    return now;
}

#ifdef PPU_WIDE_SIM
// The dearest case for the cycle model: the game has just removed every object of the room.
void PpuWideAheadSimGone(void)
{
    struct Memory *m = &sMemory[PortFrameNumber() % FRAMES];

    memset(m->held, 0xFF, sizeof m->held);
    memset(m->there, 0, sizeof m->there);
}
#endif

#ifdef PPU_WIDE_TEST
int gWideTestAhead = 3; // bit 0: objects to come, bit 1: objects that are gone; 0 forgets all
#elif !defined(gWideTestAhead)
#define gWideTestAhead 3
#endif

// Can the original's camera get there? Some objects wait outside the room until their scene begins.
static bool32 InRoom(const struct Sprite *s, const struct LevelInfo *level)
{
    const struct SpriteAttributes_Sub *f = FrameOf(s);
    int x, y;

    if (!f)
        return FALSE;
    x = s->x - (s->unk8 & 0x400 ? f->width - f->offsetX : f->offsetX);
    y = s->y - (s->unk8 & 0x800 ? f->height - f->offsetY : f->offsetY);
    return x + f->width > 8 && x < level->roomWidth - 8 && y + f->height > 8 && y < level->roomHeight - 24;
}

// ---- Wind ------------------------------------------------------------------------------------

#define DUST 0x2C2
#define DUST_PLACES ((const u8 (*)[16])0x083536FC) // across the wind, in tiles

// The dust of a wind starts at the edge of the original view, and in a fixed rhythm. This is what will start
// there in the next frames, on its way from the edge of the wide picture. Its place across the wind depends on
// the random numbers. They are taken as they were when it came into the picture; if the game has used one since
// then, the dust that it starts is at another place. See sub_080A9CEC().
static int DustAhead(const struct Memory *m, PpuAhead *out, int most, const struct LevelInfo *level, int x0, int y0, int x1, int y1)
{
    const struct Unk_02023720 *node;
    int cam_x = level->viewportPosition.x >> 8, cam_y = level->viewportPosition.y >> 8;
    int n = 0, k;

    for (node = level->unk1F0.first, k = 0; InMemory((u32)node) && k < 64; node = node->next, k++) {
        const struct Object *o = ObjectOf(node);
        const struct ObjectTemplate *t = o ? o->objTemplate : NULL;
        int speed, counter, ahead, left, top, right, bottom, lead;

        if (!IsTemplate(t) || o->type != OBJ_WIND_EFFECT || o->base.flags & REMOVED || o->base.roomId != level->currentRoom)
            continue;
        speed = o->subtype == 0 ? 6 : o->subtype == 1 ? 8 : 10;
        left = (o->base.x >> 8) + t->unk1A;
        top = (o->base.y >> 8) + t->unk1C;
        right = left + t->unk1E;
        bottom = top + t->unk20;
        counter = o->base.counter;
        // The frames from the edge of the wide picture to that of the original.
        lead = t->subtype1 == 0 ? y1 - cam_y - 160 : t->subtype1 == 1 ? cam_x - x0 : t->subtype1 == 2 ? cam_y - y0 : x1 - cam_x - 240;
        lead = Between((lead + 8) / speed, 0, DUST_AHEAD - 1);
        for (ahead = 0; ahead < DUST_AHEAD && n < most; ahead++) {
            u32 frame = gUnk_0203AD40 + ahead, chance = frame + m->chance[lead > ahead ? lead - ahead : 0];
            int back = chance & 31, across = chance & 7, x, y, way = speed * ahead;
            const u8 *places = DUST_PLACES[Between(o->unk85, 0, t->subtype1 & 1 ? 0x13 : 0x1D)];

            if (--counter > 11 || counter & 1)
                continue;
            if (counter == 0)
                counter = 29;
            across += places[chance & 15] * 16;
            if (back > 28) // too far outside, ends at once
                continue;
            if (t->subtype1 == 1 || t->subtype1 > 2) {
                y = across + (o->unk85 > 0x13 && top < cam_y ? bottom - 160 : top);
                if (t->subtype1 == 1) {
                    x = (left > cam_x ? left : cam_x) - back - way;
                    if (x < left - back || x > right)
                        continue;
                } else {
                    x = (right < cam_x + 240 ? right : cam_x + 240) + back + way;
                    if (x > right + back || x < left)
                        continue;
                }
            } else {
                x = across + (o->unk85 > 0x1D && left < cam_x ? right - 240 : left);
                if (t->subtype1 == 2) {
                    y = (top > cam_y ? top : cam_y) - back - way;
                    if (y < top - back || y > bottom)
                        continue;
                } else {
                    y = (bottom < cam_y + 160 ? bottom : cam_y + 160) + back + way;
                    if (y > bottom + back || y < top)
                        continue;
                }
            }
            if (x < x0 - 16 || x >= x1 + 16 || y < y0 - 16 || y >= y1 + 16)
                continue;
            memset(&out[n], 0, sizeof out[n]);
            Start(&out[n], DUST, !(frame & 1), 0x40C2000, 0x280);
            out[n].sprite.x = x;
            out[n].sprite.y = y;
            out[n].sprite.unk1C = 0x10;
            out[n].sprite.palId = 15;
            n++;
        }
    }
    return n;
}

// His second and third pass, before the game puts him to the start of them.
static int KnightAhead(PpuAhead *out, int most, const struct LevelInfo *level)
{
    static const struct { u8 counter; s32 x, y, speed_x, speed_y; bool8 variant, flip; } pass[] = {
        { 38, 0x11C00, 0xA000, -0x7D0, -0x3D0, 0, TRUE }, { 90, -0x2C00, 0x5000, 0x600, 0, 1, FALSE },
    };
    const struct Sprite *at;
    PpuAhead now;
    u32 object;
    int i, k, n = 0;

    for (i = 0; n < most && PpuWideNoted(i, &now, &at, &object); i++) {
        struct Past p = { now };

        if (!IsKnight(&p, object))
            continue;
        for (k = 0; k < 2 && n < most; k++) {
            // The frame with this number both puts him there and moves him.
            int ahead = pass[k].counter - ((const struct ObjectBase *)object)->counter;

            if (ahead < 0 || ahead > 16)
                continue;
            out[n] = now;
            Start(&out[n], KNIGHT, pass[k].variant, (now.sprite.unk8 & ~0x400) | (pass[k].flip ? 0x400 : 0), now.sprite.unk14);
            out[n].clipped = now.clipped;
            out[n].sprite.x = (level->viewportPosition.x + pass[k].x - pass[k].speed_x * ahead) >> 8;
            out[n++].sprite.y = (level->viewportPosition.y + pass[k].y - pass[k].speed_y * ahead) >> 8;
        }
    }
    return n;
}

// Some things start just above the original view: the presents of the goal game. They come down from the edge
// of the wide picture instead, and are at their place before they reach the original view.
int PpuWideAheadRise(u32 object, const struct Sprite *s, int y, int up)
{
    const struct Object *o = (const void *)object;
    const struct SpriteAttributes_Sub *f;
    int below, start, far;

    if (y >= 0 || !InMemory(object) || o->base.header.kind != 1 || o->type != OBJ_GOAL_GAME_BONUS || !Sound())
        return 0;
    f = FrameOf(s);
    if (!f || s->unk4 >> 28)
        return 0;
    below = f->height - (s->unk8 & 0x800 ? f->height - f->offsetY : f->offsetY); // its lowest line from there
    start = 16 - below;
    far = -y - below;
    if (far <= 0 || start <= 0 || up <= start)
        return 0;
    if (far > start)
        far = start;
    return (up - start) * far * far / (start * start);
}

void PpuWideAheadFrame(void)
{
    if (gWideTestAhead)
        Remember();
    else
        memset(sMemory, 0, sizeof sMemory);
}

int PpuWideAhead(PpuAhead *out, int most, int x0, int y0, int x1, int y1)
{
    const struct LevelInfo *level = &gCurLevelInfo[gLocalPlayerId];
    const struct Memory *m = gWideTestAhead ? Remember() : NULL;
    int i, k, n = 0;
    s8 add[3];
    bool32 fade;

    if (!m)
        return 0;
    sColoursUsed = 0;
    fade = Fade(add);
    for (i = 0; i < sRoom.count && (gWideTestAhead & 1); i++) {
        const struct ObjectTemplate *obj = sRoom.object[i].obj;
        PpuAhead own[SPRITES];
        const s16 *look;
        u32 bits;
        int count;

        if (BIT(m->there, i) || BIT(m->held, i)
         || obj->x < x0 - REACH || obj->x >= x1 + REACH || obj->y < y0 - REACH || obj->y >= y1 + REACH)
            continue;
        if (obj->type == OBJ_DOOR || obj->type == OBJ_AREA_DOOR || obj->type == OBJ_HUB_MIRROR) {
            count = Doors(own, obj, level);
            for (k = 0; k < count; k++) // the light around a star flashes
                if (own[k].sprite.animId == STAR_ANIM && own[k].sprite.variant == STAR_LIGHT) {
                    int step;

                    for (step = 0; step < m->beat; step++)
                        Animate(&own[k].sprite);
                }
        } else {
            look = Changed(obj, level->unk65E) ? sRoom.object[i].other : sRoom.object[i].look;
            if (!look)
                continue;
            count = FromTable(own, obj, look, &bits);
        }
        for (k = 0; k < count && !InRoom(&own[k].sprite, level); k++)
            ;
        if (k == count)
            continue;
        for (k = 0; k < count && n < most; k++) {
            if (own[k].palette)
                own[k].palette = Now(own[k].palette, fade ? add : NULL);
            out[n++] = own[k];
        }
    }
    for (i = 0; i < m->count && n < most && (gWideTestAhead & 2); i++)
        if (m->past[i].gone && FrameOf(&m->past[i].part.sprite)) {
            const struct Past *p = &m->past[i];

            out[n] = p->part;
            // Its place in the palette can belong to something else by now.
            if (p->own && p->index >= 0)
                out[n].palette = ColoursOf(sRoom.object[p->index].obj, &out[n].sprite.palId);
            if (out[n].palette)
                out[n].palette = Now(out[n].palette, fade ? add : NULL);
            n++;
        }
    if (gWideTestAhead & 1) {
        n += DustAhead(m, out + n, most - n, level, x0, y0, x1, y1);
        n += KnightAhead(out + n, most - n, level);
    }
    return n;
}

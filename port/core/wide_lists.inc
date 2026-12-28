// The parts of the wide rule that are functions, see wide_rule.h. Compiled as port-src/src/wide_lists.c, with the game.
#include "global.h"
#include "data.h"
#include "kirby.h"
#include "object.h"
#include "wide_rule.h"
#include "functions.h"
#include "object_collision.h"
#include "constants/object_types.h"
// The lists of what can touch what in a frame. The original writes on behind a full one.
#define FULL 31 // of 32 places the last one is the end mark
#define FULL_SOLID 7

// What is given up first: 0 what no player has near the original view, then the rest, and bosses never.
static int Worth(const struct ObjectBase *o)
{
    int i;

    if (o->header.kind == 1 && ObjType38To52((const struct Object *)o))
        return 2;
    for (i = 0; i < gNumKirbys; i++) {
        const struct LevelInfo *l = &gCurLevelInfo[i];

        if (l->currentRoom == o->roomId
            && abs((o->x >> 8) - 120 - (l->viewportPosition.x >> 8)) <= 168
            && abs((o->y >> 8) - 80 - (l->viewportPosition.y >> 8)) <= 128)
            return 1;
    }
    return 0;
}

static void Replace(PTR32(struct ObjectBase) *list, int count, struct ObjectBase *o)
{
    int i, at = -1, least = Worth(o);

    for (i = count - 1; i >= 0; i--)
        if (list[i] && Worth(list[i]) < least) {
            at = i;
            least = Worth(list[i]);
        }
    if (at >= 0)
        list[at] = o;
}

void PortCollisionAdd(struct ObjectBase *o, unsigned room)
{
    u8 *count = &gUnk_02022EB0[room][o->header.kind - 1];
    u8 idx = room * 64 + (o->header.kind - 1) * 32;

    if (*count >= FULL) {
        Replace((void *)&gUnk_02022F50[idx], FULL, o);
        return;
    }
    idx += (*count)++;
    gUnk_02022F50[idx] = o;
    gUnk_02022F50[idx + 1] = NULL;
}

void PortSolidAdd(struct Object *o, unsigned room)
{
    u8 idx = room * 8;

    if (gUnk_02022F40[room] >= FULL_SOLID) {
        Replace((void *)&gUnk_02022EC0[0][idx], FULL_SOLID, &o->base);
        return;
    }
    idx += gUnk_02022F40[room]++;
    gUnk_02022EC0[0][idx] = o;
    gUnk_02022EC0[0][idx + 1] = NULL;
}

#define HERE 0x40000000 // of ObjectBase.unkC
#define BEGUN 0x20000000 // the same: has begun what it does, or was hit, and never waits again
static int InView(const struct ObjectBase *b, int x, int y, int around, int players)
{
    int i;

    for (i = 0; i < players; i++) {
        const struct LevelInfo *level = &gCurLevelInfo[i];
        int dx = x - (level->viewportPosition.x >> 8), dy = y - (level->viewportPosition.y >> 8);

        if (level->currentRoom == b->roomId && dx >= -around && dx <= 240 + around && dy >= -around && dy <= 160 + around)
            return 1;
    }
    return 0;
}

int PortHere(struct Object *o)
{
    struct ObjectBase *b = &o->base;
    const struct ObjectTemplate *t = o->objTemplate;

    if (!PORT_WIDE(&gCurLevelInfo[PortLevel(b->unk56)]))
        return 1;
    if (b->unkC & BEGUN)
        return 1;
    // The original's removal: 48 pixels around, some by their first place too.
    if (b->unkC & HERE && !(b->flags & 0x2000000) && !InView(b, b->x >> 8, b->y >> 8, 48, gNumKirbys)
        && !(b->unkC & 0x100 && t && InView(b, t->x, t->y, 48, gNumKirbys)))
        b->unkC &= ~HERE;
    if (InView(b, b->x >> 8, b->y >> 8, 0, gNumHumanPlayers))
        b->unkC |= HERE; // came by itself
    return !!(b->unkC & HERE);
}

// Only the beginning waits. Who has begun to fall, to aim or to come down goes on until he is removed, 48 pixels outside
// the picture like everybody. Else he would stop in sight as soon as the original view has moved away.
int PortBegin(struct Object *o)
{
    if (!PortHere(o))
        return 0;
    if (PORT_WIDE(&gCurLevelInfo[PortLevel(o->base.unk56)]))
        o->base.unkC |= BEGUN;
    return 1;
}

// Marks what the original would create now for a player: all around his view when a room is entered or the view jumps,
// else what comes with a new column or row of tiles. The same ranges as in CreateLevelObjects, sub_0800A2B4 and sub_0800A460.
void PortMark(int player, int all)
{
    const struct LevelInfo *own = &gCurLevelInfo[PortLevel(player)];
    int x = own->viewportPosition.x >> 12, y = own->viewportPosition.y >> 12, i, n;
    int from_x = own->viewportPositionUnmodified.x >> 12, from_y = own->viewportPositionUnmodified.y >> 12;

    if (!PORT_WIDE(own))
        return;
    if (all) {
        x = (own->viewportPosition.x + own->unk1C) >> 12;
        y = (own->viewportPosition.y + own->unk20) >> 12;
    }
    else if (x == from_x && y == from_y)
        return;
    for (i = 0; i < gNumKirbys; i++) {
        struct Unk_02023720 *node = gCurLevelInfo[i].unk1F0.first;

        for (n = 0; gCurLevelInfo[i].currentRoom == own->currentRoom && node && n < 64; node = node->next, n++) {
            struct Object *o = (void *)(uintptr_t)((u32)(uintptr_t)node->unk08 - 0x56);
            int dx, dy;

            if (o->base.header.kind != 1 || !o->objTemplate)
                continue;
            dx = (o->objTemplate->x >> 4) - x;
            dy = (o->objTemplate->y >> 4) - y;
            if (all ? o->objTemplate->unk5 & 1 || (dx >= -3 && dx <= 18 && dy >= -3 && dy <= 13) // the first: wherever it stands
                    : (dy >= -2 && dy <= 11
                       && ((from_x < x && (dx == 16 || dx == 17)) || (from_x > x && (dx == -2 || dx == -1))))
                        || (dx >= -2 && dx <= 16
                            && ((from_y < y && (dy == 11 || dy == 12)) || (from_y > y && (dy == -2 || dy == -1)))))
                o->base.unkC |= HERE;
        }
    }
}

// The tasks are for the rooms of all players together, and the wide view fills more of them. When they run low, what lies
// outside the original's range of every player there is not created yet. Then the room is marked, and PortLate goes
// through the original's own columns and rows as well. Both decide by what every console and every snapshot has.
int PortHolds(int player, const struct ObjectTemplate *t)
{
    const struct LevelInfo *own = &gCurLevelInfo[PortLevel(player)];
    int p, i;

    if (gNumTasks < PORT_TASK_LIMIT || !PORT_WIDE(own) || t->unk5 & 1)
        return 0;
    for (p = 0; p < gNumHumanPlayers; p++) {
        const struct LevelInfo *level = &gCurLevelInfo[PortLevel(p)];

        for (i = 0; i < 2 && level->currentRoom == own->currentRoom; i++) { // now, and where the view is about to go
            int dx = (t->x >> 4) - ((level->viewportPosition.x + (i ? level->unk1C : 0)) >> 12);
            int dy = (t->y >> 4) - ((level->viewportPosition.y + (i ? level->unk20 : 0)) >> 12);

            if (dx >= -3 && dx <= 18 && dy >= -3 && dy <= 13)
                return 0;
        }
    }
    for (p = 0; p < gNumHumanPlayers; p++)
        if (gCurLevelInfo[PortLevel(p)].currentRoom == own->currentRoom)
            PORT_HELD(&gCurLevelInfo[PortLevel(p)]) = 1;
    return 1;
}

static int Lives(int room, const struct ObjectTemplate *t)
{
    int i, n;

    for (i = 0; i < gNumKirbys; i++) {
        struct Unk_02023720 *node = gCurLevelInfo[i].unk1F0.first;

        for (n = 0; gCurLevelInfo[i].currentRoom == room && node && n < 64; node = node->next, n++) {
            struct Object *o = (void *)(uintptr_t)((u32)(uintptr_t)node->unk08 - 0x56);

            if (o->base.header.kind == 1 && o->objTemplate == t)
                return 1;
        }
    }
    return 0;
}

// Creates, in a room where something was held back, what the original creates now and is not there.
void PortLate(int player, int all)
{
    struct LevelInfo *own = &gCurLevelInfo[PortLevel(player)];
    int x = own->viewportPosition.x >> 12, y = own->viewportPosition.y >> 12, p;
    int from_x = own->viewportPositionUnmodified.x >> 12, from_y = own->viewportPositionUnmodified.y >> 12;
    const struct ObjectTemplate *t;

    if (!PORT_WIDE(own))
        return;
    for (p = 0; p < gNumHumanPlayers; p++) // for all who are there, also when the one who began leaves
        if (gCurLevelInfo[PortLevel(p)].currentRoom == own->currentRoom && PORT_HELD(&gCurLevelInfo[PortLevel(p)]))
            PORT_HELD(own) = 1;
    if (!PORT_HELD(own) || (!all && x == from_x && y == from_y))
        return;
    if (all) {
        x = (own->viewportPosition.x + own->unk1C) >> 12;
        y = (own->viewportPosition.y + own->unk20) >> 12;
    }
    for (t = own->objlistPtr->unk0; t->unk1; t = (const void *)((const u8 *)t + t->unk1)) {
        int dx = (t->x >> 4) - x, dy = (t->y >> 4) - y;

        if (!(all ? dx >= -3 && dx <= 18 && dy >= -3 && dy <= 13
                  : (dy >= -2 && dy <= 11
                     && ((from_x < x && (dx == 16 || dx == 17)) || (from_x > x && (dx == -2 || dx == -1))))
                      || (dx >= -2 && dx <= 16
                          && ((from_y < y && (dy == 11 || dy == 12)) || (from_y > y && (dy == -2 || dy == -1))))))
            continue;
        if (sub_080027E8(t->unk2, t->unk3, own->unk65E))
            continue;
        for (p = 0; p < gNumHumanPlayers; p++) { // in view of another it is there, or was defeated
            const struct LevelInfo *other = &gCurLevelInfo[PortLevel(p)];
            int ox = (t->x >> 4) - (other->viewportPosition.x >> 12), oy = (t->y >> 4) - (other->viewportPosition.y >> 12);

            if (p != player && other->currentRoom == own->currentRoom && ox >= -1 && ox <= 15 && oy >= -1 && oy <= 10)
                break;
        }
        if (p == gNumHumanPlayers && !Lives(own->currentRoom, t))
            CreateObject(player, t);
    }
}

// What waits as a whole, moving its picture, instead of only holding back one action: a Prank, who throws his only
// thing, a Laser Ball, who flies at the player and away, and a Snooter beside food, which he would eat unseen.
// And a boss whose fight has not begun: where he is woken, the picture locks.
int PortWaits(struct Object *o)
{
    const struct ObjectTemplate *t;

    if (o->type >= OBJ_SMALL_FOOD && o->type <= OBJ_INVINCIBLE_CANDY && PORT_WIDE(&gCurLevelInfo[PortLevel(o->base.unk56)]))
        PortHere(o); // in time, before a Snooter holds it
    // Hit, frozen, inhaled or eaten while it waited: from then on it goes on like any other, or it would stand there
    // without health.
    if (o->type <= 0x37 && (o->base.flags & 0x1000000 || o->base.unkC & 0x400 || o->unk80 <= 0)
        && PORT_WIDE(&gCurLevelInfo[PortLevel(o->base.unk56)])) {
        o->base.unkC |= BEGUN;
        return 0;
    }
    if (o->type >= OBJ_MR_FROSTY && o->type <= OBJ_DARK_META_KNIGHT_W8) // 0x200: cannot be touched yet; the room's own, not a part made in the fight
        return o->base.flags & 0x200 && o->objTemplate && (uintptr_t)o->objTemplate >> 25 == 0x08000000 >> 25 && !PortHere(o);
    if (o->type != OBJ_PRANK && o->type != OBJ_LASER_BALL && o->type != OBJ_SNOOTER_1)
        return 0;
    if (PortBegin(o))
        return 0;
    if (o->type != OBJ_SNOOTER_1)
        return 1;
    for (t = gCurLevelInfo[PortLevel(o->base.unk56)].objlistPtr->unk0; t->unk1; t = (const void *)((const u8 *)t + t->unk1))
        if (t->type >= OBJ_SMALL_FOOD && t->type <= OBJ_INVINCIBLE_CANDY
            && abs(t->x - (o->base.x >> 8)) < 192 && abs(t->y - (o->base.y >> 8)) < 64) {
            // He stands for two rounds of his picture. The one that runs when he may start does not count.
            if (o->unk83 == 0 && o->base.counter == 2)
                o->base.counter = 3;
            return 1;
        }
    return 0;
}

// An enemy that is gone may come back as soon as its place lies outside the original's range and outside the wide
// picture of every player, so that nobody sees it appear. Further away the scrolling creates it.
void PortReturn(void)
{
    int p, q;

    for (p = 0; p < gNumHumanPlayers; p++) {
        const struct LevelInfo *level = &gCurLevelInfo[PortLevel(p)];
        const struct ObjectTemplate *t;

        if (level->currentRoom == 0xFFFF || !PORT_WIDE(level) || !level->objlistPtr)
            continue;
        // like the original only while the picture moves on by a tile, so never for one who stands still
        if (level->viewportPosition.x >> 12 == level->viewportPositionUnmodified.x >> 12
            && level->viewportPosition.y >> 12 == level->viewportPositionUnmodified.y >> 12)
            continue;
        for (t = level->objlistPtr->unk0; t->unk1; t = (const void *)((const u8 *)t + t->unk1)) {
            int near = 0, seen = 0;

            if (t->type > 0x37 || t->spawnTable < 1 || t->spawnTable > 2 || sub_080027E8(t->unk2, t->unk3, level->unk65E))
                continue;
            for (q = 0; q < gNumHumanPlayers && !seen; q++) {
                const struct LevelInfo *other = &gCurLevelInfo[PortLevel(q)];
                struct PortView v;
                int dx, dy, out;

                if (other->currentRoom != level->currentRoom)
                    continue;
                v = PORT_VIEW_OF(other);
                out = max(max(v.x - t->x, t->x - (v.x + v.w)), max(v.y - t->y, t->y - (v.y + v.h)));
                dx = (t->x >> 4) - (other->viewportPosition.x >> 12);
                dy = (t->y >> 4) - (other->viewportPosition.y >> 12);
                seen = out < 16 || (dx >= -3 && dx <= 18 && dy >= -3 && dy <= 13);
                near |= q == p && out <= 40;
            }
            if (near && !seen && !PortHolds(p, t))
                CreateObject(p, t);
        }
    }
}

// A Snooter eats only what the original would have created beside him. His mouth is an object of its own.
int PortApart(struct ObjectBase *attack, struct ObjectBase *other)
{
    struct Object *o = attack->header.kind == 1 ? (void *)attack : attack->header.kind == 2 ? attack->parent : NULL;

    return o && o->base.header.kind == 1 && o->type == OBJ_SNOOTER_1 && other->header.kind == 1
        && ObjType5ETo6C((struct Object *)other) && !(PortHere(o) && PortHere((void *)other));
}

static int In(const struct ObjectBase *o, struct PortView v)
{
    int x = (o->x >> 8) + (o->flags & 1 ? -o->unk38 - o->unk3A * 2 : o->unk38), y = (o->y >> 8) + o->unk39;

    return x <= v.x + v.w && x + o->unk3A * 2 >= v.x && y <= v.y + v.h && y + o->unk3B * 2 >= v.y;
}

// What cannot come back, or starts something, is hit only in the original view.
static int Kept(const struct Object *o)
{
    if (o->type >= 0x9B)
        return o->type == OBJ_PARASOL || o->type == OBJ_ABILITY_STAR_1 || o->type == OBJ_ABILITY_STAR_2;
    // A boss cannot be hit at all until its fight begins and the picture is locked, so then all of the picture counts.
    if (o->type >= OBJ_MR_FROSTY && o->type <= OBJ_DARK_META_KNIGHT_W8)
        return 0;
    if (o->type > 0x37 || (o->objTemplate && o->objTemplate->unk2))
        return 1;
    switch (o->type) {
    case OBJ_JACK: case OBJ_UFO: case OBJ_COOKIN: case OBJ_DROPPY: case OBJ_PRANK: case OBJ_MIRRA: case OBJ_SHADOW_KIRBY:
        return 1;
    case OBJ_BOMBER: case OBJ_BANG_BANG:
        return !PortHere((struct Object *)o);
    }
    return 0;
}

// A Kirby's attack on the whole screen (Crash, Cook, two of Magic) reaches the whole picture of that player.
int PortReach(const struct ObjectBase *attack, const struct ObjectBase *other, int hit)
{
    const struct LevelInfo *level = &gCurLevelInfo[PortLevel(attack->unk56)];
    const struct Kirby *kirby = attack->parent;
    struct PortView old, view;
    int knight;

    if (!PORT_WIDE(level) || attack->header.kind != 2 || !kirby || kirby->base.header.kind != 0 || other->header.kind != 1)
        return hit;
    knight = attack->sprite.animId == 0x209 && attack->unk38 == -0x28;
    if (!knight && !(attack->unk38 == -0x78 && attack->unk39 == -0x50 && attack->unk3A == 0x78 && attack->unk3B == 0x50))
        return hit;
    view = PORT_VIEW_OF(level);
    if (Kept((const struct Object *)other)) {
        old = (struct PortView){ level->viewportPosition.x >> 8, level->viewportPosition.y >> 8, 240, 160 };
        return knight ? hit && In(other, old) : hit;
    }
    if (knight) { // from top to bottom
        old = view;
        view.x = (attack->x >> 8) + (attack->flags & 1 ? 0 : -0x28);
        view.w = 0x28;
        return In(other, old) && In(other, view);
    }
    return In(other, view);
}

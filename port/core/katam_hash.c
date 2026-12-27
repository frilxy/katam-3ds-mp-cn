// The desync check. Covers what decides how the game goes on, and leaves out
//  - what depends on whose view is drawn: sprites, tiles, palettes, HUD, menus, sound;
//  - pointers to functions, which differ between the node and the console build.
#include "katam_int.h"
#include "data.h"
#include "kirby.h"
#include "main.h"
#include "object.h"
#include "task.h"
#include "treasures.h"

const char *const gKatamHashRegionNames[KATAM_HASH_REGIONS] = {
    "random", "input", "kirby0", "kirby1", "kirby2", "kirby3", "rooms", "cpu", "objects",
    "attacks", "tiles", "world",
};
enum { H_RANDOM, H_INPUT, H_KIRBY, H_ROOMS = H_KIRBY + 4, H_CPU, H_OBJECTS, H_ATTACKS, H_TILES, H_WORLD };

static u32 Mix(u32 h, u32 w)
{
    h = (h ^ w) * 0x9E3779B1;
    return h ^ h >> 15;
}

static u32 Words(u32 h, const void *base, u32 from, u32 to)
{
    const u32 *p = (const u32 *)((const u8 *)base + from), *end = (const u32 *)((const u8 *)base + to);

    while (p < end)
        h = Mix(h, *p++);
    return h;
}

// Pointers to data. Every console has the same addresses, but the console build may keep the GBA's
// memory at another place than the node build, so only what they have in common counts.
static u32 Pointers(u32 h, const void *base, u32 from, u32 to)
{
    const u32 *p = (const u32 *)((const u8 *)base + from), *end = (const u32 *)((const u8 *)base + to);

    while (p < end)
        h = Mix(h, *p++ & 0x3FFFF);
    return h;
}

// struct ObjectBase without its sprite.
static u32 Base(u32 h, const struct ObjectBase *b)
{
    h = Mix(h, *(const u32 *)&b->header);
    h = Words(h, b, 0x08, 0x10);
    h = Mix(h, b->sprite.animId << 16 | b->sprite.variant);
    h = Words(h, b, 0x38, 0x54);
    h = Mix(h, b->unk57 << 8 | b->unk56); // 0x54 and 0x55 only shift the sprite
    h = Words(h, b, 0x58, 0x6C);
    return Pointers(h, b, 0x6C, 0x78);
}

static u32 KirbyHash(const struct Kirby *k)
{
    u32 h = Mix(Base(1, &k->base), k->base.counter);

    h = Words(h, k, 0xD0, 0xE8);
    h = Pointers(h, k, 0xE8, 0xEC);
    h = Words(h, k, 0xEC, 0x10C);
    h = Pointers(h, k, 0x10C, 0x118);
    return Words(h, k, 0x118, 0x1A8); // up to the last buttons, which decide the special attacks
}

static u32 RoomHash(u32 h, const struct LevelInfo *l)
{
    h = Words(h, l, 0x00, 0x08);
    h = Mix(h, l->unk8 & ~7); // the low bits stop the scrolling of a background, set in the local view only
    h = Words(h, l, 0x0C, 0x1C); // the camera of this player, simulated on every console
    h = Words(h, l, 0x48, 0xC0);
    h = Pointers(h, l, 0x1E0, 0x1EC);
    h = Mix(h, l->unk1EC);
    h = Mix(h, l->currentRoom << 16 | l->unk5FA);
    return Words(h, l, 0x65C, 0x668);
}

static u32 CpuHash(u32 h, const struct Unk_02038590 *a)
{
    h = Words(h, a, 0x10, 0x14);
    h = Pointers(h, a, 0x14, 0x18);
    h = Words(h, a, 0x18, 0x40);
    h = Pointers(h, a, 0x40, 0x7C); // targets, with their distances
    h = Words(h, a, 0x7C, 0xA8);
    h = Pointers(h, a, 0xA8, 0xAC);
    h = Words(h, a, 0xAC, 0xB4);
    h = Pointers(h, a, 0xB4, 0xB8);
    h = Words(h, a, 0xB8, 0xE4);
    return Words(h, a, 0xE8, 0xF0); // 0xE4 can hold a pointer to a function
}

// More than there can be: 128 of the original, 28 more and the local ones, whose number differs between consoles.
#define ALL_TASKS 256

static u32 ObjectsHash(void)
{
    const struct Task *t = gTaskPtrs[0];
    u32 h = 1, n = 0;

    for (; t != (struct Task *)IWRAM_START && n < ALL_TASKS; t = (struct Task *)(IWRAM_START + t->next), n++) {
        const struct Object *o;

        if (t->main != ObjectMain)
            continue;
        o = TaskGetStructPtr(t);
        h = Base(h, &o->base);
        if (o->type != OBJ_WIND_EFFECT) // there it times the dust that only the local view has
            h = Mix(h, o->base.counter);
        h = Words(h, o, 0x80, 0x8C);
        h = Words(h, o, 0x90, 0xAC);
        h = Pointers(h, o, 0xAC, 0xB4);
    }
    return h;
}

// Attacks and effects: the other tasks that have a place in the world.
static u32 AttacksHash(void)
{
    const struct Task *t = gTaskPtrs[0];
    u32 h = 1, n = 0;

    for (; t != (struct Task *)IWRAM_START && n < ALL_TASKS; t = (struct Task *)(IWRAM_START + t->next), n++) {
        const struct ObjectBase *b;

        if (t->main == ObjectMain || t->dtor != ObjectBaseDestroy || (uintptr_t)t >= KATAM_LOCAL_TASKS)
            continue;
        b = TaskGetStructPtr(t);
        h = Mix(h, *(const u32 *)&b->header);
        if (b->header.kind == 3) {
            const struct EffectObject *e = (const struct EffectObject *)b;

            h = Mix(Mix(h, e->x), e->y);
            // unk4 and unk8 stay out: Kracko's cloud keeps palettes of the local view there.
            h = Mix(h, e->flags << 16 | e->roomId);
            h = Mix(h, (u16)e->unk3C << 16 | (u16)e->unk3E);
            h = Pointers(h, e, 0x44, 0x48);
        } else {
            h = Mix(Mix(h, b->flags), b->unkC);
            h = Mix(h, b->counter);
            h = Words(h, b, 0x38, 0x54);
            h = Mix(h, b->unk56);
            h = Words(h, b, 0x58, 0x6C);
            h = Pointers(h, b, 0x6C, 0x78);
        }
    }
    return h;
}

uint64_t KatamStateHash(uint32_t *regions)
{
    u32 r[KATAM_HASH_REGIONS], h, i;
    u64 total = 0xCBF29CE484222325u;

    r[H_RANDOM] = Mix(Mix(1, gRngVal), gUnk_0203AD40);

    h = Words(1, &gUnk_020382D0.unk8, 0, sizeof gUnk_020382D0.unk8);
    r[H_INPUT] = Mix(h, gKatam.ai_slots);

    for (i = 0; i < 4; i++)
        r[H_KIRBY + i] = KirbyHash(&gKirbys[i]);
    for (h = 1, i = 0; i < 4; i++)
        h = RoomHash(h, &gCurLevelInfo[i]);
    r[H_ROOMS] = Words(h, gUnk_02026D50, 0, 8);
    for (h = 1, i = 0; i < 4; i++)
        h = CpuHash(h, &gUnk_02038590[i]);
    r[H_CPU] = h;
    r[H_OBJECTS] = ObjectsHash();
    r[H_ATTACKS] = AttacksHash();
    r[H_TILES] = Words(1, gUnk_02024ED0, 0, sizeof gUnk_02024ED0 & ~3);

    h = Words(1, gUnk_02028BF0, 0, sizeof gUnk_02028BF0);
    h = Words(h, gUnk_02028C10, 0, sizeof gUnk_02028C10);
    h = Words(h, gVisitedDoors, 0, sizeof gVisitedDoors);
    h = Words(h, &gTreasures, 0, sizeof gTreasures & ~3);
    h = Words(h, gUnk_02023388, 0, 0x100); // what has been taken or destroyed
    h = Words(h, gUnk_02023488, 0, sizeof gUnk_02023488);
    h = Mix(Mix(h, gShadowKirbyEncounters), gMirraEncounters);
    h = Mix(h, gAIKirbyState);
    h = Mix(h, *(const u32 *)&gUnk_03000510);    // which rooms stand still ...
    h = Mix(h, gUnk_03000510.unk4);
    h = Mix(h, !!gInGameInterludeTask << 8 | gUnk_0203AD34); // ... and whether all do
    h = Words(h, gUnk_02023358, 0, 0x30);  // spawned and opened, by room
    h = Words(h, gUnk_02023508, 0, 0x28);  // the rooms in use and what they count
    // 0x100 and 4 only mute the local music, 8 turns the local picture over in the fight against Dark Mind.
    h = Mix(h, (gUnk_0203AD10 & ~0x100) << 16 | (gUnk_0203AD20 & ~12));
    h = Mix(h, gNumHumanPlayers << 16 | gNumKirbys);
    r[H_WORLD] = Mix(h, gUnk_020229D4);

    for (i = 0; i < KATAM_HASH_REGIONS; i++) {
        total = (total ^ r[i]) * 0x100000001B3u;
        total ^= total >> 29;
        if (regions)
            regions[i] = r[i];
    }
    return total;
}

// See ppu_wide_game.h.
#include <string.h>

#include "global.h"
#include "main.h"
#include "data.h"
#include "bg.h"
#include "sprite.h"
#include "kirby.h"
#include "object.h"
#include "hud.h"
#include "task.h"
#include "constants/kirby.h"
#include "port/port.h"
#include "port/backend.h"
#include "gba/gba.h"

#include "core/wide_rect.h"
#include "ppu_port.h"
#include "ppu_wide.h"
#include "ppu_wide_game.h"
#include "ppu_wide_around.h"
#include "ppu_wide_screens.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROW_CELLS 32
#define SCREEN_W 240
#define SCREEN_H 160
// The border of a room that the game's camera never shows.
#define EDGE_LEFT 8
#define EDGE_TOP 8
#define EDGE_RIGHT 8
#define EDGE_BOTTOM 40
// The last fight, high in the sky: the room goes round and round, and background 0 is in front of it, for the
// letters at the end of the game.
#define SKY_ROOM 919
#define SKY_ROUND 40 // tiles
// The display and the arrows keep this distance from the left, the right and the top: one tile. At the
// bottom there is none: the picture of the ability slides out of the edge.
#define MARGIN 8

_Static_assert(PORT_VIEW_W == PPU_WIDE_W && PORT_VIEW_H == PPU_WIDE_H, "one size for the picture and the game");

// All of this starts as zero, which keeps the large buffers out of the program file.
#define CACHE_LINE __attribute__((aligned(32)))
static CACHE_LINE uint16_t sPixels[PPU_WIDE_W * PPU_WIDE_H];
static struct {
    bool on;
    WidePicture picture;
    PpuWideDraw *draw;
    WideStats stats;
    bool8 now;  // the picture is wide
    bool8 room; // and shows a room
    bool8 playing; // the last drawn frame, wide or not, was one of a room
} sWide;

static CACHE_LINE PpuWideScene sScene;
bool gWideTestWorldOnly, gWideTestDisplayOnly;
static CACHE_LINE u64 sFrameMemory[PPU_WIDE_FRAME_MAX / 8], sWorkMemory[PPU_WIDE_WORK_MAX / 8];

// ---- Gliding ----------------------------------------------------------------------------------

// A rollback can put the Kirby of another player somewhere else at once. Then he is drawn at the
// old place, and from there glides to the real one. Only the picture knows of it.
#define GLIDE_FRAMES 8
#define GLIDE_MOST 48 // pixels; a longer way is a door, a respawn and the like

static struct {
    bool on, known;
    bool active;     // somebody is drawn away from his place
    u32 frame;       // the one drawn last, as counted by the game
    struct Glide {
        int x, y;    // in that frame, in the room
        u16 room;
        bool8 there; // can be seen, and nothing moves him about
        int dx, dy;  // from his place to where he was drawn when he was corrected
        int age;     // frames since then
    } k[4];
} sGlide;
#ifdef PPU_WIDE_TEST
int gWideTestGlideFrames = GLIDE_FRAMES;
#undef GLIDE_FRAMES
#define GLIDE_FRAMES gWideTestGlideFrames
#endif

static uintptr_t StructOf(const struct Task *t)
{
    return t->flags & TASK_USE_EWRAM ? GBA_EWRAM_BASE + t->structOffset * 4u : GBA_IWRAM_BASE + t->structOffset;
}

// ---- The game's sprites ----------------------------------------------------------------------

struct Note {
    const struct Sprite *at;
    struct Sprite sprite;  // as it was when the game displayed it
    s16 off_x, off_y;      // subtracted from the position
    bool8 clipped;         // by sub_081564D8, which drops single parts
    u32 object;            // the memory of the task that displayed it
};
#define NOTES 200
static struct {
    struct Note note[NOTES];
    int count;
    int kept;       // the first ones are from the frame that the game keeps on the screen
    bool8 keeping;
    bool8 finished; // the next sprite belongs to a new frame
    bool8 overflow;
    u32 frame;      // PortFrameNumber() when it was finished
} sNotes;

// While the screen fades out for a menu, the world stands still: the game keeps its sprites at
// the end of OAM and puts new ones at the start.
#define SPRITES_KEPT 0x800

static void NotesBegin(void)
{
    if (!(gMainFlags & SPRITES_KEPT))
        sNotes.keeping = FALSE;
    if (!sNotes.keeping)
        sNotes.kept = 0;
    sNotes.count = sNotes.kept;
    sNotes.finished = sNotes.overflow = FALSE;
}

// After the frame's sprites have gone to OAM. Does nothing the second time in a frame.
static void NotesEnd(void)
{
    if (sNotes.finished && sNotes.frame != PortFrameNumber())
        NotesBegin(); // a frame without a single sprite
    if (!(gMainFlags & SPRITES_KEPT)) {
        sNotes.keeping = FALSE;
        sNotes.kept = 0;
    } else if (!sNotes.keeping) {
        sNotes.keeping = TRUE;
        sNotes.kept = sNotes.count;
    }
}

void GameDisplaySprite(struct Sprite *);
void Game_sub_081564D8(struct Sprite *);

static void FillNote(struct Note *n, const struct Sprite *s, bool8 clipped)
{
    n->at = s;
    n->sprite = *s;
    n->off_x = s->unk8 & 0x20000 ? gUnk_030023F4.unk0 : 0;
    n->off_y = s->unk8 & 0x20000 ? gUnk_030023F4.unk2 : 0;
    n->clipped = clipped;
    n->object = gCurTask ? (u32)StructOf(gCurTask) : 0;
}

static void NoteSprite(const struct Sprite *s, bool8 clipped)
{
    if (sNotes.finished)
        NotesBegin();
    if (s->unk4 == ~0u)
        return;
    if (sNotes.count == NOTES) {
        sNotes.overflow = TRUE;
        return;
    }
    FillNote(&sNotes.note[sNotes.count++], s, clipped);
}

// Noted with the wide view off as well: while the game stands still it keeps sprites from earlier frames.
void DisplaySprite(struct Sprite *s)
{
    NoteSprite(s, FALSE);
    GameDisplaySprite(s);
}

void sub_081564D8(struct Sprite *s)
{
    NoteSprite(s, TRUE);
    Game_sub_081564D8(s);
}

// ---- Reading ROM -----------------------------------------------------------------------------

static bool32 InRom(const void *p, u32 bytes)
{
    uintptr_t a = (uintptr_t)p;

    return a >= GBA_ROM_BASE && a < GBA_ROM_BASE + 0x1000000 && bytes <= GBA_ROM_BASE + 0x1000000 - a && !(a & 1);
}

static bool32 InMemory(const void *p, u32 bytes)
{
    uintptr_t a = (uintptr_t)p;

    return InRom(p, bytes)
        || (a >= GBA_EWRAM_BASE && a < GBA_EWRAM_BASE + GBA_EWRAM_SIZE && bytes <= GBA_EWRAM_BASE + GBA_EWRAM_SIZE - a && !(a & 1));
}

// The current picture of a sprite: its size, and the list of its parts.
static const struct SpriteAttributes_Full *FrameOf(const struct Sprite *s, const u16 **parts)
{
    const struct SpriteTables *t = gSpriteTables;
    u32 index = s->unk4, size = index >> 28 ? sizeof(struct SpriteAttributes_Full) : sizeof(struct SpriteAttributes_Sub);
    const u8 *a;
    const struct SpriteAttributes_Sub *f;

    if (!InMemory(t, sizeof *t) || !InRom(&t->attrs[s->animId], 4) || !InRom(&t->oamData[s->animId], 4))
        return NULL;
    // The game indexes with the whole number, bit 28 included; on 32-bit pointers that wraps.
    a = (const u8 *)(uintptr_t)((u32)(uintptr_t)t->attrs[s->animId].sub + index * size);
    f = (const void *)a;
    if (!InRom(a, size) || f->numSubframes > 64)
        return NULL;
    *parts = (const u16 *)t->oamData[s->animId] + 3 * (f->bitfield & 0x3FFF);
    if (!InRom(*parts, 6 * f->numSubframes))
        return NULL;
    return (const void *)a;
}

static u8 *ArenaTake(u32 bytes)
{
    u8 *p = (u8 *)sScene.arena + sScene.arena_used;

    if (bytes > PPU_WIDE_ARENA - sScene.arena_used)
        return NULL;
    sScene.arena_used += bytes;
    return p;
}

// Tiles of a frame that lists them one by one.
static const u8 *ListedTiles(const struct SpriteAttributes_Full *f, u16 *count)
{
    const struct SpriteTables *t = gSpriteTables;
    const s32 *list = t->unk18 + (f->unkC & 0xFFFFFF);
    u32 n = f->unkC >> 24, i, size;
    const u8 *from;
    u8 *to;

    if (!n || !InRom(list, 4 * n))
        return NULL;
    size = list[0] >= 0 ? 0x20 : 0x40;
    from = list[0] >= 0 ? t->tiles4bpp : t->tiles8bpp;
    to = ArenaTake(n * size);
    if (!to)
        return NULL;
    for (i = 0; i < n; i++) {
        const u8 *p = from + list[i] * (s32)size;

        if (!InRom(p, size))
            return NULL;
        memcpy(to + i * size, p, size);
    }
    *count = n * size / 0x20;
    return to;
}

// Tiles that the animation loaded last before the frame it shows now.
static const u8 *LoadedTiles(u16 anim, u8 variant, u16 cursor, u16 *count)
{
    static const u8 words[] = { 0, 3, 3, 2, 1, 2, 3, 2, 3, 2, 4, 2, 2 }; // by command number
    const struct SpriteTables *t = gSpriteTables;
    const union AnimCmd *variants;
    const s32 *w, *found = NULL;
    const u8 *p;
    u32 at = 0, size;

    if (!InRom(&t->anims[anim], 4) || !InRom(variants = t->anims[anim], 4 * variant + 4))
        return NULL;
    w = variants[variant].words;
    if (!InRom(w, 4 * cursor + 12)) // with the rest of the last command
        return NULL;
    while (at < cursor) {
        s32 id = w[at];

        if (id >= 0) {
            at += 2;
        } else {
            if (id < -12)
                return NULL;
            if (id == -1)
                found = w + at;
            at += words[-id];
        }
    }
    if (!found)
        return NULL;
    size = found[1] < 0 ? 0x40 : 0x20;
    p = found[1] < 0 ? (const u8 *)t->tiles8bpp + 0x40 * found[1] : (const u8 *)t->tiles4bpp + 0x20 * found[1];
    size *= found[2];
    if (!InRom(p, size) || size > 0x8000)
        return NULL;
    *count = size / 0x20;
    return p;
}

// ---- Sprites into the scene ------------------------------------------------------------------

enum { TROUBLE_NOTES = 1, TROUBLE_FRAME, TROUBLE_OAM, TROUBLE_ROOM, TROUBLE_FAR, TROUBLE_FULL };
enum { TILES_VRAM, TILES_ROM };

struct Placed {
    const struct SpriteAttributes_Full *frame;
    const u16 *parts;
    s32 x, y, w, h;
    bool8 flip_x, flip_y, seen; // seen: the original displays it
    u16 a0, a1, a2;
};

static bool32 Place(const struct Note *n, struct Placed *p)
{
    const struct Sprite *s = &n->sprite;
    const struct SpriteAttributes_Sub *f;

    p->frame = FrameOf(s, &p->parts);
    if (!p->frame)
        return FALSE;
    f = &p->frame->sub;
    p->x = s->x - n->off_x;
    p->y = s->y - n->off_y;
    p->w = f->width;
    p->h = f->height;
    p->flip_x = p->flip_y = FALSE;
    p->a0 = (s->unk8 & 0x180) * 8;
    p->a1 = 0;
    if (s->unk8 & 0x20) {
        p->a0 |= 0x100;
        p->a1 = (s->unk8 & 0x1F) << 9;
        if (s->unk8 & 0x40) {
            p->x -= p->w >> 1;
            p->y -= p->h >> 1;
            p->w <<= 1;
            p->h <<= 1;
            p->a0 |= 0x200;
        }
    } else {
        p->y -= s->unk8 & 0x800 ? p->h - f->offsetY : f->offsetY;
        p->x -= s->unk8 & 0x400 ? p->w - f->offsetX : f->offsetX;
        p->flip_y = (s->unk8 >> 11 & 1) != f->bitfield >> 15;
        p->flip_x = ((s->unk8 >> 10) ^ (f->bitfield >> 14)) & 1;
    }
    p->a2 = s->palId << 12 | (s->unk8 & 0x3000) >> 2;
    p->seen = !p->w || (p->x + p->w >= 0 && p->x <= SCREEN_W && p->y + p->h >= 0 && p->y <= SCREEN_H);
    return TRUE;
}

// What the original put into OAM so far, to compare with.
// Compares the notes with OAM. When all 128 entries are in use, the game has left out what it displayed last.
struct OamCheck { const u16 *oam; int at; bool8 wrong, display, full; };

static struct OamCheck CheckOam(const u16 *oam)
{
    struct OamCheck c = { oam, 0, FALSE, FALSE, TRUE };
    int i;

    for (i = 127; i >= 0 && c.full; i--)
        c.full = (oam[i * 4] & 0x300) != 0x200;
    return c;
}

static void CheckGap(struct OamCheck *c, int to) // unused entries
{
    for (; c->at < to && c->at < 128; c->at++)
        if ((c->oam[c->at * 4] & 0x300) != 0x200)
            c->wrong = TRUE;
}

static const u8 kSize[12][2] = { // [shape * 4 + size]
    { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 }, { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 },
    { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 },
};

// ---- Off-screen arrows -----------------------------------------------------------------------

enum { ARROW_RIGHT, ARROW_LEFT, ARROW_UP_RIGHT, ARROW_UP_LEFT, ARROW_UP, ARROW_DOWN, ARROW_DOWN_RIGHT, ARROW_DOWN_LEFT };

// DrawHudOtherKirbys() for a larger screen. kx, ky: the Kirby on it. nth: 1 to 3, which Kirby.
// Returns FALSE if that Kirby is in the picture.
static bool32 Arrow(s32 kx, s32 ky, int nth, struct Sprite *s, int w, int h)
{
    int off = ((const u8 *)0x0834BD80)[nth];

    if (abs(kx - w / 2) <= w / 2 + 15 && abs(ky - h / 2) <= h / 2 + 15)
        return FALSE;
    // The original's rules for a screen without the margin.
    kx -= MARGIN, ky -= MARGIN;
    w -= 2 * MARGIN, h -= MARGIN;
    s->x = kx < 6 ? 6 : kx > w - 8 ? w - 8 : kx;
    s->y = ky < 10 ? 10 : ky > h - 20 ? h - 20 : ky;
    if (s->x <= 21 || s->x > w - 24) {
        bool32 left = s->x <= 21;

        if (s->y <= 25) {
            s->variant = left ? ARROW_UP_LEFT : ARROW_UP_RIGHT;
            if (s->y < off + 10)
                s->y = off + 10;
        } else if (s->y > h - 36) {
            s->variant = left ? ARROW_DOWN_LEFT : ARROW_DOWN_RIGHT;
            if (s->y > h - 20 - off)
                s->y = h - 20 - off;
        } else {
            s->variant = left ? ARROW_LEFT : ARROW_RIGHT;
        }
        s->x += left ? off : -off;
    } else if (s->y <= 25) {
        s->variant = ARROW_UP;
        s->y += off;
    } else {
        s->variant = ARROW_DOWN;
        s->y -= off;
    }
    s->x += MARGIN;
    s->y += MARGIN;
    return TRUE;
}

// ---- Gliding, continued -----------------------------------------------------------------------

static bool32 GameMemory(uintptr_t a, u32 bytes)
{
    return !(a & 3) && ((a >= GBA_EWRAM_BASE && a <= GBA_EWRAM_BASE + GBA_EWRAM_SIZE - bytes)
                     || (a >= GBA_IWRAM_BASE && a <= GBA_IWRAM_BASE + GBA_IWRAM_SIZE - bytes));
}

static bool32 Near(const struct ObjectBase *a, const struct ObjectBase *b)
{
    return abs(a->x - b->x) < 0x2800 && abs(a->y - b->y) < 0x2800;
}

// Something has hold of him: the game puts him where that thing is.
static bool32 Held(const struct Kirby *k)
{
    const struct ObjectBase *by = (const void *)k->base.unk6C;

    return GameMemory((uintptr_t)by, sizeof *by) && by->x == k->base.x && Near(by, &k->base);
}

// He rides a warp star or a goal star.
static bool32 Rides(const struct Kirby *k)
{
    const struct Task *t = gTaskPtrs[0];
    int n;

    for (n = 0; n < 200 && GameMemory((uintptr_t)t, sizeof *t); n++) {
        const struct Object *o = (const void *)StructOf(t);

        if (GameMemory((uintptr_t)o, sizeof *o) && o->base.header.kind == 1 && (o->type == 0x84 || o->type == 0x85)
         && (const void *)o->base.unk6C == k && Near(&o->base, &k->base))
            return TRUE;
        if (!t->next)
            break;
        t = (const void *)(uintptr_t)(GBA_IWRAM_BASE + t->next);
    }
    return FALSE;
}

static void GlideLook(struct Glide *g, int i)
{
    const struct Kirby *k = &gKirbys[i];

    g->there = i < gNumKirbys && i != gLocalPlayerId && !(k->base.flags & 0x400) && k->hp > 0 && !Held(k);
    g->x = k->base.x >> 8;
    g->y = k->base.y >> 8;
    g->room = k->base.roomId;
}

static int Glided(int d, int age)
{
    int n = GLIDE_FRAMES, left = n - age;

    return left <= 0 ? 0 : (abs(d) * left * 2 + n) / (2 * n) * (d < 0 ? -1 : 1);
}

void PpuGlideOffset(int kirby, int *dx, int *dy)
{
    const struct Glide *g = &sGlide.k[kirby & 3];

    *dx = sGlide.active ? Glided(g->dx, g->age) : 0;
    *dy = sGlide.active ? Glided(g->dy, g->age) : 0;
}

// The frame drawn last has been simulated again.
static void GlideCorrect(void)
{
    bool active = false;
    int i;

    for (i = 0; i < 4; i++) {
        struct Glide *g = &sGlide.k[i], was = *g;
        int dx, dy;

        PpuGlideOffset(i, &dx, &dy);
        GlideLook(g, i);
        if (!was.there || !g->there || was.room != g->room) {
            g->dx = g->dy = 0;
        } else if (was.x != g->x || was.y != g->y) {
            g->dx = was.x + dx - g->x;
            g->dy = was.y + dy - g->y;
            g->age = 0;
            if (g->dx * g->dx + g->dy * g->dy > GLIDE_MOST * GLIDE_MOST || Rides(&gKirbys[i]))
                g->dx = g->dy = 0;
        }
        active |= g->age < GLIDE_FRAMES && (g->dx || g->dy);
    }
    sGlide.active = active;
}

// Before a frame is drawn.
static void GlideDraw(void)
{
    u32 now = PortFrameNumber(), passed = now - sGlide.frame;
    bool active = false;
    int i;

    if (!sGlide.on)
        return;
    if (sGlide.known && !passed) {
        GlideCorrect();
        return;
    }
    for (i = 0; i < 4; i++) {
        struct Glide *g = &sGlide.k[i], was = *g;

        GlideLook(g, i);
        if (!sGlide.known || passed > (u32)GLIDE_FRAMES || !g->there || was.room != g->room
         || abs(g->x - was.x) > GLIDE_MOST || abs(g->y - was.y) > GLIDE_MOST)
            g->dx = g->dy = 0;
        else
            g->age += passed;
        active |= g->age < GLIDE_FRAMES && (g->dx || g->dy);
    }
    sGlide.active = active;
    sGlide.frame = now;
    sGlide.known = true;
}

void PpuGlideSet(bool on)
{
    if (on != sGlide.on)
        sGlide.known = sGlide.active = false;
    sGlide.on = on;
}

// Whose sprite is it: a part of a Kirby, or of an object that he has made and that is near him, such
// as what he holds, his weapon or the star that he spits out? -1: nobody's.
static int Owner(const struct Note *n)
{
    uintptr_t at = (uintptr_t)n->at, o = n->object;
    int i, depth;

    for (i = 0; i < 4; i++)
        if (at >= (uintptr_t)&gKirbys[i] && at < (uintptr_t)&gKirbys[i + 1])
            return i;
    if (at < o || at - o > 0x400)
        return -1;
    for (depth = 0; depth < 4 && GameMemory(o, sizeof(struct ObjectBase)); depth++) {
        bool32 effect = ((const struct ObjectHeader *)o)->kind == 3;
        uintptr_t parent = effect ? (uintptr_t)((const struct EffectObject *)o)->parent : (uintptr_t)((const struct ObjectBase *)o)->parent;

        for (i = 0; i < 4; i++)
            if (parent == (uintptr_t)&gKirbys[i]) {
                const s32 *place = effect ? &((const struct EffectObject *)o)->x : &((const struct ObjectBase *)o)->x;

                return abs(place[0] - gKirbys[i].base.x) < 0x4000 && abs(place[1] - gKirbys[i].base.y) < 0x4000 ? i : -1;
            }
        o = parent;
    }
    return -1;
}

static void GlideNote(const struct Note *n, int *dx, int *dy)
{
    int i = sGlide.active ? Owner(n) : -1, x, y;

    if (i < 0)
        return;
    PpuGlideOffset(i, &x, &y);
    *dx += x;
    *dy += y;
}

// ---- The scene -------------------------------------------------------------------------------

struct View {
    const PpuCapture *c;
    const struct LevelInfo *level;
    const struct GameplayHud *hud;
    int cam_x, cam_y, x, y;     // corner of the original and of the wide view in the room
    int left, top;              // of the original view in the wide one
    int w, h;                   // of the wide one
    int least_x, most_x, least_y, most_y; // where the wide one can be
    bool8 sky;                  // SKY_ROOM
    bool8 letters;              // the front layer is background 0
    bool8 held_x, held_y;       // it is at an end of the room, wherever the camera goes
};

// ---- Around the room --------------------------------------------------------------------------

// What the picture shows beyond the edges of a room that is smaller. The room's own tiles go on there, in
// blocks of 2 * 2 as the game builds its rooms: next to a block comes what is next to the same block
// somewhere else in the room. Where there is no such place the block itself is repeated. Open space at the
// sides is mirrored.
#define AROUND 6       // blocks on each side and above
#define AROUND_W 160   // the largest rooms that need it, in blocks
#define AROUND_H 128
#define ROOM_BLOCKS 1950
#define NONE 0xFFFF
#define TURNED 0x8000  // the mirror image of a block
typedef struct { u16 cell[4]; } Block;
static struct {
    const u16 *map;
    const u8 *kind;
    int room, w, h;    // blocks
    // For every block of the room the next one that looks the same. The first of them stands for all.
    u16 next[ROOM_BLOCKS], last[ROOM_BLOCKS], other[ROOM_BLOCKS], first[512];
    u8 x[ROOM_BLOCKS], y[ROOM_BLOCKS];
    bool8 blank[ROOM_BLOCKS], solid[ROOM_BLOCKS];
    Block block[ROOM_BLOCKS]; // as they were when the room was entered
    u16 look[AROUND + AROUND_H][AROUND + AROUND_W + AROUND]; // the block at each place, in the room and around it
} sAround;
#define LOOK(x, y) sAround.look[AROUND + (y)][AROUND + (x)]

static bool32 Within(int x, int y) { return x >= 0 && x < sAround.w && y >= 0 && y < sAround.h; }
static bool32 Solid(int x, int y) { return sAround.solid[y * sAround.w + x]; }

static Block BlockOf(int look)
{
    const Block *b = &sAround.block[look & ~TURNED];
    Block turned = { { b->cell[1] ^ 0x400, b->cell[0] ^ 0x400, b->cell[3] ^ 0x400, b->cell[2] ^ 0x400 } };

    return look & TURNED ? turned : *b;
}

static u16 CellAround(int x, int y) // in tiles
{
    int look = LOOK(x >> 1, y >> 1), turn = look >> 15;

    return sAround.block[look & ~TURNED].cell[(y & 1) * 2 + ((x & 1) ^ turn)] ^ turn << 10;
}

// What stands for blocks that look like this, or NONE. from: the first of those with the same key.
static int LooksLike(const Block *b, u16 **from)
{
    int at;

    *from = &sAround.first[((b->cell[0] * 31u + b->cell[1]) * 31 + b->cell[2] * 7 + b->cell[3]) * 0x9E3779B1u >> 23];
    for (at = **from; at != NONE; at = sAround.other[at])
        if (!memcmp(&sAround.block[at], b, sizeof *b))
            break;
    return at;
}

// Is there a place in the room with block look, and block to next to it?
static bool32 SeenTogether(int look, int to, int dx, int dy)
{
    int at, n = 0;

    if (look & TURNED)
        return FALSE;
    for (at = look; at != NONE && n < 24; at = sAround.next[at], n++) {
        int x = sAround.x[at] + dx, y = sAround.y[at] + dy;

        if (Within(x, y) && LOOK(x, y) == to)
            return TRUE;
    }
    return FALSE;
}

// The block at x, y, which follows the one at x - dx, y - dy. The one before it in the same row or column of
// new blocks is at x - px, y - py.
static u16 Follow(int x, int y, int dx, int dy, int px, int py, bool32 solid, bool32 before)
{
    int from = LOOK(x - dx, y - dy), best = from, last = before ? LOOK(x - px, y - py) : from, near = NONE;
    int at, n = 0, most, score;

    if (sAround.blank[from & ~TURNED])
        return from;
    // Repeating it is always possible, and best next to another repeated one.
    most = !before || LOOK(x - dx - px, y - dy - py) == last ? 4 : SeenTogether(last, best, px, py) ? 3 : 0;
    if (!SeenTogether(from, from, dx, dy))
        most -= 2;
    if (from & TURNED)
        return from;
    if (Within(x - dx + px, y - dy + py))
        near = LOOK(x - dx + px, y - dy + py);
    for (at = from; at != NONE && n < 48; at = sAround.next[at], n++) {
        int cx = sAround.x[at], cy = sAround.y[at], tx = cx + dx, ty = cy + dy, there;

        // The lowest two rows are never on the screen.
        if (!Within(tx, ty) || ty >= sAround.h - 2 || Solid(tx, ty) != solid)
            continue;
        if (solid && (!Within(tx + dx, ty + dy) || !Solid(tx + dx, ty + dy)))
            continue;
        score = 4 + ((x * 5 + y * 3 + n) & 1);
        if (near != NONE && Within(cx + px, cy + py) && LOOK(cx + px, cy + py) == near)
            score += 2;
        if (score <= most)
            continue;
        there = LOOK(tx, ty);
        if (before && !SeenTogether(last, there, px, py))
            continue;
        most = score;
        best = there;
    }
    return best;
}

static u16 Mirrored(u16 look)
{
    Block b = BlockOf(look ^ TURNED);
    u16 *from;
    int same = LooksLike(&b, &from);

    return same != NONE ? same : look ^ TURNED;
}

static void BuildAround(const struct LevelInfo *l, const u16 *map, int w, int h)
{
    int x, y, d, side, i;

    sAround.map = map;
    sAround.kind = gUnk_02024ED0[l->unk65E & 3];
    sAround.room = l->currentRoom;
    sAround.w = w;
    sAround.h = h;
    memset(sAround.first, 0xFF, sizeof sAround.first);
    for (i = y = 0; y < h; y++)
        for (x = 0; x < w; x++, i++) {
            const u16 *m = map + (y * w * 2 + x) * 2;
            Block b = { { m[0], m[1], m[w * 2], m[w * 2 + 1] } };
            u16 *from;
            int look;

            sAround.block[i] = b;
            sAround.x[i] = x;
            sAround.y[i] = y;
            sAround.solid[i] = (gCollisionAttributes[sAround.kind[i]] & 0x200) != 0;
            sAround.blank[i] = !((b.cell[0] | b.cell[1] | b.cell[2] | b.cell[3]) & 0x3FF);
            sAround.next[i] = NONE;
            look = LooksLike(&b, &from);
            if (look == NONE) {
                look = i;
                sAround.other[i] = *from;
                *from = i;
            } else {
                sAround.next[sAround.last[look]] = i;
            }
            sAround.last[look] = i;
            LOOK(x, y) = look;
        }
    for (side = 0; side < 2; side++) {
        int out = side ? 1 : -1, edge = side ? w - 1 : 0;

        for (d = 1; d <= AROUND; d++) {
            bool32 before = FALSE;

            for (y = 0; y < h; y++) {
                u16 *b = &LOOK(edge + out * d, y);

                if (Solid(edge, y)) {
                    *b = Follow(edge + out * d, y, out, 0, 0, 1, TRUE, before);
                    before = TRUE;
                    continue;
                }
                before = FALSE;
                // Up to the next wall and back again.
                for (i = 1; i < AROUND && i < w && !Solid(edge - out * i, y); i++)
                    ;
                x = (d - 1) % (2 * i);
                *b = LOOK(edge - out * (x < i ? x : 2 * i - 1 - x), y);
                if (x < i)
                    *b = Mirrored(*b);
            }
        }
    }
    for (d = 1; d <= AROUND; d++) {
        bool32 before = FALSE, was = FALSE;

        for (x = -AROUND; x < w + AROUND; x++) {
            bool32 solid = Solid(x < 0 ? 0 : x >= w ? w - 1 : x, 0);

            LOOK(x, -d) = Follow(x, -d, 0, -1, 1, 0, solid, before && solid == was);
            before = TRUE;
            was = solid;
        }
    }
}

static bool32 OfKirby(const struct Sprite *s, int *slot)
{
    uintptr_t d = (uintptr_t)s - (uintptr_t)gKirbys;

    if ((uintptr_t)s < (uintptr_t)gKirbys || d >= 4 * sizeof(struct Kirby))
        return FALSE;
    *slot = d / sizeof(struct Kirby);
    return TRUE;
}

// ---- Behind the walls -------------------------------------------------------------------------

// Around a small room stands solid ground. An object that leaves the room goes behind it, as it goes behind the edge
// of the screen in the original: it gets tiles of its own, without the pixels where the ground has some.
#ifdef PPU_WIDE_TEST
extern int gWideTestWalls; // 0: nothing is cut, 1: as it should be, 2: what would be cut is left out
#endif
static struct {
    bool8 there;        // there can be such ground in this picture
    bool8 cut;          // the sprite that is being added goes behind it
    int x, y;           // the room's tile in the picture's first cell
    int x0, y0, x1;     // nothing of it lies between these, in pixels of the picture
} sWalls;

static u32 FlipNibbles(u32 w)
{
    w = __builtin_bswap32(w);
    return (w >> 4 & 0x0F0F0F0F) | (w & 0x0F0F0F0F) << 4;
}

static bool32 WallCell(int col, int row)
{
    return col >= 0 && row >= 0 && col < PPU_WIDE_COLS && row < PPU_WIDE_ROWS && PpuWideAroundSolid(sWalls.x + col, sWalls.y + row);
}

// Which pixels of a cell's line have a colour: 15 for each that has, the left one in the lowest bits.
static u32 WallLine(int col, int row, int line)
{
    u32 e = sScene.room.cell[row][col], cnt = sScene.io[7], w;
    const u8 *chars = sScene.vram + (cnt >> 2 & 3) * 0x4000;

    if (e & 0x800)
        line = 7 - line;
    if (cnt & 0x80) {
        const u8 *p = chars + (e & 0x3FF) * 64 + line * 8;
        int i;

        if (p + 8 > sScene.vram + 0x18000)
            return 0;
        for (w = 0, i = 0; i < 8; i++)
            w |= (u32)(p[i] != 0) << i * 4;
    } else {
        w = *(const u32 *)(const void *)(chars + (e & 0x3FF) * 32 + line * 4);
        w = (w | w >> 1 | w >> 2 | w >> 3) & 0x11111111;
    }
    w *= 15;
    return e & 0x400 ? FlipNibbles(w) : w;
}

// One tile, whose left upper corner is at x, y in the picture. Returns whether something of it is left.
static bool32 CutTile(u32 *tile, bool32 flip_x, bool32 flip_y, int x, int y)
{
    int col, row, fine, line, i;
    bool32 wall[2][2], any = FALSE;
    u32 left = 0;

    x += sScene.room.fine_x;
    y += sScene.room.fine_y;
    col = x >> 3;
    row = y >> 3;
    fine = (x & 7) * 4;
    for (i = 0; i < 4; i++)
        any |= wall[i >> 1][i & 1] = (!(i & 1) || fine) && (!(i >> 1) || (y & 7)) && WallCell(col + (i & 1), row + (i >> 1));
    for (line = 0; line < 8; line++) {
        int at = (y & 7) + line, down = at >> 3;
        u32 mask = 0;

        if (any && wall[down][0])
            mask = WallLine(col, row + down, at & 7) >> fine;
        if (any && wall[down][1])
            mask |= WallLine(col + 1, row + down, at & 7) << (32 - fine);
        if (mask && flip_x)
            mask = FlipNibbles(mask);
        left |= tile[flip_y ? 7 - line : line] &= ~mask;
    }
    return left != 0;
}

// Takes from a sprite of the scene what is behind a wall. FALSE: nothing is left of it.
static bool32 CutSprite(PpuWideSprite *o, int w, int h)
{
    int right = o->x + w, low = o->y + h, col, row, x, y;
    u32 first = o->a2 & 0x3FF, count = w * h / 64, used = sScene.arena_used, *tiles;
    bool32 any = FALSE, left = FALSE, flip_x = o->a1 >> 12 & 1, flip_y = o->a1 >> 13 & 1;

#ifdef PPU_WIDE_TEST
    if (gWideTestWalls != 1)
        return gWideTestWalls == 0;
#endif
    if (o->x >= sWalls.x0 && right <= sWalls.x1 && o->y >= sWalls.y0)
        return TRUE;
    for (row = (o->y + sScene.room.fine_y) >> 3; row <= (low - 1 + sScene.room.fine_y) >> 3 && !any; row++)
        for (col = (o->x + sScene.room.fine_x) >> 3; col <= (right - 1 + sScene.room.fine_x) >> 3 && !any; col++)
            any = WallCell(col, row);
    // In rooms no sprite is turned or has 256 colours.
    if (!any || o->a0 & 0x2100 || first + count > o->tile_count)
        return TRUE;
    tiles = (u32 *)(void *)ArenaTake(count * 32);
    if (!tiles)
        return TRUE;
    memcpy(tiles, o->tiles + first * 32, count * 32);
    for (y = 0; y < h; y += 8)
        for (x = 0; x < w; x += 8)
            left |= CutTile(tiles + ((flip_y ? h - 8 - y : y) / 8 * (w / 8) + (flip_x ? w - 8 - x : x) / 8) * 8,
                            flip_x, flip_y, o->x + x, o->y + y);
    if (!left) {
        sScene.arena_used = used;
        return FALSE;
    }
    o->tiles = (const u8 *)tiles;
    o->tile_count = count;
    o->a2 &= ~0x3FF;
    return TRUE;
}

// Kirbys never go behind a wall, nor does what belongs to their picture, nor the star that one rides.
static bool32 StaysInFront(const struct Note *n)
{
    const struct EffectObject *e = (const void *)(uintptr_t)n->object;
    const struct Object *o = (const void *)(uintptr_t)n->object;
    int i, slot;

    if (OfKirby(n->at, &slot))
        return TRUE;
    if (!GameMemory(n->object, sizeof *o))
        return FALSE;
    if (e->header.kind == 3) {
        i = Owner(n);
        return i >= 0 && abs(e->x - gKirbys[i].base.x) <= 0x800 && abs(e->y - gKirbys[i].base.y) <= 0x800;
    }
    if (o->base.header.kind == 1 && (o->type == 0x84 || o->type == 0x85))
        for (i = 0; i < 4; i++)
            if ((const void *)o->base.unk6C == &gKirbys[i] && Near(&o->base, &gKirbys[i].base))
                return TRUE;
    return FALSE;
}

// Adds the parts of a sprite, moved by dx and dy. tiles: NULL takes them from VRAM. check: may be
// NULL. Returns a TROUBLE number.
static int AddSprite(const struct Note *n, const struct Placed *p, int dx, int dy, const u8 *tiles, u16 count,
                     struct OamCheck *check)
{
    const u16 *part = p->parts;
    u32 i, first = (n->sprite.tilesVram - 0x06010000u) >> 5;

    for (i = 0; i < p->frame->sub.numSubframes; i++, part += 3) {
        u16 a0 = part[0] & 0xFE00, a1 = part[1] & 0xFE00, a2 = part[2];
        s32 x = part[1] & 0x1FF, y = part[0] & 0xFF;
        u32 shape = a0 >> 14 << 2 | a1 >> 14;
        PpuWideSprite *out;

        if (shape >= 12)
            return TROUBLE_FRAME;
        if (n->clipped || !p->w) {
            // Offsets from a middle point: signed.
            if (x >= 0x100)
                x -= 0x200;
            if (y >= 0x80)
                y -= 0x100;
        }
        if (p->flip_y) {
            a1 ^= 0x2000;
            y = p->h - kSize[shape][1] - y;
        }
        if (p->flip_x) {
            a1 ^= 0x1000;
            x = p->w - kSize[shape][0] - x;
        }
        x += p->x;
        y += p->y;
        a0 |= p->a0;
        a1 |= p->a1;
        a2 |= p->a2;
        if (a0 & 0x2000)
            a2 += a2 & 0x3FF;
        if (check && p->seen && check->at < 128
         && (!n->clipped || (y + kSize[shape][1] >= 0 && y <= SCREEN_H && x + kSize[shape][0] >= 0 && x <= SCREEN_W))) {
            const u16 *o = check->oam + check->at * 4;
            bool32 same = o[0] == (u16)(a0 + (y & 0xFF)) && o[1] == (u16)(a1 + (x & 0x1FF)) && o[2] == (u16)(a2 + first);

            if (check->display && (same || !check->full))
                sWide.stats.display_oam[check->at >> 5] |= 1u << (check->at & 31);
            if (!same && !check->full && !check->wrong) {
                u32 *w = sWide.stats.wrong;

                w[0] = check->at;
                w[1] = (u16)(a0 + (y & 0xFF)) << 16 | (u16)(a1 + (x & 0x1FF));
                w[2] = (u16)(a2 + first);
                w[3] = o[0] << 16 | o[1];
                w[4] = o[2];
                w[5] = (uintptr_t)n->at;
                w[6] = n->sprite.animId << 16 | n->clipped;
                check->wrong = TRUE;
            }
            check->at += same || !check->full;
        }
        x += dx;
        y += dy;
        if (x <= -128 || y <= -128 || x >= PPU_WIDE_W || y >= PPU_WIDE_H)
            continue;
        if (sScene.sprites == PPU_WIDE_SPRITES)
            return TROUBLE_FULL;
        out = &sScene.sprite[sScene.sprites++];
        out->x = x;
        out->y = y;
        out->a0 = a0;
        out->a1 = a1;
        if (tiles) {
            out->a2 = a2;
            out->tiles = tiles;
            out->tile_count = count;
        } else {
            out->a2 = a2 + first;
            out->tiles = sScene.vram + 0x10000;
            out->tile_count = 0x400;
        }
        if (sWalls.cut && !CutSprite(out, kSize[shape][0], kSize[shape][1]))
            sScene.sprites--;
    }
    return 0;
}

// Tiles of the room around the view. Also compares the original's part with VRAM.
#define BELOW 4 // tiles

// Cells next to each other, compared two at a time. a: any place, b: any place, n: at least 1.
static bool32 SameCells(const u16 *a, const u16 *b, int n)
{
    const u32 *p, *q;

    if ((uintptr_t)a & 2) {
        if (*a++ != *b++)
            return FALSE;
        n--;
    }
    p = (const void *)a;
    if ((uintptr_t)b & 2) {
        u32 left;

        if (n < 2)
            return n <= 0 || *a == *b;
        q = (const void *)(b + 1);
        left = *b;
        for (; n >= 3; n -= 2) { // the word holds the cell after these two as well
            u32 next = *q++;

            if (*p++ != (left | next << 16))
                return FALSE;
            left = next >> 16;
        }
        a = (const void *)p;
        b = (const u16 *)(const void *)q - 1; // the one in left
    } else {
        q = (const void *)b;
        for (; n >= 2; n -= 2)
            if (*p++ != *q++)
                return FALSE;
        a = (const void *)p;
        b = (const void *)q;
    }
    for (; n > 0; n--)
        if (*a++ != *b++)
            return FALSE;
    return TRUE;
}

static int BuildRoom(const struct View *v)
{
    const struct Background *bg = &v->level->unkC0[1];
    const u16 *map = (const u16 *)bg->unk10;
    int w = bg->unk14, h = bg->unk16, row, col, sx, sy, cx = bg->scrollX >> 3, cy = bg->scrollY >> 3;
    u16 cnt = sScene.io[7];
    bool32 around = FALSE, pieces = FALSE;
    const u16 *screen = (const u16 *)(v->c->vram + (cnt >> 8 & 31) * 0x800);

    sWalls.there = FALSE;
    if (!w || !h || w > 1024 || h > 1024 || !InMemory(map, 2 * w * h) || cnt >> 14
     || (bg->scrollX & 7) != (sScene.io[14] & 0x1FF) || (bg->scrollY & 7) != (sScene.io[15] & 0x1FF))
        return TROUBLE_ROOM;
    for (row = 0; row <= SCREEN_H / 8; row++) {
        int y = cy + row;

        if (y >= h)
            break;
        col = w - cx > SCREEN_W / 8 ? SCREEN_W / 8 + 1 : w - cx;
        if (col > 0 && !SameCells(screen + (row & 31) * ROW_CELLS, map + y * w + cx, col))
            return TROUBLE_ROOM;
    }
    sx = bg->scrollX - v->left;
    sy = bg->scrollY - v->top;
    sScene.room.fine_x = sx & 7;
    sScene.room.fine_y = sy & 7;
    sx >>= 3;
    sy >>= 3;
    if (!v->sky && (sx < 0 || sy < 0 || sx + PPU_WIDE_COLS > w))
        pieces = PpuWideAround(v->level, map, w, h);
    if (!pieces && (sx < 0 || sy < 0 || sx + PPU_WIDE_COLS > w) && w <= AROUND_W * 2 && h <= AROUND_H * 2 && w * h <= ROOM_BLOCKS * 4) {
        around = TRUE;
        if (sAround.map != map || sAround.room != v->level->currentRoom || sAround.w != w / 2 || sAround.h != h / 2)
            BuildAround(v->level, map, w / 2, h / 2);
    }
    sWalls.there = pieces;
    sWalls.x = sx;
    sWalls.y = sy;
    // The original never shows the room's outermost tile, where the ground can begin.
    sWalls.x0 = (1 - sx) * 8 - sScene.room.fine_x;
    sWalls.x1 = (w - 1 - sx) * 8 - sScene.room.fine_x;
    sWalls.y0 = (1 - sy) * 8 - sScene.room.fine_y;
    for (row = 0; row < PPU_WIDE_ROWS; row++) {
        int y = v->sky ? (sy + row + SKY_ROUND) % SKY_ROUND : sy + row, a = sx < 0 ? -sx : 0, b = w - sx < PPU_WIDE_COLS ? w - sx : PPU_WIDE_COLS;

        if (pieces && y >= -PPU_AROUND && y < h) {
            u16 *cell = sScene.room.cell[row];

            // All but the outermost rows and columns of the room are its own.
            int from = y < PPU_AROUND_OWN ? PPU_WIDE_COLS : sx >= PPU_AROUND_OWN ? 0 : PPU_AROUND_OWN - sx, to = w - PPU_AROUND_OWN - sx;

            if (to > PPU_WIDE_COLS)
                to = PPU_WIDE_COLS;
            if (to > from)
                memcpy(cell + from, map + y * w + sx + from, 2 * (to - from));
#ifdef PPU_WIDE_TEST
            for (col = from; col < to; col++)
                if (cell[col] != PpuWideAroundOwn(sx + col, y, cell[col]))
                    return TROUBLE_ROOM;
#endif
            for (col = 0; col < PPU_WIDE_COLS; col++) {
                int x = sx + col;

                if (col == from && to > from) {
                    col = to - 1;
                    continue;
                }
                if (y < 0 || x < 0 || x >= w)
                    cell[col] = PpuWideAroundCell(x, y);
                else
                    cell[col] = gWideTestWorldOnly ? map[y * w + x] : PpuWideAroundOwn(x, y, map[y * w + x]);
            }
            sScene.room.first[row] = 0;
            sScene.room.end[row] = PPU_WIDE_COLS;
            continue;
        }
        if (around && y >= -AROUND * 2 && y < h) {
            u16 *cell = sScene.room.cell[row];

            for (col = 0; col < PPU_WIDE_COLS; col++) {
                int x = sx + col;

                cell[col] = y >= 0 && x >= 0 && x < w ? map[y * w + x] : x < -AROUND * 2 || x >= w + AROUND * 2 ? 0
                    : CellAround(x, y);
            }
            sScene.room.first[row] = 0;
            sScene.room.end[row] = PPU_WIDE_COLS;
            continue;
        }

        if (y < 0 || y >= h || a >= b)
            a = b = 0;
        else
            memcpy(&sScene.room.cell[row][a], map + y * w + sx + a, 2 * (b - a));
        sScene.room.first[row] = a;
        sScene.room.end[row] = b;
    }
    // The room's lowest rows hold nothing that is meant to be seen, and the wide view stands right above
    // them. When the picture shakes, the rows above come again there, upside down.
    if (!v->sky && bg->scrollY + SCREEN_H <= (h - BELOW) * 8)
        for (row = h - BELOW - sy; row < PPU_WIDE_ROWS && row < h - sy; row++) {
            int from = 2 * (h - BELOW - sy) - 1 - row;

            if (from < 0)
                break;
            sScene.room.first[row] = sScene.room.first[from];
            sScene.room.end[row] = sScene.room.end[from];
            for (col = sScene.room.first[row]; col < sScene.room.end[row]; col++) {
                u16 e = sScene.room.cell[from][col];

                sScene.room.cell[row][col] = e & 0x3FF ? e ^ 0x800 : e;
            }
        }
    return 0;
}

// One direction of the background. Next to the room it moves as fast as the original one, and in the
// middle of the room both show the same part of it. All of it comes from the place of the wide view
// alone and is rounded once: the camera of the original goes on where the wide view stands still.
struct Far {
    s32 middle;           // what the original shows with its camera in the middle, in 1/256 pixels
    int rate;             // pixels for each 16 of the room
    int own;              // moves by itself, in 1/256 pixels
    int now, least, most; // the wide view, and where it can be
    int shown, wide;      // size of both views
    int size, in, out;    // of the background, and how much it is enlarged
};

static u32 FarScroll(const struct Far *f)
{
    int half = (f->most - f->least) / 2;
    s32 room_for = (f->size * f->out / f->in - f->wide) * 256, reach = abs(f->rate) * half * 16;
    s32 at = (s32)((s64)(f->middle + f->shown * 128) * f->out / f->in) - f->wide * 128, move;

    if (f->own) {
        // It goes round.
        s32 round = f->size * f->out / f->in * 256;

        at = (at + (f->now - f->least - half) * f->rate * 16 + f->own) % round;
        return (at < 0 ? at + round : at) >> 8;
    }
    if (room_for < 0)
        return 0;
    // Both ends of the room stay within the picture, more slowly if it is too small.
    if (reach > room_for / 2)
        reach = room_for / 2;
    at = at < reach ? reach : at > room_for - reach ? room_for - reach : at;
    move = (f->now - f->least - half) * f->rate * 16;
    if (half > 0 && abs(f->rate) * half * 16 > reach)
        move = (s32)((s64)move * reach / (abs(f->rate) * half * 16));
    at += move;
    return (at < 0 ? 0 : at > room_for ? room_for : at) >> 8;
}

// How far a background has moved by itself: where it is without where the camera puts it.
static int FarOwn(s32 at, s32 camera)
{
    return abs(at - camera) < 2 * 256 ? 0 : at - camera;
}

// Enlarged rows of the background, and what they were made of.
#define FAR_TILES 0x8000
#define FAR_CELLS 4096
static CACHE_LINE PpuWideFarCache sFarCache;
static CACHE_LINE PpuWideTileCache sTileCache;
static struct {
    u32 tiles[FAR_TILES / 4], map[FAR_CELLS / 2], pal[256 / 2];
    const u16 *at;
    u32 shape, look, bytes; // size of the map, how it is drawn, size of its tiles
    u32 banks;              // the palettes that the map uses, a bit each
    bool32 due;             // tiles[] is not up to date
} sFarFrom;

// Both start at a word. bytes: a multiple of 16.
static bool32 SameWords(const void *a, const void *b, u32 bytes)
{
    const u32 *p = a, *q = b, *end = p + bytes / 4;

    for (; p < end; p += 4, q += 4)
        if ((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]))
            return FALSE;
    return TRUE;
}

// Whether the colours of the background are still the same. The room's own can change all the time.
static bool32 SameColours(void)
{
    u32 banks = sFarFrom.banks;
    int i;

    if (sScene.pal[0] != (u16)sFarFrom.pal[0]) // shows wherever a tile has a hole
        return FALSE;
    for (i = 0; banks; i++, banks >>= 1)
        if (banks & 1 && !SameWords(sScene.pal + i * 16, sFarFrom.pal + i * 8, 32))
            return FALSE;
    return TRUE;
}

// Lets the renderer keep rows of the background as long as everything in it stays the same.
static void KeepFar(int out, int in)
{
    PpuWideFar *f = &sScene.far;
    u16 cnt = sScene.io[4];
    int cells = f->w * f->h, i;
    u32 shape = f->w << 16 | f->h, look = f->scale << 16 | (cnt & 0x8C), top = 0, banks = 0;
    const u8 *tiles = sScene.vram + (cnt >> 2 & 3) * 0x4000;
    bool32 same_map, same;

    f->cache = NULL;
    f->cache_w = (f->w * 8 * out / in) & ~1;
    if (f->cache_w > PPU_WIDE_CACHE_W || cells > FAR_CELLS || cnt & 0x80 || (uintptr_t)f->map & 3)
        return;
    same_map = f->map == sFarFrom.at && shape == sFarFrom.shape
        && (InRom(f->map, 2) || SameWords(f->map, sFarFrom.map, (cells * 2) & ~15));
    for (i = cells & ~7; same_map && i < cells; i++)
        same_map = f->map[i] == ((const u16 *)sFarFrom.map)[i];
    if (!same_map) {
        for (i = 0; i < cells; i++) {
            if ((f->map[i] & 0x3FFu) > top)
                top = f->map[i] & 0x3FF;
            banks |= 1u << (f->map[i] >> 12);
        }
        memcpy(sFarFrom.map, f->map, cells * 2);
        sFarFrom.at = f->map;
        sFarFrom.shape = shape;
        sFarFrom.bytes = (top + 1) * 32;
        sFarFrom.banks = banks;
    }
    same = same_map && look == sFarFrom.look && SameColours();
    // The tiles are compared or copied, never both in one frame.
    if (same && sFarFrom.due) {
        memcpy(sFarFrom.tiles, tiles, sFarFrom.bytes);
        sFarFrom.due = FALSE;
        sFarCache.turn = 0;
    } else if (same && SameWords(tiles, sFarFrom.tiles, sFarFrom.bytes)) {
        sFarCache.turn = (sFarCache.turn + 1) % PPU_WIDE_CACHE_TURNS;
    } else {
        sFarFrom.look = look;
        memcpy(sFarFrom.pal, sScene.pal, sizeof sFarFrom.pal);
        sFarFrom.due = TRUE;
        if (++sFarCache.version >= 0x10000) {
            memset(sFarCache.key, 0, sizeof sFarCache.key);
            sFarCache.version = 1;
        }
        // It may change again in the next frame, as in a fade: then keeping rows is wasted time.
        sFarCache.turn = PPU_WIDE_CACHE_TURNS;
    }
    f->cache = &sFarCache;
}

static int BuildFar(const struct View *v)
{
    const struct Background *bg = &v->level->unkC0[2];
    const u16 *map = (const u16 *)bg->unk10;
    PpuWideFar *f = &sScene.far;
    int w = bg->unk14, h = bg->unk16, row, col, cx, cy, in, out;
    s16 x = bg->scrollX, y = bg->scrollY;
    bool32 whole = !(bg->unk2E & 0x20); // all of it is in VRAM, and the hardware scrolls it
    u16 cnt = sScene.io[4], mask = whole ? 0x1FF : 7;
    const u16 *screen = (const u16 *)(v->c->vram + (cnt >> 8 & 31) * 0x800);

    if (!w || !h || w > 1024 || h > 1024 || !InMemory(map, 2 * w * h) || cnt >> 14
     || (x & mask) != (sScene.io[8] & 0x1FF) || (y & mask) != (sScene.io[9] & 0x1FF))
        return TROUBLE_FAR;
    cx = whole ? 0 : x >> 3;
    cy = whole ? 0 : y >> 3;
    if (cx < 0 || cy < 0)
        return TROUBLE_FAR;
    cx %= w;
    cy %= h;
    for (row = 0; row < SCREEN_H / 8; row++, screen += ROW_CELLS) {
        const u16 *cell = map + cy * w;
        int at = cx;

        for (col = 0; col < SCREEN_W / 8; at = 0) { // it goes round
            int n = w - at < SCREEN_W / 8 - col ? w - at : SCREEN_W / 8 - col;

            if (!SameCells(screen + col, cell + at, n))
                return TROUBLE_FAR;
            col += n;
        }
        if (++cy == h)
            cy = 0;
    }
    f->map = map;
    f->w = w;
    f->h = h;
    f->add = 0;
    f->flags = 0;
    if (w * 8 * 3 >= v->w * 2 && h * 8 * 3 >= v->h * 2)
        f->scale = PPU_FAR_3_2, in = 2, out = 3;
    else
        f->scale = PPU_FAR_5_3, in = 3, out = 5;
    {
        const struct LevelInfo *l = v->level;
        const struct RoomProps *p = &gRoomProps[l->currentRoom];
        // sub_080019F8(), which rounds the rate.
        int rate_x = l->unkB8 >> 4, rate_y = l->unkBA >> 4, off_x = p->unk0A * 256;
        int off_y = h * 0x800 - 0xA000 - (l->roomHeight - SCREEN_H) * 16 * rate_y - p->unk0C * 256;
        int span_x = l->roomWidth - EDGE_RIGHT, span_y = l->roomHeight - EDGE_BOTTOM;
        struct Far fx = { 0, rate_x, 0, v->x, v->least_x, v->most_x, SCREEN_W, v->w, w * 8, in, out };
        struct Far fy = { 0, rate_y, 0, v->y, v->least_y, v->most_y, SCREEN_H, v->h, h * 8, in, out };

        if (p->priorityFlags & 4) { // no camera, it only moves by itself
            fx.rate = fy.rate = 0;
            off_x = off_y = 0;
            fx.own = l->altViewport_34.x;
            fy.own = l->altViewport_34.y;
        } else {
            fx.own = FarOwn(l->altViewport_34.x, (l->viewportPosition.x >> 4) * rate_x + off_x);
            fy.own = FarOwn(l->altViewport_34.y, (l->viewportPosition.y >> 4) * rate_y + off_y);
        }
        fx.middle = (EDGE_LEFT + span_x - SCREEN_W) * 8 * rate_x + off_x;
        fy.middle = (EDGE_TOP + span_y - SCREEN_H) * 8 * rate_y + off_y;
        f->x = FarScroll(&fx);
        f->y = FarScroll(&fy);
    }
    KeepFar(out, in);
    return 0;
}

// The display: one group in each corner, and messages stay in the middle. The top left group is
// already away from the left side.
static void BuildFront(const struct View *v)
{
    u16 cnt = sScene.io[5];
    const u16 *screen = (const u16 *)(v->c->vram + (cnt >> 8 & 31) * 0x800);
    const u32 *blank = (const u32 *)(v->c->vram + (cnt >> 2 & 3) * 0x4000 + 0x184 * 32);
    PpuWideTiles *t = &sScene.front;
    int row, col, i;
    bool32 skip = TRUE;

    for (i = 0; i < 8; i++)
        if (blank[i])
            skip = FALSE;
    memset(t->first, 0xFF, sizeof t->first);
    memset(t->end, 0, sizeof t->end);
    t->fine_x = t->fine_y = 0;
    for (row = 0; row < SCREEN_H / 8; row++) {
        int down = row < 2 ? 1 : (v->h - SCREEN_H) / (row < 14 ? 16 : 8);
        int right = row < 2 ? 0 : (v->w - SCREEN_W + 8) / 16;

        for (col = 0; col < SCREEN_W / 8; col++) {
            u16 e = screen[row * ROW_CELLS + col];
            int to = row < 14 ? col + right : col < 19 ? col + 1 : col + (v->w - SCREEN_W) / 8 - 1;

            if (skip && (e & 0x3FF) == 0x184)
                continue;
            // Cells between two used ones must be blank. Two rows can meet in one.
            if (t->end[row + down] == 0)
                for (i = 0; i < PPU_WIDE_COLS; i++)
                    t->cell[row + down][i] = 0x184;
            t->cell[row + down][to] = e;
            if (to < t->first[row + down])
                t->first[row + down] = to;
            if (to >= t->end[row + down])
                t->end[row + down] = to + 1;
        }
    }
    for (row = 0; row < PPU_WIDE_ROWS; row++)
        if (!t->end[row])
            t->first[row] = 0;
}

// Background 0 of SKY_ROOM. It takes the layer of the display, and waits until that is gone.
static int BuildLetters(struct View *v)
{
    const struct Background *bg = &v->level->unkC0[2];
    const u16 *map = (const u16 *)bg->unk10;
    PpuWideTiles *t = &sScene.front;
    int w = bg->unk14, h = bg->unk16, row, col, sx = (s16)bg->scrollX - v->left, sy = (s16)bg->scrollY - v->top;

    sScene.io[0] &= ~0x100;
    if (sScene.io[0] & 0x200)
        return 0;
    if (!w || !h || w > PPU_WIDE_COLS || h > 1024 || !InMemory(map, 2 * w * h))
        return TROUBLE_FAR;
    t->fine_x = sx & 7;
    t->fine_y = sy & 7;
    sx >>= 3;
    sy >>= 3;
    for (row = 0; row < PPU_WIDE_ROWS; row++) {
        int y = sy + row;

        t->first[row] = t->end[row] = 0;
        if (y < 0 || y >= h)
            continue;
        for (col = 0; col < w; col++) {
            u16 e = map[y * w + col];

            if (col - sx < 0 || col - sx >= PPU_WIDE_COLS)
                return TROUBLE_FAR;
            t->cell[row][col - sx] = e;
        }
        t->first[row] = -sx;
        t->end[row] = w - sx;
    }
    v->letters = TRUE;
    sScene.io[0] |= 0x200;
    sScene.io[5] = sScene.io[4];
    sScene.io[40] = (sScene.io[40] & ~0x303) | (sScene.io[40] & 0x101) << 1;
    return 0;
}

static bool32 WithinHud(const struct View *v, const struct Sprite *s, int *kind, int *slot)
{
    uintptr_t d;

    if (!v->hud || (uintptr_t)s < (uintptr_t)v->hud->unk20)
        return FALSE;
    d = (uintptr_t)s - (uintptr_t)v->hud->unk20;
    if (d >= sizeof v->hud->unk20)
        return FALSE;
    *kind = d / sizeof(struct Sprite) / 4;
    *slot = d / sizeof(struct Sprite) % 4;
    return TRUE;
}

// A Kirby outside the original view. The game does not display it, but keeps it up to date.
static void NoteHiddenKirby(const struct Kirby *k)
{
    static struct Note n;
    const struct Sprite *hat = &k->sprites[1];

    if ((k->base.flags & 0x400) || !(k->base.sprite.unk8 & 0x80000) || k->base.sprite.unk4 == ~0u || k->hp <= 0)
        return;
    n.off_x = n.off_y = 0;
    n.clipped = FALSE;
    if ((k->ability != KIRBY_ABILITY_NORMAL || k->unkE0 || (k->base.unkC & 0x20000 && !(k->base.flags & 0x40)))
     && hat->animId && k->animationIndex <= 0x7A && hat->unk4 != ~0u && sNotes.count < NOTES) {
        n.at = hat;
        n.sprite = *hat;
        n.sprite.x = k->base.sprite.x;
        n.sprite.y = k->base.sprite.y;
        sNotes.note[sNotes.count++] = n;
    }
    if (sNotes.count < NOTES) {
        n.at = &k->base.sprite;
        n.sprite = k->base.sprite;
        sNotes.note[sNotes.count++] = n;
    }
}

#ifdef PPU_WIDE_TEST
// For a sprite whose tiles are in VRAM: does ROM give the same ones?
static void CompareTiles(const struct Note *n, const struct Placed *p)
{
    u32 used = sScene.arena_used, at = n->sprite.tilesVram - 0x06000000u;
    const u8 *tiles;
    u16 count = 0;

    if (!p->seen || (n->sprite.unk8 & 0x80000))
        return;
    tiles = n->sprite.unk4 >> 28 == 1 ? ListedTiles(p->frame, &count)
                                      : LoadedTiles(n->sprite.animId, n->sprite.variant, n->sprite.animCursor, &count);
    if (!tiles)
        sWide.stats.tiles_none++;
    else if (at + count * 32 > PPU_VRAM_SIZE || memcmp(tiles, sScene.vram + at, count * 32))
        sWide.stats.tiles_differ++, sWide.stats.wrong[7] = n->sprite.animId << 16 | n->sprite.variant;
    else
        sWide.stats.tiles_same++;
    sScene.arena_used = used;
}
#endif

// The order in which the game puts sprites into OAM: 32 lists for new ones, then 32 for kept ones.
static void SortNotes(s16 *head, s16 *next, int displayed)
{
    s16 tail[64];
    int i, order;

    memset(head, -1, 64 * sizeof *head);
    for (i = 0; i < sNotes.count; i++) {
        order = ((sNotes.note[i].sprite.unk14 & 0x7C0) >> 6) + (i < sNotes.kept || (sNotes.keeping && i >= displayed) ? 32 : 0);
        next[i] = -1;
        if (head[order] < 0)
            head[order] = i;
        else
            next[tail[order]] = i;
        tail[order] = i;
    }
}

#ifdef PPU_WIDE_TEST
// Where each sprite was put, for the test of how things move.
static struct { const void *at; s32 x, y; } sDrawn[NOTES];
static int sDrawnCount, sDrawnView[4];
const void *PpuWideTestDrawn(int *count, int *view)
{
    *count = sDrawnCount;
    memcpy(view, sDrawnView, sizeof sDrawnView);
    return sDrawn;
}
#endif

// The game rounds the place of its own Kirby on the screen together with the camera, everything else
// on its own. So this Kirby would shiver where the wide view stands still and the camera goes on.
static void Steady(const struct View *v, int *dx, int *dy)
{
    const struct ObjectBase *k = &gKirbys[gLocalPlayerId].base;
    s32 cam_x = v->level->viewportPosition.x, cam_y = v->level->viewportPosition.y;

    if (v->held_x)
        *dx += (k->x >> 8) - v->cam_x - ((k->x - cam_x) >> 8);
    if (v->held_y)
        *dy += (k->y >> 8) - v->cam_y - ((k->y - cam_y) >> 8);
}

// ---- Things that start just above the original view -----------------------------------------------

// Dark Mind waits just above the picture of the original until a player takes the sword, and then comes down
// slowly. The wide picture reaches higher, so he waits further up there, and is at his place before he acts.
#define DARK_MIND 0x398
#define DARK_MIND_FROM (-48) // room pixels
#define DARK_MIND_TO 56
static int Waiting(const struct View *v, const struct Note *n)
{
    int y = n->sprite.y - n->off_y - gUnk_0203AD18[1] + (v->level->viewportPosition.y >> 8), up = v->top;

    if (n->sprite.animId != DARK_MIND || y >= DARK_MIND_TO)
        return 0;
    return y <= DARK_MIND_FROM ? up : up * (DARK_MIND_TO - y) / (DARK_MIND_TO - DARK_MIND_FROM);
}

// The presents of the goal game come down from the edge of the wide picture instead of the original's, and are at
// their place before they reach the original view.
static int Falling(const struct View *v, const struct Note *n, const struct Placed *p)
{
    const struct Object *o = (const void *)n->object;
    const struct SpriteAttributes_Sub *f = &p->frame->sub;
    int y = n->sprite.y - n->off_y - gUnk_0203AD18[1], below, start, far;

    if (y >= 0 || !n->object || o->base.header.kind != 1 || o->type != OBJ_GOAL_GAME_BONUS || n->sprite.unk4 >> 28)
        return 0;
    below = f->height - (n->sprite.unk8 & 0x800 ? f->height - f->offsetY : f->offsetY); // its lowest line from there
    start = 16 - below;
    far = -y - below;
    if (far <= 0 || start <= 0 || v->top <= start)
        return 0;
    if (far > start)
        far = start;
    return (v->top - start) * far * far / (start * start);
}

static int BuildSprites(const struct View *v)
{
    static s16 next[NOTES];
    s16 head[64];
    struct OamCheck check = CheckOam(v->c->oam);
    int i, order, displayed = sNotes.count, trouble;

    if (sNotes.overflow)
        return TROUBLE_NOTES;
    for (i = 0; i < gNumKirbys && i < 4; i++)
        if (i != gLocalPlayerId && gKirbys[i].base.roomId == v->level->currentRoom)
            NoteHiddenKirby(&gKirbys[i]);

    SortNotes(head, next, displayed);
    sScene.sprites = 0;
    sScene.arena_used = 0;
#ifdef PPU_WIDE_TEST
    sDrawnCount = 0;
    sDrawnView[0] = v->x;
    sDrawnView[1] = v->y;
    sDrawnView[2] = sScene.io[0] & 0x100 ? sScene.far.x : -1;
    sDrawnView[3] = sScene.far.y;
#endif
    memset(sWide.stats.display_oam, 0, sizeof sWide.stats.display_oam);
    trouble = 0;
    for (order = 0; order < 64 && !trouble; order++) {
        if (order == 32 && sNotes.keeping)
            CheckGap(&check, gUnk_03003A00);
        for (i = head[order]; i >= 0 && !trouble; i = next[i]) {
            const struct Note *n = &sNotes.note[i];
            struct Placed p;
            const u8 *tiles = NULL;
            u16 count = 0;
            int kind, slot, dx = v->left, dy = v->top;

            if (!Place(n, &p)) {
                trouble = TROUBLE_FRAME;
                break;
            }
            check.display = WithinHud(v, n->at, &kind, &slot);
            if (check.display) {
                int before = sScene.sprites;

                dx = 0;
                dy = n->sprite.y >= SCREEN_H / 2 ? v->h - SCREEN_H : MARGIN;
                if (n->sprite.animId == 0x2DC) {
                    const struct Kirby *k = &gKirbys[slot];
                    struct Note moved = *n;
                    int nth = slot + (slot < gLocalPlayerId), gx, gy;
                    bool32 shown;

                    PpuGlideOffset(slot, &gx, &gy);
                    shown = Arrow((k->base.x >> 8) - v->x + gx, (k->base.y >> 8) - v->y + gy, nth, &moved.sprite, v->w, v->h);

                    if (shown && moved.sprite.variant != n->sprite.variant)
                        tiles = LoadedTiles(0x2DC, moved.sprite.variant, moved.sprite.animCursor, &count);
                    // For the comparison with OAM only.
                    check.display = !gWideTestDisplayOnly;
                    trouble = AddSprite(n, &p, 0, 0, NULL, 0, &check);
                    sScene.sprites = before;
                    if (!trouble && shown && Place(&moved, &p))
                        trouble = AddSprite(&moved, &p, 0, 0, tiles, count, NULL);
                    if (gWideTestWorldOnly || gWideTestDisplayOnly)
                        sScene.sprites = before;
                    continue;
                }
                if (gWideTestWorldOnly) {
                    trouble = AddSprite(n, &p, dx, dy, NULL, 0, &check);
                    sScene.sprites = before;
                    continue;
                }
            } else if (gWideTestDisplayOnly) {
                continue;
            } else if (!p.seen || i >= displayed) {
                if (gWideTestWorldOnly)
                    continue;
                bool32 listed = n->sprite.unk4 >> 28 == 1;

                sWide.stats.culled++;
                if (OfKirby(n->at, &slot) && (n->sprite.unk8 & 0x80000))
                    tiles = listed ? ListedTiles(p.frame, &count)
                                   : LoadedTiles(n->sprite.animId, n->sprite.variant, n->sprite.animCursor, &count);
                else if (listed && (n->sprite.unk8 & 0x4000000))
                    tiles = ListedTiles(p.frame, &count);
                sWide.stats.from_rom += tiles != NULL;
            }
            if (!gWideTestWorldOnly && OfKirby(n->at, &slot) && slot == gLocalPlayerId)
                Steady(v, &dx, &dy);
            if (!check.display)
                GlideNote(n, &dx, &dy);
            dy -= Waiting(v, n) + Falling(v, n, &p);
            sWalls.cut = sWalls.there && !check.display && !StaysInFront(n);
            trouble = AddSprite(n, &p, dx, dy, tiles, count, i < displayed ? &check : NULL);
            sWalls.cut = FALSE;
#ifdef PPU_WIDE_TEST
            if (!check.display) {
                sDrawn[sDrawnCount].at = n->at;
                sDrawn[sDrawnCount].x = n->sprite.x + dx;
                sDrawn[sDrawnCount++].y = n->sprite.y + dy;
            }
            CompareTiles(n, &p);
#endif
        }
    }
    sNotes.count = displayed;
    sWide.stats.sprites += sScene.sprites;
    if (trouble)
        return trouble;
    CheckGap(&check, 128);
    return check.wrong && !gWideTestDisplayOnly ? TROUBLE_OAM : 0;
}

// The classic picture is drawn from OAM. Moves the entries of gliding sprites in its copy.
static void GlideClassic(PpuCapture *c)
{
    static s16 next[NOTES], from[NOTES], to[NOTES];
    s16 head[64];
    struct OamCheck check = CheckOam(c->oam);
    int i, k, order;

    if (sNotes.overflow)
        return;
    SortNotes(head, next, sNotes.count);
    for (order = 0; order < 64; order++) {
        if (order == 32 && sNotes.keeping)
            CheckGap(&check, gUnk_03003A00);
        for (i = head[order]; i >= 0; i = next[i]) {
            struct Placed p;

            sScene.sprites = 0;
            from[i] = check.at;
            if (!Place(&sNotes.note[i], &p) || AddSprite(&sNotes.note[i], &p, 0, 0, NULL, 0, &check))
                return;
            to[i] = check.at;
        }
    }
    CheckGap(&check, 128);
    if (check.wrong)
        return; // not the sprites that are on the screen
    for (i = 0; i < sNotes.count; i++) {
        const struct Note *n = &sNotes.note[i];
        int dx = 0, dy = 0;

        GlideNote(n, &dx, &dy);
        for (k = from[i]; (dx || dy) && k < to[i]; k++) {
            u16 *o = &c->oam[k * 4];
            int x = (o[1] & 0x1FF) - (o[1] & 0x100) * 2, y = (o[0] & 0xFF) - ((o[0] & 0xFF) >= SCREEN_H ? 0x100 : 0);

            x += dx;
            y += dy;
            if (x <= -128 || x >= SCREEN_W || y <= -96 || y >= SCREEN_H)
                o[0] = 0x200; // outside; the numbers would come back in on the other side
            else
                o[0] = (o[0] & 0xFF00) | (y & 0xFF), o[1] = (o[1] & 0xFE00) | (x & 0x1FF);
        }
    }
}

#ifdef PPU_WIDE_TEST
void PpuWideTestGlideClassic(PpuCapture *c) { if (sGlide.active) GlideClassic(c); }
#endif

// Static in hud.c; the build makes them visible.
void UpdateGameplayHud(void);
void UpdateBorrowLifeHud(void);
void UpdateGameOverHudIndicators(void);

// The display's data, or NULL while there is no display. The game leaves the pointer to its task
// behind when the task ends, and the place can then belong to another task.
static const struct GameplayHud *Hud(void)
{
    const struct Task *t = gGameplayHudTask;
    uintptr_t a = (uintptr_t)t;

    if ((a & 3) || a < GBA_IWRAM_BASE || a > GBA_IWRAM_BASE + GBA_IWRAM_SIZE - sizeof *t)
        return NULL;
    if (t->main != UpdateGameplayHud && t->main != UpdateBorrowLifeHud && t->main != UpdateGameOverHudIndicators)
        return NULL;
    if ((t->flags & TASK_USE_EWRAM) || !t->structOffset || t->structOffset > GBA_IWRAM_SIZE - sizeof(struct GameplayHud))
        return NULL;
    return (const void *)(uintptr_t)(GBA_IWRAM_BASE + t->structOffset);
}

static bool32 GameplayScreen(const PpuCapture *c)
{
    const u16 *io = c->line[0].io;
    bool32 sky;
    int y;

    if (gLocalPlayerId > 3 || gNumKirbys < 1 || gNumKirbys > 4)
        return FALSE;
    sky = gCurLevelInfo[gLocalPlayerId].currentRoom == SKY_ROOM;
    // Mode 0 with sprites and no window and no second room layer. The other layers go off for a
    // moment when Kirby is hit.
    if ((io[0] & 0xF7) != 0x40 || (io[0] & 0xF400) != 0x1000)
        return FALSE;
    if (!(sWide.playing && Hud()) && (io[0] & (sky ? 0x0800 : 0x0B00)) != (sky ? 0x0800 : 0x0B00))
        return FALSE;
    if (io[38] || (io[5] & 0x80) || io[10] || io[11])
        return FALSE;
    if ((io[4] & 3) != (sky ? 0 : 3) || (io[7] & 3) == 3)
        return FALSE;
    for (y = 1; c->same == PPU_LINES_OWN && y < PPU_H; y++)
        if (c->line[y].io[0] != io[0] || memcmp(c->line[y].io + 4, io + 4, 0x18) || memcmp(c->line[y].io + 32, io + 32, 0x18))
            return FALSE;
    return TRUE;
}

// Every colour the same: whatever is drawn, the picture is plain. The first colour of each
// 16 is transparent, except on a background with 256 colours.
static bool32 PlainPalette(const u16 *pal, const u16 *io)
{
    bool32 all = (io[4] | io[5] | io[6] | io[7]) & 0x80;
    int i;

    for (i = 1; i < 512; i++)
        if (pal[i] != pal[0] && (i % 16 || (all && i < 256)))
            return FALSE;
    return TRUE;
}

// What every scene needs.
static void FillScene(const PpuCapture *c)
{
    int i;

    sScene.vram = c->vram;
    sScene.tiles = &sTileCache;
    memcpy(sScene.io, c->line[0].io, sizeof sScene.io);
    memcpy(sScene.pal, c->pal, sizeof sScene.pal);
    for (i = 0; i < 128; i++)
        sScene.affine[i / 4][i % 4] = c->oam[i * 4 + 3];
}

static WideReason Build(const PpuCapture *c)
{
    struct View v = { 0 };
    int trouble;

    if (!GameplayScreen(c))
        return WIDE_SCREEN;
    v.c = c;
    v.level = &gCurLevelInfo[gLocalPlayerId];
    v.hud = Hud();
    v.sky = v.level->currentRoom == SKY_ROOM;
    v.w = PPU_WIDE_W;
    v.h = PPU_WIDE_H;
    v.cam_x = v.level->viewportPosition.x >> 8;
    v.cam_y = v.level->viewportPosition.y >> 8;
    PortWideCorner(v.level->currentRoom, v.level->roomWidth, v.level->roomHeight, v.cam_x, v.cam_y, &v.x, &v.y);
    // The same limits, for the backgrounds.
    v.least_x = EDGE_LEFT;
    v.most_x = v.level->roomWidth - EDGE_RIGHT - v.w;
    v.least_y = EDGE_TOP;
    v.most_y = v.level->roomHeight - EDGE_BOTTOM - v.h;
    // A smaller room is in the middle, or stands on the lower edge.
    if (v.most_x < v.least_x)
        v.least_x = v.most_x = (v.level->roomWidth - v.w) / 2;
    if (v.most_y < v.least_y)
        v.least_y = v.most_y = v.level->roomHeight - 32 - v.h;
    if (v.sky)
        v.least_y = v.most_y = v.cam_y - (v.h - SCREEN_H) / 2;
    v.held_x = v.x == v.least_x || v.x == v.most_x;
    v.held_y = v.y == v.least_y || v.y == v.most_y;
    v.left = v.cam_x - v.x;
    v.top = v.cam_y - v.y;

    FillScene(c);
    trouble = BuildRoom(&v);
    if (!(sScene.io[0] & 0x800))
        trouble = 0; // in a flash the room does not show, but objects stay behind its walls
    if (!trouble && sScene.io[0] & 0x100)
        trouble = v.sky ? BuildLetters(&v) : BuildFar(&v);
    if (!trouble)
        trouble = BuildSprites(&v);
    if (trouble == TROUBLE_OAM && sNotes.finished) {
        // Nothing noted since the last frame. After a rollback its number can be the same.
        NotesBegin();
        trouble = BuildSprites(&v);
    }
    if (trouble && PlainPalette(sScene.pal, sScene.io)) {
        // Sprites of a menu that has just closed can still be in OAM. Nothing of it shows.
        sScene.io[0] &= ~0x1F00;
        sScene.sprites = 0;
        trouble = 0;
    }
    if (trouble) {
        // Without a display it can be any screen that looks like a room at first.
        if (!v.hud)
            return WIDE_SCREEN;
        sWide.stats.why[trouble]++;
        return WIDE_TROUBLE;
    }
    if (sScene.io[0] & 0x200 && !v.letters)
        BuildFront(&v);
    sWide.picture.width = v.w;
    sWide.picture.height = v.h;
    sWide.picture.left = v.left;
    sWide.picture.top = v.top;
    return WIDE_OK;
}

// ---- Every frame -----------------------------------------------------------------------------

static void DrawHere(const PpuWideFrame *f, uint16_t *out, size_t stride, int lines)
{
    PpuWideWork *w = (void *)sWorkMemory;

    ppu_wide_work_begin(w, f);
    ppu_wide_lines(w, f, 0, lines, out, stride);
}

// ---- Screens without a room ------------------------------------------------------------------

static const struct Sprite *sPlacing; // where the game has the sprite that place is asked about

int PpuWideDisplaySprite(const struct Sprite *s)
{
    struct View v = { .hud = Hud() };
    int kind, slot;

    if (!WithinHud(&v, sPlacing, &kind, &slot))
        return 0;
    return s->animId == 0x2DC ? 2 : 1;
}

bool PpuWideAddSprites(const PpuWideScreen *s, PpuWidePlace *place)
{
    static s16 next[NOTES];
    s16 head[64];
    int i, order, turn;

    for (turn = 0; turn < 2 && !sNotes.overflow; turn++) {
        struct OamCheck check = CheckOam(s->c->oam);
        // While a screen covers the room, the game has put the kept sprites away.
        int trouble = 0, orders = sNotes.keeping && !gUnk_03003A00 ? 32 : 64;

        SortNotes(head, next, sNotes.count);
        sScene.sprites = 0;
        for (order = 0; order < orders && !trouble; order++) {
            if (order == 32 && sNotes.keeping)
                CheckGap(&check, gUnk_03003A00);
            for (i = head[order]; i >= 0 && !trouble; i = next[i]) {
                const struct Note *n = &sNotes.note[i];
                struct Placed p;
                const u8 *tiles = NULL;
                u16 count = 0;
                int dx = s->left, dy = s->top, before = sScene.sprites;

                if (!Place(n, &p)) {
                    trouble = TROUBLE_FRAME;
                    break;
                }
                if (!p.seen && n->sprite.unk4 >> 28 == 1 && n->sprite.unk8 & 0x4000000)
                    tiles = ListedTiles(p.frame, &count);
                sPlacing = n->at;
                if (place && !place(&n->sprite, &dx, &dy)) {
                    trouble = AddSprite(n, &p, 0, 0, NULL, 0, &check);
                    sScene.sprites = before;
                } else {
                    trouble = AddSprite(n, &p, dx, dy, tiles, count, &check);
                }
            }
        }
        CheckGap(&check, 128);
        if (!trouble && !check.wrong)
            return true;
        if (!sNotes.finished)
            break;
        NotesBegin(); // nothing noted since the last frame
    }
    sScene.sprites = 0;
    return false;
}

bool PpuWideAddSprite(const struct Sprite *s, int dx, int dy, bool clipped)
{
    struct Note n;
    struct Placed p;
    const u8 *tiles = NULL;
    u16 count = 0;
    int before = sScene.sprites;

    if (s->unk4 == ~0u)
        return false;
    FillNote(&n, s, clipped);
    if (!Place(&n, &p))
        return false;
    // The game loads these tiles only when it displays the sprite.
    if (s->unk4 >> 28 == 1 && s->unk8 & 0x4000000)
        tiles = ListedTiles(p.frame, &count);
    if (!AddSprite(&n, &p, dx, dy, tiles, count, NULL))
        return true;
    sScene.sprites = before;
    return false;
}

void PpuWideAddOam(const PpuWideScreen *s)
{
    const u16 *o = s->c->oam;
    int i;

    sScene.sprites = 0;
    for (i = 0; i < 128; i++, o += 4) {
        PpuWideSprite *out = &sScene.sprite[sScene.sprites];

        if ((o[0] & 0x300) == 0x200)
            continue;
        out->x = (o[1] & 0x1FF) - (o[1] & 0x100) * 2 + s->left;
        out->y = (o[0] & 0xFF) - ((o[0] & 0xFF) >= SCREEN_H ? 0x100 : 0) + s->top;
        out->a0 = o[0];
        out->a1 = o[1];
        out->a2 = o[2];
        out->tiles = sScene.vram + 0x10000;
        out->tile_count = 0x400;
        sScene.sprites++;
    }
}

// Returns whether the scene still has to be drawn.
static bool32 DrawScreen(const PpuCapture *c, bool32 in_room)
{
    PpuWideScreen s = { c, PortFrameNumber(), !sWide.now || sWide.room, in_room, &sScene, sPixels,
                        (PPU_WIDE_W - SCREEN_W) / 2, (PPU_WIDE_H - SCREEN_H) / 2 };
    WidePicture *p = &sWide.picture;
    bool32 scene;

    FillScene(c);
    sScene.sprites = 0;
    sScene.arena_used = 0;
    scene = PpuWideScreenDraw(&s) == PPU_SCREEN_SCENE;
    p->width = PPU_WIDE_W;
    p->height = PPU_WIDE_H;
    p->left = s.left;
    p->top = s.top;
    return scene;
}

static int DrawFrame(PpuCapture *c, void *user UNUSED)
{
    WidePicture *p = &sWide.picture;
    PpuWideFrame *f = (void *)sFrameMemory;
    WideReason why;

    NotesEnd();
    GlideDraw();
    if (!sWide.on) {
        p->reason = WIDE_OFF;
        sWide.now = FALSE;
        sWide.playing = GameplayScreen(c); // for the frame in which the wide view comes back
        sWide.stats.classic++;
        if (sGlide.active)
            GlideClassic(c);
        return 0;
    }
    why = Build(c);
    if (why != WIDE_OK && !DrawScreen(c, why == WIDE_TROUBLE)) {
        p->reason = WIDE_OK;
        sWide.now = TRUE;
        sWide.room = sWide.playing = FALSE;
        sWide.stats.screens++;
        return 1;
    }
    p->reason = WIDE_OK;
    sWide.now = TRUE;
    sWide.room = sWide.playing = why == WIDE_OK;
    sWide.stats.wide++;
    ppu_wide_begin(f, &sScene);
    (sWide.draw ? sWide.draw : DrawHere)(f, sPixels, PPU_WIDE_W, PPU_WIDE_H);
    return 1;
}

// After every simulated frame, drawn or not.
static void FrameEnd(void)
{
    NotesEnd();
    sNotes.finished = TRUE;
    sNotes.frame = PortFrameNumber();
    if (sGlide.on && sGlide.known && sGlide.frame == sNotes.frame && !PortRenderEnabled())
        GlideCorrect();
}

void PpuWideInit(void)
{
    PpuPortSetDraw(DrawFrame, NULL);
    PpuPortSetEnd(FrameEnd);
}

// sWide.now stays: until the next drawn frame the last one is still the picture, however it was drawn.
void PpuWideSet(bool on) { sWide.on = on; }
void PpuWideSetDraw(PpuWideDraw *draw) { sWide.draw = draw; }
#ifdef PPU_WIDE_TEST
int PpuWideTestIsRoom(void) { return sWide.now && sWide.room; }
int PpuWideTestNotes(void) { return sNotes.count; }
int gWideTestWalls = 1;
bool PpuWideTestWall(int x, int y)
{
    x += sScene.room.fine_x;
    y += sScene.room.fine_y;
    return sWalls.there && WallCell(x >> 3, y >> 3) && (WallLine(x >> 3, y >> 3, y & 7) >> (x & 7) * 4 & 1);
}
// As if a restored state had come without its kept sprites.
void PpuWideTestForget(void) { sNotes.keeping = FALSE; sNotes.kept = 0; }
const void *PpuWideTestNoteList(int *size, int *count, int *kept, u32 *frame)
{
    *size = sizeof sNotes.note[0];
    *count = sNotes.count;
    *kept = sNotes.kept;
    *frame = sNotes.frame;
    return sNotes.note;
}
#endif
#ifdef PPU_WIDE_SIM
void PpuWideTestSetNotes(const void *list, int count, int kept, u32 frame)
{
    sWide.playing = TRUE; // the frames before are not in the recording
    memcpy(sNotes.note, list, count * sizeof sNotes.note[0]);
    sNotes.count = count;
    sNotes.kept = kept;
    sNotes.keeping = kept != 0;
    sNotes.finished = TRUE;
    sNotes.frame = frame;
}
#endif
const WideStats *PpuWideStats(void) { return &sWide.stats; }
const PpuWideScene *PpuWideLastScene(void) { return &sScene; }

void PpuWidePicture(WidePicture *out)
{
    size_t stride;

    *out = sWide.picture;
    if (sWide.now) {
        out->pixels = sPixels;
        out->stride = PPU_WIDE_W;
        return;
    }
    if (out->reason == WIDE_OK)
        out->reason = WIDE_OFF; // before the first drawn frame
    out->pixels = PpuPortPicture(&stride);
    out->width = SCREEN_W;
    out->height = SCREEN_H;
    out->stride = stride;
    out->left = out->top = 0;
}

#ifdef __cplusplus
}
#endif

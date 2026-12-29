// See ppu_wide_game.h.
#include <string.h>

#include "global.h"
#include "main.h"
#include "data.h"
#include "bg.h"
#include "sprite.h"
#include "kirby.h"
#include "mirror_door.h"
#include "object.h"
#include "hud.h"
#include "dark_mind.h"
#include "task.h"
#include "constants/kirby.h"
#include "constants/object_types.h"
#include "port/port.h"
#include "port/backend.h"
#include "gba/gba.h"

#include "core/wide_rect.h"
#include "ppu_paints.h"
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
static uint16_t *sOut = sPixels;
static size_t sStride = PPU_WIDE_W;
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

// ---- The game displays a sprite ---------------------------------------------------------------

// In a frame without a picture nobody sees the list of parts that becomes OAM, and making it is a fifth of a replayed
// frame. Then the parts are only counted: the game goes on with their number (unk1D, and no more than 128 fit).
// What then differs from a frame with a picture is the list itself (gUnk_030031C0), the places in it (gUnk_030035F0) and
// OAM, and the next frame writes all of that before anybody reads it (test/wide_unread.js).
static enum { LIST_OPEN, LIST_MADE, LIST_COUNTED } sList; // LIST_OPEN: no sprite in this frame yet
static bool8 sListUsed; // some parts are in the list all the same
#ifdef PPU_WIDE_TEST
int gWideTestAlwaysList; // 1: as with a picture, 2: only counted, and the list made at the end of the frame
#else
#define gWideTestAlwaysList 0
#endif

static void ListEmpty(void)
{
    gUnk_030024F0 = 0;
    if (sListUsed) {
        memset(gUnk_03002450, 0xFF, sizeof gUnk_03002450);
        memset(gUnk_03006080, 0xFF, sizeof gUnk_03006080);
        sListUsed = FALSE;
    }
}

// Two calls, no pointer: under node that would move the numbers by which the tests know the game's functions.
static void GameDisplay(struct Sprite *s, bool8 clipped)
{
    if (clipped)
        Game_sub_081564D8(s);
    else
        GameDisplaySprite(s);
}

// The list after all, from the notes.
static void ListMake(void)
{
    s16 x = gUnk_030023F4.unk0, y = gUnk_030023F4.unk2;
    int i;

    ListEmpty();
    for (i = 0; i < sNotes.count; i++) {
        struct Sprite s = sNotes.note[i].sprite;

        s.unk8 &= ~0x4000000; // its tiles are on their way
        gUnk_030023F4.unk0 = sNotes.note[i].off_x;
        gUnk_030023F4.unk2 = sNotes.note[i].off_y;
        GameDisplay(&s, sNotes.note[i].clipped);
    }
    gUnk_030023F4.unk0 = x;
    gUnk_030023F4.unk2 = y;
    sList = LIST_MADE;
}

// Dark Mind has just turned the picture upside down, and the list with it (DarkMindForm2FlipSprites() in dark_mind.c), but it was
// only counted. The game does this after the sprites so far; what comes later in this frame stays as it is.
static void ListTurn(void)
{
    int i;

    ListMake();
    for (i = 0; i < gUnk_030024F0; i++) {
        OamData *o = &gUnk_030031C0[i];

        o->all.attr1 ^= 0x2000;
        o->all.attr0 = ((SCREEN_H - (o->all.attr0 & 0xFF) - kSize[(o->all.attr0 >> 14) * 4 + (o->all.attr1 >> 14)][1]) & 0xFF) | (o->all.attr0 & 0xFF00);
    }
}

// FALSE: this one has to go the long way, for the tiles it brings along for example.
static bool32 CountParts(struct Sprite *s, const struct Note *n)
{
    struct Placed p;
    u32 i, parts;

    if (!Place(n, &p) || (s->unk4 >> 28 == 1 && s->unk8 & 0x4000000))
        return FALSE;
    s->numSubframes = parts = p.frame->sub.numSubframes;
    if (!p.seen)
        return TRUE;
    s->unk1D = gUnk_030024F0;
    if (n->clipped) {
        for (i = parts, parts = 0; i > 0; i--, p.parts += 3) {
            const u8 *size = kSize[(p.parts[0] >> 14) * 4 + (p.parts[1] >> 14)];
            s32 x = (p.parts[1] & 0x1FF) - (p.parts[1] & 0x100) * 2, y = (s8)p.parts[0];

            if (p.flip_y)
                y = p.h - size[1] - y;
            if (p.flip_x)
                x = p.w - size[0] - x;
            parts += p.y + y + size[1] >= 0 && p.y + y <= SCREEN_H && p.x + x + size[0] >= 0 && p.x + x <= SCREEN_W;
        }
    }
    parts += gUnk_030024F0;
    gUnk_030024F0 = parts < 128 ? parts : 128;
    return TRUE;
}

static void Display(struct Sprite *s, bool8 clipped)
{
    if (sList == LIST_OPEN) // while the game keeps the picture or turns it over, it needs the list
        sList = PortRenderEnabled() || gWideTestAlwaysList == 1 || gMainFlags & 0x4C00 || gUnk_0203AD20 & 8 ? LIST_MADE : LIST_COUNTED;
    if (sList == LIST_COUNTED && gUnk_0203AD20 & 8)
        ListTurn();
    if (sList == LIST_COUNTED && sNotes.count == NOTES && !sNotes.finished && s->unk4 != ~0u)
        ListMake();
    NoteSprite(s, clipped);
    if (sList == LIST_COUNTED && s->unk4 != ~0u) {
        if (CountParts(s, &sNotes.note[sNotes.count - 1]))
            return;
        sListUsed = TRUE;
    }
    GameDisplay(s, clipped);
}

// Noted with the wide view off as well: while the game stands still it keeps sprites from earlier frames.
void DisplaySprite(struct Sprite *s) { Display(s, FALSE); }
void sub_081564D8(struct Sprite *s) { Display(s, TRUE); }

void GameDrawToOamBuffer(void);
void DrawToOamBuffer(void)
{
    if (sList == LIST_COUNTED && gUnk_0203AD20 & 8)
        ListTurn();
    if (sList == LIST_COUNTED && (gMainFlags & 0x4C00 || gWideTestAlwaysList == 2))
        ListMake(); // a menu opens: from now on the game shows this frame
    if (sList == LIST_COUNTED) {
        ListEmpty();
        gUnk_03003A00 = 0;
    } else {
        GameDrawToOamBuffer();
    }
    sList = LIST_OPEN;
    sListUsed = FALSE;
}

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
    int parts;         // done, of AROUND_PARTS
    u16 last[ROOM_BLOCKS], other[ROOM_BLOCKS], first[512];
    // For every block of the room the next one that looks the same. The first of them stands for all. The others hold for one
    // direction at a time, see LookAhead().
    struct {
        u16 next;
        u16 ahead, beside; // the blocks there, or NONE outside the room
        u16 may;           // bit 0: the one ahead may be repeated as open space, bit 1: as solid ground
    } step[ROOM_BLOCKS];
    u16 marked[ROOM_BLOCKS], mark; // the blocks that were found beside the block marks_of have this mark
    int marks_of;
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

// Before Follow(): new blocks are added in the direction dx, dy, one after the other in the direction px, py.
static void LookAhead(int dx, int dy, int px, int py)
{
    int i = 0, x, y;

    for (y = 0; y < sAround.h; y++)
        for (x = 0; x < sAround.w; x++, i++) {
            int tx = x + dx, ty = y + dy;

            sAround.step[i].ahead = Within(tx, ty) ? LOOK(tx, ty) : NONE;
            sAround.step[i].beside = Within(x + px, y + py) ? LOOK(x + px, y + py) : NONE;
            sAround.step[i].may = 0;
            // The lowest two rows are never on the screen.
            if (!Within(tx, ty) || ty >= sAround.h - 2)
                continue;
            if (!Solid(tx, ty))
                sAround.step[i].may = 1;
            else if (Within(tx + dx, ty + dy) && Solid(tx + dx, ty + dy))
                sAround.step[i].may = 2;
        }
    sAround.marks_of = NONE;
}

// Is there a place in the room with block look, and the same block ahead of it, or block to beside it?
static bool32 SeenAhead(int look)
{
    int at, n = 0;

    for (at = look; at != NONE && n < 24; at = sAround.step[at].next, n++)
        if (sAround.step[at].ahead == look)
            return TRUE;
    return FALSE;
}

static bool32 SeenBeside(int look, int to)
{
    int at, n = 0;

    if (look & TURNED)
        return FALSE;
    if (sAround.marks_of != look) {
        if (!++sAround.mark) {
            memset(sAround.marked, 0, sizeof sAround.marked);
            sAround.mark = 1;
        }
        for (at = look; at != NONE && n < 24; at = sAround.step[at].next, n++)
            if (sAround.step[at].beside != NONE)
                sAround.marked[sAround.step[at].beside] = sAround.mark;
        sAround.marks_of = look;
    }
    return !(to & TURNED) && sAround.marked[to] == sAround.mark;
}

// The block at x, y, which follows the one at x - dx, y - dy. The one before it in the same row or column of
// new blocks is at x - px, y - py.
static u16 Follow(int x, int y, int dx, int dy, int px, int py, bool32 solid, bool32 before)
{
    int from = LOOK(x - dx, y - dy), best = from, last = before ? LOOK(x - px, y - py) : from, near = NONE;
    int at, n = 0, most, score;

    if (from & TURNED || sAround.blank[from])
        return from;
    // Repeating it is always possible, and best next to another repeated one.
    most = !before || LOOK(x - dx - px, y - dy - py) == last ? 4 : SeenBeside(last, best) ? 3 : 0;
    if (!SeenAhead(from))
        most -= 2;
    if (Within(x - dx + px, y - dy + py))
        near = LOOK(x - dx + px, y - dy + py);
    // No place scores more than 7.
    for (at = from; at != NONE && n < 48 && most < 7; at = sAround.step[at].next, n++) {
        if (!(sAround.step[at].may & (solid ? 2 : 1)))
            continue;
        score = 4 + ((x * 5 + y * 3 + n) & 1);
        if (near != NONE && sAround.step[at].beside == near)
            score += 2;
        if (score <= most || (before && !SeenBeside(last, sAround.step[at].ahead)))
            continue;
        most = score;
        best = sAround.step[at].ahead;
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

static void ReadBlocks(const u16 *map, int w, int h)
{
    int x, y, i;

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
            sAround.step[i].next = NONE;
            look = LooksLike(&b, &from);
            if (look == NONE) {
                look = i;
                sAround.other[i] = *from;
                *from = i;
            } else {
                sAround.step[sAround.last[look]].next = i;
            }
            sAround.last[look] = i;
            LOOK(x, y) = look;
        }
}

static void BuildSide(int w, int h, int side)
{
    int x, y, d, i, out = side ? 1 : -1, edge = side ? w - 1 : 0;

    LookAhead(out, 0, 0, 1);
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

static void BuildAbove(int w)
{
    int x, d;

    LookAhead(0, -1, 1, 0);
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

#define AROUND_PARTS 4
// One more part of it, or all that is missing.
static void BuildAround(const struct LevelInfo *l, const u16 *map, int w, int h, bool32 all)
{
    if (sAround.map != map || sAround.room != l->currentRoom || sAround.w != w || sAround.h != h) {
        sAround.map = map;
        sAround.kind = gUnk_02024ED0[l->unk65E & 3];
        sAround.room = l->currentRoom;
        sAround.w = w;
        sAround.h = h;
        sAround.parts = 0;
    }
    while (sAround.parts < AROUND_PARTS) {
        switch (sAround.parts++) {
        case 0: ReadBlocks(map, w, h); break;
        case 1: BuildSide(w, h, 0); break;
        case 2: BuildSide(w, h, 1); break;
        default: BuildAbove(w); break;
        }
        if (!all)
            break;
    }
}

// Has the camera left the limits that it has in the whole room? For some fights it does, and then soon shows what is
// around the room.
static bool32 CameraLeaves(const struct View *v)
{
    return v->cam_x < EDGE_LEFT || v->cam_x > v->level->roomWidth - EDGE_RIGHT - SCREEN_W
        || v->cam_y < EDGE_TOP || v->cam_y > v->level->roomHeight - EDGE_BOTTOM - SCREEN_H;
}

static bool32 OfKirby(const struct Sprite *s, int *slot)
{
    uintptr_t d = (uintptr_t)s - (uintptr_t)gKirbys;

    if ((uintptr_t)s < (uintptr_t)gKirbys || d >= 4 * sizeof(struct Kirby))
        return FALSE;
    *slot = d / sizeof(struct Kirby);
    return TRUE;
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
        out->middle_x = n->sprite.x - n->off_x + dx;
        out->middle_y = n->sprite.y - n->off_y + dy;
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

// The goal game. While the Kirbys fly, the game shows the same LOOP tiles of the room again and again, and the map holds
// just as much of them as the original view needs. Above them are the blocks of the finish, below them nothing. The wide
// view reads what it shows of those rows from the part that comes again.
#define GOAL_ROOM 980
#define GOAL_ROOMS 3
#define LOOP_TOP 40 // tiles
#define LOOP 40
#define LOOP_CAMERA 0x28000 // stays there while it goes round
static int LoopRow(const struct LevelInfo *l, int y)
{
    if ((u32)(l->currentRoom - GOAL_ROOM) >= GOAL_ROOMS || l->unk1EC != 3 || l->viewportPosition.y > LOOP_CAMERA)
        return y;
    if (y >= LOOP_TOP + LOOP)
        return y - LOOP;
    // On the last round the camera itself moves, and the finish is really there.
    return y < LOOP_TOP && l->viewportPosition.y == LOOP_CAMERA ? y + LOOP : y;
}

// The ground around a room is part of the room's layer: sprites are in front of it or behind it by their priority, as
// they are over the room's own tiles. That includes what leaves the room.
#ifdef PPU_WIDE_TEST
bool gWideTestNoPieces; // as if the table did not know the room
bool gWideTestNoCover;  // enemies inside the ground are drawn in front of it
#endif
static struct { bool8 there; int x, y, w, h; } sGround; // the ground of the table is there; the room's tile in the picture's first cell, its size
static int BuildRoom(const struct View *v)
{
    const struct Background *bg = &v->level->unkC0[1];
    const u16 *map = (const u16 *)bg->unk10;
    int w = bg->unk14, h = bg->unk16, row, col, sx, sy, cx = bg->scrollX >> 3, cy = bg->scrollY >> 3;
    u16 cnt = sScene.io[7];
    bool32 around = FALSE, pieces = FALSE;
    const u16 *screen = (const u16 *)(v->c->vram + (cnt >> 8 & 31) * 0x800);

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
#ifdef PPU_WIDE_TEST
    pieces = pieces && !gWideTestNoPieces;
#endif
    if (!pieces && w <= AROUND_W * 2 && h <= AROUND_H * 2 && w * h <= ROOM_BLOCKS * 4) {
        around = sx < 0 || sy < 0 || sx + PPU_WIDE_COLS > w;
        if (around || (!v->sky && CameraLeaves(v)))
            BuildAround(v->level, map, w / 2, h / 2, around);
    }
    sGround.there = pieces;
    sGround.x = sx;
    sGround.y = sy;
    sGround.w = w;
    sGround.h = h;
    for (row = 0; row < PPU_WIDE_ROWS; row++) {
        int y = v->sky ? (sy + row + SKY_ROUND) % SKY_ROUND : LoopRow(v->level, sy + row), a = sx < 0 ? -sx : 0, b = w - sx < PPU_WIDE_COLS ? w - sx : PPU_WIDE_COLS;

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
            {
                // What is beside the room comes a row at a time; only the room's own outermost tiles are asked for one by one.
                int in0 = y < 0 ? PPU_WIDE_COLS : a > PPU_WIDE_COLS ? PPU_WIDE_COLS : a, in1 = y < 0 || b < in0 ? in0 : b;

                if (in0 > 0)
                    PpuWideAroundCells(sx, y, in0, cell);
                if (in1 < PPU_WIDE_COLS)
                    PpuWideAroundCells(sx + in1, y, PPU_WIDE_COLS - in1, cell + in1);
                for (col = in0; col < in1; col++) {
                    int x = sx + col;

                    if (col == from && to > from) {
                        col = to - 1;
                        continue;
                    }
                    cell[col] = gWideTestWorldOnly ? map[y * w + x] : PpuWideAroundOwn(x, y, map[y * w + x]);
                }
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
    bool32 counted;         // number[] is that of tiles[]
    u32 number[FAR_TILES / 0x400 + 1];
} sFarFrom;

// From katam_lean.c, if the program has it: a number for each KB of video memory below FAR_COUNTED. As long as it is the same,
// so is the memory.
const u32 *KatamLeanVram(void) __attribute__((weak));
#define FAR_COUNTED 0xB000

// Both start at a word. bytes: a multiple of 16.
static bool32 SameWords(const void *a, const void *b, u32 bytes)
{
    const u32 *p = a, *q = b, *end = p + bytes / 4;

    for (; p < end; p += 4, q += 4)
        if ((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]))
            return FALSE;
    return TRUE;
}

// Whether the tiles are those of tiles[]. known: they have just been copied.
static bool32 SameTiles(const u8 *tiles, bool32 known)
{
    const u32 *now = KatamLeanVram && sScene.vram == (const u8 *)GBA_VRAM_BASE ? KatamLeanVram() : NULL;
    u32 at = tiles - sScene.vram, from = at / 0x400, n = (at + sFarFrom.bytes + 0x3FF) / 0x400 - from;

    if (at + sFarFrom.bytes > FAR_COUNTED)
        now = NULL;
    if (!known && !(now && sFarFrom.counted && !memcmp(sFarFrom.number, now + from, n * 4)) && !SameWords(tiles, sFarFrom.tiles, sFarFrom.bytes))
        return FALSE;
    sFarFrom.counted = now != NULL;
    if (now)
        memcpy(sFarFrom.number, now + from, n * 4);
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
        SameTiles(tiles, TRUE);
        sFarFrom.due = FALSE;
        sFarCache.turn = 0;
    } else if (same && SameTiles(tiles, FALSE)) {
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
// already away from the left side. The choices of "Borrow?" reach into the rows of the lower group; their tiles are
// used for nothing else there. The original has that message two tiles left of the middle.
#define CHOICES 0x1E3
#define CHOICES_AT (10 * ROW_CELLS + 10) // the first one: YES
static void BuildFront(const struct View *v)
{
    u16 cnt = sScene.io[5];
    const u16 *screen = (const u16 *)(v->c->vram + (cnt >> 8 & 31) * 0x800);
    const u32 *blank = (const u32 *)(v->c->vram + (cnt >> 2 & 3) * 0x4000 + 0x184 * 32);
    PpuWideTiles *t = &sScene.front;
    int row, col, i, right = (v->w - SCREEN_W + 8) / 16 + ((screen[CHOICES_AT] & 0x3FF) >= CHOICES ? 2 : 0);
    const int down[2] = { (v->h - SCREEN_H) / 8, (v->h - SCREEN_H) / 16 }, side = (v->w - SCREEN_W) / 8 - 1; // once, not for every cell
    bool32 skip = TRUE;

    for (i = 0; i < 8; i++)
        if (blank[i])
            skip = FALSE;
    memset(t->first, 0xFF, sizeof t->first);
    memset(t->end, 0, sizeof t->end);
    t->fine_x = t->fine_y = 0;
    for (row = 0; row < SCREEN_H / 8; row++) {
        for (col = 0; col < SCREEN_W / 8; col++) {
            u16 e = screen[row * ROW_CELLS + col];
            bool32 middle = row < 14 || (e & 0x3FF) >= CHOICES;
            int to = !middle ? col < 19 ? col + 1 : col + side : row < 2 ? col : col + right;
            int at = row + (row < 2 ? 1 : down[middle]);

            if (skip && (e & 0x3FF) == 0x184)
                continue;
            // Cells between two used ones must be blank. Two rows can meet in one.
            if (t->end[at] == 0)
                for (i = 0; i < PPU_WIDE_COLS; i++)
                    t->cell[at][i] = 0x184;
            t->cell[at][to] = e;
            if (to < t->first[at])
                t->first[at] = to;
            if (to >= t->end[at])
                t->end[at] = to + 1;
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

// One of the sprites on a Kirby's body.
static void NoteHiddenPart(const struct Kirby *k, const struct Sprite *s, bool8 late)
{
    static struct Note n;

    if (s->unk4 == ~0u || sNotes.count >= NOTES)
        return;
    n.at = s;
    n.sprite = *s;
    n.sprite.unk8 |= late ? 0x80000 : 0;
    if (s != &k->sprites[0]) { // the eyes have a place of their own
        n.sprite.x = k->base.sprite.x;
        n.sprite.y = k->base.sprite.y;
    }
    sNotes.note[sNotes.count++] = n;
}

// A Kirby outside the original view. The game does not display it, but keeps it up to date. When he comes into that view
// it needs one more frame to display him, with the mark (0x80000) already gone.
#define LATE 32 // pixels: he and the camera in one frame, and the offsets of his picture
static void NoteHiddenKirby(const struct Kirby *k, int displayed)
{
    static struct Note n;
    const struct Sprite *hat = &k->sprites[1];
    int i, x = k->base.sprite.x, y = k->base.sprite.y;
    bool8 marked = (k->base.sprite.unk8 & 0x80000) != 0, late = !marked && displayed > 0;

    // The game takes the mark away after his turn to be drawn, so in that frame he is missing. Then he is just inside its
    // limit for the mark (sub_0803D938). Only the state counts here: the same frame may be drawn again after a rollback.
    if (late)
        late = abs(x - 120) > 135 - LATE || abs(y - 80) > 95 - LATE; // the game's limit is 135 and 95
    for (i = 0; i < displayed && late; i++)
        late = sNotes.note[i].at != &k->base.sprite;
    if ((k->base.flags & 0x400) || (!marked && !late) || k->base.sprite.unk4 == ~0u)
        return;
    n.off_x = n.off_y = 0;
    n.clipped = FALSE;
    // As sub_0803F46C displays him: hat or goggles, closed eyes, body. The game sets the hat's picture to 0 when there is none,
    // but not while he is stopped (flag 8). That he is in water is in unk58, for the game's own mark is gone by now.
    if (hat->animId && k->animationIndex <= 0x7A && (!(k->base.flags & 8) || k->ability != KIRBY_ABILITY_NORMAL || k->unkE0
     || (k->base.unk58 & 2 && !(k->base.flags & 0x40))))
        NoteHiddenPart(k, hat, late);
    if (k->animationIndex < 10 && k->base.flags & 0x4000000)
        NoteHiddenPart(k, &k->sprites[0], late);
    if (sNotes.count < NOTES) {
        n.at = &k->base.sprite;
        n.sprite = k->base.sprite;
        n.sprite.unk8 |= 0x80000; // its tiles come from ROM
        sNotes.note[sNotes.count++] = n;
    }
}

// Before his fight Dark Meta Knight is seen on the ground, then on a ledge far above, then on the ground again. The game has
// one knight for both and moves him while neither place is in the original view. The wide picture still shows the one or
// already the other, so while the camera travels there is a second one where he was or will be.
#define KNIGHT_ROOM 909
#define KNIGHT 0x390 // and the other part of him, 0x391
#define LEDGE_Y 0x49 // he is put 9 pixels higher and drops onto it
static void NoteOtherKnight(const struct View *v, int displayed)
{
    static const struct { u8 variant, frame, cursor; } pose[3][2] = { // cursor: in the ROM's animation, behind that frame
        { { 0, 0, 8 }, { 0, 0, 8 } },                          // on the ground
        { { 0x37, 0x49, 8 }, { 0x30, 0x42, 8 } },              // on the ledge
        { { 0x38, 0x4E, 0x21 }, { 0x31, 0x49, 0x26 } } };      // there, after he has struck
    static struct Note n;
    const struct Object *knight = NULL;
    int i, x, y, on;

    if (v->level->currentRoom != KNIGHT_ROOM || v->level->unk1EC != 3)
        return;
    for (i = 0; i < displayed && !knight; i++) {
        const struct Object *o = (const void *)sNotes.note[i].object;

        if (sNotes.note[i].sprite.animId == KNIGHT && o && o->base.header.kind == 1 && o->type == OBJ_DARK_META_KNIGHT)
            knight = o;
    }
    if (!knight)
        return;
    if (knight->base.x == 0x6000 && knight->base.y >> 8 <= LEDGE_Y) {
        on = 0; // the place he has come from, or the one he goes back to
        x = knight->unk85 ? 0x19F : 0x1B3;
        y = 0x119;
    } else {
        on = knight->unk85 ? 2 : 1;
        x = 0x60;
        y = LEDGE_Y;
        if (y - v->y < 4)
            return; // nothing of him but his feet would come and go in the corner
    }
    for (i = 0; i < displayed && sNotes.count < NOTES; i++) {
        int part = sNotes.note[i].sprite.animId - KNIGHT;

        if (part != 0 && part != 1)
            continue;
        n = sNotes.note[i];
        n.sprite.x += x - (knight->base.x >> 8);
        n.sprite.y += y - (knight->base.y >> 8);
        n.sprite.variant = pose[on][part].variant;
        n.sprite.animCursor = pose[on][part].cursor;
        n.sprite.unk4 = pose[on][part].frame;
        n.sprite.unk8 = (n.sprite.unk8 & ~0x400) | (on ? 0x400 : 0);
        sNotes.note[sNotes.count++] = n;
    }
}

// The original does not show how he drops, so he stands there from the start.
static int OnLedge(const struct View *v, const struct Note *n)
{
    int y = n->sprite.y - n->off_y - gUnk_0203AD18[1] + (v->level->viewportPosition.y >> 8);

    return v->level->currentRoom == KNIGHT_ROOM && v->level->unk1EC == 3 && (n->sprite.animId | 1) == (KNIGHT | 1)
        && y >= LEDGE_Y - 9 && y < LEDGE_Y ? LEDGE_Y - y : 0;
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

// The order in which the game puts sprites into OAM: 32 lists for new ones, then 32 for kept ones. The Kirbys that it does
// not display come first in their list, as they do when it displays them: before what they ride on or carry.
static void SortNotes(s16 *head, s16 *next, int displayed)
{
    s16 tail[64];
    int i, k, order, added = sNotes.count - displayed;

    memset(head, -1, 64 * sizeof *head);
    for (k = 0; k < sNotes.count; k++) {
        i = k < added ? displayed + k : k - added;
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

// A Laser Ball flies at the player as soon as the original creates it, so the original has none that waits. The wide picture
// shows one waiting (PortWaits), and it would hang there like a picture of itself. So it is drawn as it steers by its own rule,
// as if the player went one step of 4 pixels up and down each time that it looks for him, every 32 frames: 51/256 of a pixel
// faster in each frame, up to one pixel, and 56/256 slower at the end. Every console draws it alike, by the counter of the
// game. In the original view, and after its first 16 pixels, it is where it belongs.
#define HOVER_FADE 16
static int Hovering(const struct View *v, const struct Note *n)
{
    static const s16 kStep[] = { 561, 459, 306, 102, -153, -352, -495, -582, -613 }; // 256ths of a pixel
    const struct Object *o = (const void *)n->object;
    int x, y, out, most, i;

    if (!GameMemory(n->object, sizeof *o) || n->at != &o->base.sprite || o->base.header.kind != 1 || o->type != OBJ_LASER_BALL
        || !InRom(o->objTemplate, sizeof *o->objTemplate) || o->objTemplate->subtype1 != 0) // the others stand in the original too
        return 0;
    if (o->unk80 <= 0 || o->base.flags & 0x1000000 || o->base.unkC & 0x400) // hit or caught
        return 0;
    x = o->base.x >> 8;
    y = o->base.y >> 8;
    most = HOVER_FADE - max(abs(x - o->objTemplate->x), abs(y - o->objTemplate->y));
    x -= v->cam_x;
    y -= v->cam_y;
    out = max(max(-x, x - SCREEN_W), max(-y, y - SCREEN_H));
    most = min(most, out);
    if (most <= 0)
        return 0;
    i = min(gUnk_0203AD40 & 31, (u32)(sizeof kStep / sizeof *kStep - 1));
    i = gUnk_0203AD40 & 32 ? -kStep[i] : kStep[i];
    return (i * most / HOVER_FADE + 128) >> 8;
}

// In some scenes something waits, stops or changes just outside the original view. Near its edge it is moved away from
// the middle, more and more, so that it is outside the wide picture there. In the original view it is where it belongs.
#define STAR 0x2DE // of a Kirby; both are at the same place and so are moved alike
#define MIRROR 0x399 // of Dark Mind
static const struct Outside {
    u16 room, anim;
    s8 out;    // pixels outside the original view, where it stops
    s8 size;   // half of its size, roughly
    s8 in;     // pixels inside, where it begins to be moved
    u8 when;   // 0: always, 1: while the player's Kirby is part of a scene, 2: while it flies in on its star
} kOutside[] = {
    { 738, 0x33D, 22, 22, 8, 0 },  // the head of Mega Titan, before it fights alone
    { 918, 0x29C, 32, 12, 16, 1 }, // the star after the second form of Dark Mind, far away
    { 918, STAR, 32, 20, 16, 1 },  // and near
    { 918, MIRROR, 12, 30, -4, 0 },
    { 919, STAR, 40, 20, 8, 2 },   // the flight to his last form
    { 919, 0x39C, 28, 26, 20, 2 },
};

// A Kirby or what he has in his hands.
static bool32 WithKirby(const struct Sprite *at)
{
    const struct ObjectBase *o = (const void *)((uintptr_t)at - offsetof(struct ObjectBase, sprite));
    int slot;

    if (OfKirby(at, &slot))
        return TRUE;
    // Only the game's objects, not the notes of this file.
    if ((uintptr_t)at < 0x02000100 || (uintptr_t)at >= 0x03008000 || o->header.kind != 2)
        return FALSE;
    return OfKirby(o->parent, &slot) && o->parent == &gKirbys[slot] && o->x == gKirbys[slot].base.x && o->y == gKirbys[slot].base.y;
}

static int Outwards(const struct Outside *o, int out, int margin)
{
    int range = o->out + o->in, more = margin + o->size - o->out;

    out += o->in;
    if (out <= 0 || more <= 0)
        return 0;
    if (out > range)
        out = range;
    return more * out * out / (range * range);
}

// The mirrors of Dark Mind's second form rush through the original view again and again, and change their height as soon as
// they are 12 pixels outside of it. How far they are on their way out of the picture for that, in 256ths.
#define MIRROR_REST 28 // frames after going round in circles
static int MirrorOutside(const struct Sprite *at)
{
    const struct DarkMindMirror *m = (const void *)((uintptr_t)at - offsetof(struct DarkMindMirror, unk0.base.sprite));
    const struct DarkMindForm2 *mind;
    int i;

    for (i = 0; i < 2; i++, m = (const void *)((uintptr_t)at - offsetof(struct DarkMindMirror, unkB4))) {
        if (m->unk0.type != OBJ_DARK_MIND_MIRROR)
            continue;
        mind = m->unk0.base.parent;
        if ((uintptr_t)mind < 0x02000000 || (uintptr_t)mind >= 0x02040000 || (mind->unkFC != m && mind->unk100 != m))
            continue;
        if (mind->unk126 < 3 || mind->unk126 > 5)
            return 0; // no such attack
        if (m->unk0.unk91 == -3) // from side to side, and up at the end
            return m->unk0.unk83 == 0 || m->unk0.unk83 == 2 ? 256 : 0;
        if (m->unk0.unk83 || m->unk0.base.counter > MIRROR_REST)
            return 0;
        i = MIRROR_REST - m->unk0.base.counter;
        return 256 * i * i / (MIRROR_REST * MIRROR_REST);
    }
    return 0;
}

// x, y: in the original view. left, top: of that view in the picture. at: where the game has the sprite.
static void MoveOutside(int anim, const struct Sprite *at, int x, int y, int left, int top, int *dx, int *dy)
{
    const struct ObjectBase *k = &gKirbys[gLocalPlayerId].base;
    int i;

    x -= gUnk_0203AD18[0];
    y -= gUnk_0203AD18[1];

    for (i = 0; i < (int)(sizeof kOutside / sizeof *kOutside); i++) {
        const struct Outside *o = &kOutside[i];

        if (o->room != gCurLevelInfo[gLocalPlayerId].currentRoom || (anim != o->anim && (o->anim != STAR || !WithKirby(at))))
            continue;
        if ((o->when == 1 && !(k->flags & 0x1000000)) || (o->when == 2 && !(k->unkC & 0x2000)))
            continue;
        if (o->anim == MIRROR) {
            int part = MirrorOutside(at);

            *dx += (Outwards(o, x - SCREEN_W, PPU_WIDE_W - SCREEN_W - left) - Outwards(o, -x, left)) * part / 256;
            return;
        }
        *dx += Outwards(o, x - SCREEN_W, PPU_WIDE_W - SCREEN_W - left) - Outwards(o, -x, left);
        *dy += Outwards(o, y - SCREEN_H, PPU_WIDE_H - SCREEN_H - top) - Outwards(o, -y, top);
        return;
    }
}

// ---- Doors behind an invisible wall ---------------------------------------------------------------

// A fight locks the camera and the players in a part of the room. The original view ends there, the wide one goes on, and a
// mirror door in it would invite a player who cannot get there. So it is not drawn. When it can be reached again, it appears
// with the sparkle that the original has for a door that appears or goes, and goes with it too. Only the picture knows of it.
#define SPARKLE 0x2B4      // as sub_0811A15C and sub_0811A234 make it
#define SPARKLE_PICTURES 6 // one in each frame, and the last one twice
#define LIMITS 32          // more than SPARKLE_PICTURES + 1 and the frames of a rollback, a power of 2
#define QUAKE 0x800        // the camera shakes by up to 8 pixels
static struct Limits {
    u32 frame;
    u16 room;
    s16 left, top, right, bottom; // where the player can go, in the room
    s16 cam_x, cam_y;             // without the shaking of a quake
} sLimits[LIMITS];

// In every simulated frame. After a rollback the replayed frames put right what a wrong guess has left here.
static void NoteLimits(void)
{
    const struct LevelInfo *l = &gCurLevelInfo[gLocalPlayerId];
    u32 now = PortFrameNumber();
    const struct Limits *was = &sLimits[(now - 1) % LIMITS];
    struct Limits *n = &sLimits[now % LIMITS];
    const struct S32Vec2 *cam;
    bool32 shakes;

    if (gKirbys[gLocalPlayerId].hp <= 0 && was->frame == now - 1 && was->room == l->currentRoom) {
        *n = *was; // the game gives the room free for a player who has lost, but no door comes for that
    } else {
        n->left = l->unkA0 >> 8;
        n->top = l->unkA4 >> 8;
        n->right = l->unkA8 >> 8;
        n->bottom = l->unkAC >> 8;
    }
    n->frame = now;
    n->room = l->currentRoom;
    // The place without the shaking is that of the frame before when the camera jumps.
    shakes = abs(l->viewportPosition.x - l->viewportPositionUnmodified.x) <= QUAKE && abs(l->viewportPosition.y - l->viewportPositionUnmodified.y) <= QUAKE;
    cam = shakes ? &l->viewportPositionUnmodified : &l->viewportPosition;
    n->cam_x = cam->x >> 8;
    n->cam_y = cam->y >> 8;
}

static const struct MirrorDoor *DoorAt(uintptr_t a)
{
    const struct MirrorDoor *d = (const void *)a;

    return GameMemory(a, sizeof *d) && d->obj.base.header.kind == 1 && d->obj.type == OBJ_DOOR ? d : NULL;
}

static bool32 DoorWithin(const struct MirrorDoor *d, int left, int top, int right, int bottom)
{
    int x = d->obj.base.x >> 8, y = d->obj.base.y >> 8;

    return x + 16 > left && x - 16 < right && y + 8 > top && y - 40 < bottom;
}

// So many frames ago: could the player not get there, and did the original not show it? -1: not known.
static int DoorWasOut(const struct MirrorDoor *d, u32 ago)
{
    u32 frame = PortFrameNumber() - ago;
    const struct Limits *n = &sLimits[frame % LIMITS];

    if (n->frame != frame || n->room != gCurLevelInfo[gLocalPlayerId].currentRoom)
        return -1;
    return !DoorWithin(d, n->left, n->top, n->right, n->bottom)
        && !DoorWithin(d, n->cam_x, n->cam_y, n->cam_x + SCREEN_W, n->cam_y + SCREEN_H);
}

static void NoteSparkles(int displayed)
{
    static struct Note n;
    int i, k;

    for (i = 0; i < displayed && sNotes.count < NOTES; i++) {
        const struct MirrorDoor *d = DoorAt(sNotes.note[i].object);
        int out, before;

        if (!d || sNotes.note[i].at != &d->obj.base.sprite)
            continue;
        out = DoorWasOut(d, 0);
        for (k = 0; k <= SPARKLE_PICTURES; k++) {
            before = DoorWasOut(d, k + 1);
            if (before != out)
                break;
        }
        if (k > SPARKLE_PICTURES || before < 0)
            continue;
        n = sNotes.note[i];
        n.at = NULL;
        n.object = 0;
        n.sprite.tilesVram = 0x6012000;
        n.sprite.unk4 = min(k, SPARKLE_PICTURES - 1);
        n.sprite.animCursor = 8 + 2 * n.sprite.unk4; // in the ROM's animation, behind that picture
        n.sprite.unk8 = 0xC2000;
        n.sprite.y -= 0x10;
        n.sprite.animId = SPARKLE;
        n.sprite.variant = 0;
        n.sprite.unk14 = 0xC * 0x40;
        n.sprite.palId = 0xF;
        sNotes.note[sNotes.count++] = n;
    }
}

// The door itself and what shines in it.
static bool32 BehindTheWall(const struct Note *n)
{
    uintptr_t o = n->object;
    const struct MirrorDoor *d;

    if (GameMemory(o, sizeof(struct EffectObject)) && ((const struct ObjectHeader *)o)->kind == 3)
        o = (uintptr_t)((const struct EffectObject *)o)->parent;
    d = DoorAt(o);
    return d && DoorWasOut(d, 0) == 1;
}

// ---- Enemies inside the ground around the room ---------------------------------------------------

// Nothing stops an enemy at the end of a room: one that hops or is hit there can go on, and may stay, and its shots fly on.
// The original never shows what lies there. The wide picture has ground there, so what is inside it is behind it. Not for the
// bosses, whose attacks go through the whole picture, and not for what a Kirby does.
static bool32 IsEnemy(uintptr_t a)
{
    const struct Object *o = (const void *)a;

    return GameMemory(a, sizeof *o) && o->base.header.kind == 1 && ObjType0To37(o);
}

// The enemy or the shot that the sprite belongs to, or NULL.
static const struct ObjectBase *OfEnemy(const struct Note *n)
{
    uintptr_t at = n->object, parent;
    const struct ObjectBase *o;

    if (GameMemory(at, sizeof(struct EffectObject)) && ((const struct ObjectHeader *)at)->kind == 3)
        at = (uintptr_t)((const struct EffectObject *)at)->parent;
    if (IsEnemy(at))
        return (const void *)at;
    o = (const void *)at;
    if (!GameMemory(at, sizeof *o) || o->header.kind != 2)
        return NULL;
    // An enemy can be gone before its shot. A Kirby never is.
    parent = (uintptr_t)o->parent;
    if (parent >= (uintptr_t)gKirbys && parent < (uintptr_t)&gKirbys[4])
        return NULL;
    return GameMemory(parent, sizeof(struct Object)) && ((const struct ObjectHeader *)parent)->kind == 1 && !IsEnemy(parent) ? NULL : o;
}

// Places in room pixels. Beyond the room's end, not in the room itself.
static bool32 Beyond(int x, int y) { return x < 0 || x >= sGround.w * 8 || y < 0; }
static bool32 InGround(int x, int y) { return Beyond(x, y) && PpuWideAroundSolid(x >> 3, y >> 3); }

static bool32 BodyInGround(const struct ObjectBase *o)
{
    int x = o->x >> 8, y = o->y >> 8, x1 = x + o->unk3E, y1 = y + o->unk3F, i, k;

    for (k = y + o->unk3D; k < y1; k = (k | 7) + 1)
        for (i = x + o->unk3C; i < x1; i = (i | 7) + 1)
            if (InGround(i, k))
                return TRUE;
    return FALSE;
}

// Where the ground has a colour: x, y in the picture.
static bool32 GroundPixel(int x, int y)
{
    u16 cnt = sScene.io[7], e;
    const u8 *tile = sScene.vram + (cnt >> 2 & 3) * 0x4000;

    x += sScene.room.fine_x;
    y += sScene.room.fine_y;
    if (x < 0 || y < 0 || x >> 3 >= PPU_WIDE_COLS || y >> 3 >= PPU_WIDE_ROWS)
        return FALSE;
    e = sScene.room.cell[y >> 3][x >> 3];
    x = e & 0x400 ? 7 - (x & 7) : x & 7;
    y = e & 0x800 ? 7 - (y & 7) : y & 7;
    if (cnt & 0x80)
        return tile[(e & 0x3FF) * 64 + y * 8 + x] != 0;
    return (tile[(e & 0x3FF) * 32 + y * 4 + x / 2] >> (x & 1) * 4 & 15) != 0;
}

// The sprites of an enemy from number `first` on: without what the ground covers. What is left of it in the outermost pixels of
// the room, which the original never shows, does not stay there alone.
static void CoverEnemy(const struct View *v, int first)
{
    int room_x = sGround.x * 8 + sScene.room.fine_x, room_y = sGround.y * 8 + sScene.room.fine_y, i, x, y, to = first;
    bool32 left = FALSE;

    for (i = first; i < sScene.sprites; i++) {
        PpuWideSprite *s = &sScene.sprite[i];
        const u8 *size = kSize[s->a0 >> 14 << 2 | s->a1 >> 14];
        int w = size[0], h = size[1], deep = s->a0 & 0x2000 ? 2 : 1, line = w * deep / 2, bytes = line * h; // line: of a row of pixels
        int from = (s->a2 & 0x3FF) * 32;
        u8 *tiles;

        if (s->a0 & 0x100) { // turned or enlarged: by its middle
            int half = s->a0 & 0x200 ? 1 : 0;

            x = s->x + (w << half) / 2 + room_x;
            y = s->y + (h << half) / 2 + room_y;
            if (!InGround(x, y)) {
                left = TRUE;
                sScene.sprite[to++] = *s;
            }
            continue;
        }
        tiles = ArenaTake(bytes);
        if (!tiles) {
            left = TRUE;
            sScene.sprite[to++] = *s;
            continue;
        }
        memset(tiles, 0, bytes);
        if (from < s->tile_count * 32)
            memcpy(tiles, s->tiles + from, min(bytes, s->tile_count * 32 - from));
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                int tx = s->a1 & 0x1000 ? w - 1 - x : x, ty = s->a1 & 0x2000 ? h - 1 - y : y;
                u8 *p = tiles + (ty >> 3) * line * 8 + (tx >> 3) * 32 * deep + (ty & 7) * 4 * deep + (deep == 2 ? tx & 7 : (tx & 7) >> 1);
                u8 mask = deep == 2 ? 0xFF : tx & 1 ? 0xF0 : 0x0F;
                int px = s->x + x, py = s->y + y, rx = px + room_x, ry = py + room_y;

                if (!(*p & mask) || px < 0 || py < 0 || px >= v->w || py >= v->h)
                    continue;
                if (px >= v->left && px < v->left + SCREEN_W && py >= v->top && py < v->top + SCREEN_H)
                    left = TRUE; // the original shows it
                else if (InGround(rx, ry) && GroundPixel(px, py))
                    *p &= ~mask;
                else if (Beyond(rx, ry) || (rx >= EDGE_LEFT && rx < sGround.w * 8 - EDGE_RIGHT && ry >= EDGE_TOP))
                    left = TRUE;
            }
        sScene.sprite[to] = *s;
        sScene.sprite[to].tiles = tiles;
        sScene.sprite[to].a2 &= ~0x3FF;
        sScene.sprite[to++].tile_count = bytes / 32;
    }
    sScene.sprites = left ? to : first;
}

// After the goal game the star flies away with the Kirbys on it, up out of the original view, and waits 32 pixels above it until
// they jump off. There the wide picture would still show half of it, so on its way it gets further ahead.
#define GOAL_ROOM 980 // and the next two
#define GONE_AT 32
#define GONE_MORE 36
static int FliesAway(const struct View *v, const struct Note *n)
{
    int slot, y = n->sprite.y - n->off_y - gUnk_0203AD18[1];

    if (v->level->currentRoom < GOAL_ROOM || v->level->currentRoom > GOAL_ROOM + 2 || y >= 0
        || (n->sprite.animId != STAR && !(OfKirby(n->at, &slot) && (gKirbys[slot].animationIndex == 90 || gKirbys[slot].animationIndex == 91)))) // sitting on it
        return 0;
    y = min(-y, GONE_AT);
    return GONE_MORE * y * y / (GONE_AT * GONE_AT);
}

// The seconds left in the goal game stand in the lower right corner of the screen, but the display knows nothing of them.
#define SECONDS 0x2E6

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
            NoteHiddenKirby(&gKirbys[i], displayed);
    NoteOtherKnight(v, displayed);
    NoteSparkles(displayed);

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
            const struct ObjectBase *enemy;
            int kind, slot, from, dx = v->left, dy = v->top;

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
            } else if (BehindTheWall(n) && !gWideTestWorldOnly) {
                int before = sScene.sprites;

                if (p.seen) // for the comparison with OAM only
                    trouble = AddSprite(n, &p, dx, dy, NULL, 0, &check);
                sScene.sprites = before;
                continue;
            } else if (!p.seen || i >= displayed) {
                if (gWideTestWorldOnly)
                    continue;
                bool32 listed = n->sprite.unk4 >> 28 == 1;

                sWide.stats.culled++;
                if (OfKirby(n->at, &slot) ? (n->sprite.unk8 & 0x80000) != 0 : i >= displayed)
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
            dy += Hovering(v, n) - Waiting(v, n);
            MoveOutside(n->sprite.animId, n->at, n->sprite.x - n->off_x, n->sprite.y - n->off_y, v->left, v->top, &dx, &dy);
            dy += OnLedge(v, n) - FliesAway(v, n);
            if (n->sprite.animId == SECONDS) {
                dx = v->w - SCREEN_W;
                dy = v->h - SCREEN_H;
            }
            if (OfKirby(n->at, &slot) && n->at == &gKirbys[slot].base.sprite)
                PpuPaintsPlace(slot, n->sprite.x - n->off_x + dx, n->sprite.y - n->off_y + dy);
            from = sScene.sprites;
            trouble = AddSprite(n, &p, dx, dy, tiles, count, i < displayed ? &check : NULL);
#ifdef PPU_WIDE_TEST
            if (!gWideTestNoCover)
#endif
            if (sGround.there && !trouble && !check.display && (enemy = OfEnemy(n)) != NULL && BodyInGround(enemy))
                CoverEnemy(v, from);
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
    sScene.sheens = c->sheens;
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
    // A smaller room is in the middle, or stands on the lower edge. That is where the original's camera ends as well: right
    // below lies what fell down a pit, and Kirby dies there.
    if (v.most_x < v.least_x)
        v.least_x = v.most_x = (v.level->roomWidth - v.w) / 2;
    if (v.most_y < v.least_y)
        v.least_y = v.most_y = v.level->roomHeight - EDGE_BOTTOM - v.h;
    if (v.sky)
        v.least_y = v.most_y = v.cam_y - (v.h - SCREEN_H) / 2;
    v.held_x = v.x == v.least_x || v.x == v.most_x;
    v.held_y = v.y == v.least_y || v.y == v.most_y;
    v.left = v.cam_x - v.x;
    v.top = v.cam_y - v.y;

    FillScene(c);
    trouble = 0;
    if (sScene.io[0] & 0x800)
        trouble = BuildRoom(&v);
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

void PpuWideMoveOutside(const struct Sprite *s, int *dx, int *dy)
{
    MoveOutside(s->animId, sPlacing, s->x, s->y, *dx, *dy, dx, dy);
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
#ifdef PPU_WIDE_TEST
        sDrawnCount = 0;
        sDrawnView[0] = -s->left;
        sDrawnView[1] = -s->top;
        sDrawnView[2] = sDrawnView[3] = -1;
#endif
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
#ifdef PPU_WIDE_TEST
                    if (!PpuWideDisplaySprite(&n->sprite)) {
                        sDrawn[sDrawnCount].at = n->at;
                        sDrawn[sDrawnCount].x = n->sprite.x + dx;
                        sDrawn[sDrawnCount++].y = n->sprite.y + dy;
                    }
#endif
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
        out->middle_x = out->x + kSize[(o[0] >> 14 << 2 | o[1] >> 14) % 12][0] / 2;
        out->middle_y = out->y + kSize[(o[0] >> 14 << 2 | o[1] >> 14) % 12][1] / 2;
        sScene.sprites++;
    }
}

// Returns whether the scene still has to be drawn.
static bool32 DrawScreen(const PpuCapture *c, bool32 in_room)
{
    PpuWideScreen s = { c, PortFrameNumber(), !sWide.now || sWide.room, in_room, &sScene, sOut, sStride,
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
    NoteLimits();
    GlideDraw();
    PpuPaints(c, GameplayScreen(c), sWide.on);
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
    (sWide.draw ? sWide.draw : DrawHere)(f, sOut, sStride, PPU_WIDE_H);
    return 1;
}

// After every simulated frame, drawn or not.
static void FrameEnd(void)
{
    NotesEnd();
    NoteLimits();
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
void PpuWideSetOutput(uint16_t *out, size_t stride)
{
    sOut = out ? out : sPixels;
    sStride = out ? stride : PPU_WIDE_W;
}

void PpuWideSetDraw(PpuWideDraw *draw) { sWide.draw = draw; }
#ifdef PPU_WIDE_TEST
int PpuWideTestIsRoom(void) { return sWide.now && sWide.room; }
int PpuWideTestNotes(void) { return sNotes.count; }
// Whether there is ground beyond the room's end, or in the outermost tile, in the picture at x, y.
bool PpuWideTestGround(int x, int y)
{
    return sGround.there && PpuWideAroundSolid(sGround.x + ((x + sScene.room.fine_x) >> 3), sGround.y + ((y + sScene.room.fine_y) >> 3));
}
void PpuWideTestNotesBegin(void) { NotesBegin(); }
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
        out->pixels = sOut;
        out->stride = (int)sStride;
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

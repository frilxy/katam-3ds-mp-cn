// Frames without a picture only count the parts of the sprites, see "The game displays a sprite" in ppu_wide_game.c.
// Random sprites from the ROM's animations, displayed both ways: the same sprites, tiles to load and number of parts
// after each of them, and the same OAM when a menu opens in the middle of the frame.
#include <stdio.h>
#include <string.h>
#include "global.h"
#include "main.h"
#include "data.h"
#include "sprite.h"
#include "port/backend.h"

#define MOST 230 // more than are noted in a frame
extern int gWideTestAlwaysList;
void PpuWideTestNotesBegin(void);
void DrawToOamBuffer(void);

static struct { u16 anim; u32 index; } sPictures[20000];
static int sPictureCount;
static u32 sRandom;
static u32 Random(u32 n)
{
    sRandom ^= sRandom << 13, sRandom ^= sRandom >> 17, sRandom ^= sRandom << 5;
    return sRandom % n;
}

static bool32 Rom(const void *p) { return (u32)p >= 0x08000000 && (u32)p < 0x08FFFF00 && !((u32)p & 3); }

// The other kind of picture, with a list of tiles to load. The ROM has none, and no such lists. What lies there read as
// such a picture is good enough if its list would be in or behind video memory, which nothing changes here.
static struct { u16 anim; u32 index; } sListed[1000];
static int sListedCount;
static bool32 Listed(u16 anim, u32 index)
{
    const struct SpriteAttributes_Full *f = &gSpriteTables->attrs[anim].full[index];
    u32 list;

    if (!Rom(f) || f->sub.numSubframes > 64 || !(f->unkC >> 24))
        return FALSE;
    list = (u32)(gSpriteTables->unk18 + (f->unkC & 0xFFFFFF));
    return list >= 0x06000000 && list < 0x06FFF000;
}

static void Collect(void)
{
    static const u8 words[] = { 0, 3, 3, 2, 1, 2, 3, 2, 3, 2, 4, 2, 2 }; // by command number
    const struct SpriteTables *t = gSpriteTables;
    int anim, variant, at;

    for (anim = 0; anim < 0x3A0 && sPictureCount < 19000; anim++) {
        const union AnimCmd *v = t->anims[anim];

        for (at = 0; at < 1000 && sListedCount < 1000; at++)
            if (Listed(anim, at)) {
                sListed[sListedCount].anim = anim;
                sListed[sListedCount++].index = at | 0x10000000;
            }

        for (variant = 0; variant < 32 && Rom(v) && Rom(v[variant].words); variant++) {
            const s32 *w = v[variant].words;

            if (Rom(t->anims[anim + 1]) && v + variant >= t->anims[anim + 1])
                break;
            for (at = 0; at < 200 && w[at] >= -12; at += w[at] >= 0 ? 2 : words[-w[at]]) {
                if (w[at] >= 0 && sPictureCount < 20000) {
                    sPictures[sPictureCount].anim = anim;
                    sPictures[sPictureCount++].index = w[at + 1];
                }
                if (w[at] == -4 || w[at] == -3)
                    break;
            }
        }
    }
}

struct Result {
    struct Sprite s[MOST];
    u8 parts[MOST], queue[0x300], at, count, kept, heads[64];
    u16 oam[0x200];
};

static void Frame(struct Result *r, const struct Sprite *from, int n, const s16 (*scroll)[2], int menu)
{
    int i;

    memcpy(r->s, from, n * sizeof *from);
    gUnk_030024F0 = gUnk_03003A00 = gUnk_030039A4 = 0;
    memset(gUnk_03002450, 0xFF, 32);
    memset(gUnk_03006080, 0xFF, 32);
    memset(gUnk_03002EC0, 0, 0x300);
    for (i = 0; i < 0x200; i++)
        gOamBuffer[i] = 0x200;
    gMainFlags &= ~0x4C00;
    PpuWideTestNotesBegin();
    for (i = 0; i < n; i++) {
        if (i == menu)
            gMainFlags |= 0x400;
        gUnk_030023F4.unk0 = scroll[i / 50][0];
        gUnk_030023F4.unk2 = scroll[i / 50][1];
        (r->s[i].unk16 & 1 ? sub_081564D8 : DisplaySprite)(&r->s[i]);
        r->parts[i] = gUnk_030024F0;
    }
    if (menu >= n)
        gMainFlags |= menu == n ? 0x400 : 0;
    DrawToOamBuffer();
    r->count = gUnk_030024F0;
    r->at = gUnk_030039A4;
    r->kept = gUnk_03003A00;
    memcpy(r->queue, gUnk_03002EC0, 0x300);
    memcpy(r->heads, gUnk_03002450, 32);
    memcpy(r->heads + 32, gUnk_03006080, 32);
    memcpy(r->oam, gOamBuffer, 0x400);
}

// Overwrites the game's state. Returns the number of the first frame that differs, or 0. info: what was covered.
int WideTestList(int seed, int frames, int *info)
{
    static struct Sprite from[MOST];
    static struct Result a, b;
    int f, i;

    if (!sPictureCount)
        Collect();
    memset(info, 0, 8 * sizeof *info);
    info[0] = sPictureCount;
    sRandom = seed * 2654435761u | 1;
    PortSetRenderEnabled(0);
    for (f = 1; f <= frames; f++) {
        int n = Random(4) ? 1 + Random(40) : 1 + Random(MOST), menu = Random(3) ? MOST + 1 : (int)Random(n + 1), noted = 0;
        s16 scroll[5][2];

        memset(&a, 0, sizeof a);
        memset(&b, 0, sizeof b);
        for (i = 0; i < 5; i++)
            scroll[i][0] = Random(400), scroll[i][1] = Random(300);
        for (i = 0; i < n; i++) {
            struct Sprite *s = &from[i];
            int p = Random(sPictureCount), near = Random(8) != 0;

            memset(s, 0, sizeof *s);
            s->animId = sPictures[p].anim;
            s->unk4 = Random(50) ? sPictures[p].index : ~0u;
            if (sListedCount && !Random(8)) {
                s->animId = sListed[p % sListedCount].anim;
                s->unk4 = sListed[p % sListedCount].index;
            }
            s->unk8 = (Random(0x10000) & 0xFDFF) | Random(2) * 0x20000 | Random(4) / 3 * 0x4000000;
            s->x = near ? (int)Random(340) - 50 : (int)Random(0x10000) - 0x8000;
            s->y = near ? (int)Random(260) - 50 : (int)Random(0x10000) - 0x8000;
            if (s->unk8 & 0x20000)
                s->x += scroll[i / 50][0], s->y += scroll[i / 50][1];
            s->unk14 = Random(0x800);
            s->unk16 = Random(2); // sub_081564D8 or DisplaySprite
            s->palId = Random(16);
            s->unk1D = Random(256);
            s->numSubframes = Random(256);
            s->tilesVram = 0x06010000 + Random(0x400) * 32;
            noted += s->unk4 != ~0u;
            info[1] += s->unk4 >> 28 == 1 && s->unk8 & 0x4000000;
        }
        gWideTestAlwaysList = TRUE;
        Frame(&a, from, n, scroll, menu);
        gWideTestAlwaysList = FALSE;
        Frame(&b, from, n, scroll, menu);
        info[2] += a.parts[n - 1] == 128;
        info[3] += menu <= n;
        info[4] += noted > 200;
        info[5] += n;
        if (menu > n && noted <= 200) { // no list, so OAM is still empty
            for (i = 0; i < 0x200; i++)
                if (b.oam[i] != 0x200)
                    return f;
            memcpy(b.oam, a.oam, sizeof a.oam);
        }
        if (memcmp(&a, &b, sizeof a)) {
            for (i = 0; ((u8 *)&a)[i] == ((u8 *)&b)[i]; i++)
                ;
            printf("offset 0x%x of the result: %02x instead of %02x\n", i, ((u8 *)&b)[i], ((u8 *)&a)[i]);
            return f;
        }
    }
    return 0;
}

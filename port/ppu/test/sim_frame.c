// The ARM side of armsim -frame: everything that drawing a frame costs, in steps that the host times.
#include <string.h>
#include "global.h"
#include "sprite.h"
#include "port/port.h"
#include "port/backend.h"
#include "ppu_port.h"
#include "ppu_wide.h"
#include "ppu_wide_game.h"
#include "sim_map.h"
#include "video_conv.h"
#include "functions.h"
#include "kirby.h"
#include "treasures.h"

u8 sim_notes[200 * 64];
u32 sim_number, sim_picture;

void GameDisplaySprite(struct Sprite *s) { }
void Game_sub_081564D8(struct Sprite *s) { }
u32 PortFrameNumber(void) { return sim_number; }
static int drawn = 1;
int PortRenderEnabled(void) { return drawn; }
void PortUnimplemented(const char *w) { }
void PortDmaHBlank(int y) { }
// The recorded memory has function numbers of another build in it: step 0 replaces the display's.
void UpdateGameplayHud(void) { }
void UpdateBorrowLifeHud(void) { }
void UpdateGameOverHudIndicators(void) { }
void PortDispatchInterrupt(u32 f) { }
// GONE=1: as if the game had just removed all objects of the room.
void PpuWideAheadSimGone(void);
// What ppu_wide_ahead.c asks the game: about as much work as there.
u32 sub_080027E8(u32 kind, u16 bit, u8 level)
{
    const u8 *set = kind == 0 ? (const u8 *)gUnk_02023358[level] : kind == 1 ? (const u8 *)gUnk_02023368 : (const u8 *)gUnk_02028BF0;

    return kind > 2 ? 0 : set[bit >> 3] >> (bit & 7) & 1;
}
u32 *GetStateSlot(enum StateSlotScope scope, u8 id, u8 level)
{
    return id + (scope == STATE_SLOT_ROOM ? gUnk_02023388[level] : scope == STATE_SLOT_SESSION ? gUnk_02023488 : gUnk_02028C10);
}
bool32 HasChest(u8 id) { return gTreasures.chestFields[id >> 3] >> (id & 7) & 1; }
u16 Sqrt(u32 n)
{
    u32 root = 0, bit;

    for (bit = 0x8000; bit; bit >>= 1)
        if ((root | bit) * (root | bit) <= n)
            root |= bit;
    return root;
}
u16 NumShardsCollected(void) { return __builtin_popcount(gTreasures.shardField & 0xFF); }
struct Kirby *FindTargetKirby(struct ObjectBase *o) // the nearest one in the room
{
    struct Kirby *best = &gKirbys[0];
    u32 least = ~0u;
    int i;

    for (i = 0; i < gNumKirbys; i++) {
        struct Kirby *k = &gKirbys[i];
        u32 away = abs(k->base.x - o->x) + abs(k->base.y - o->y);

        if (k->base.roomId == o->roomId && !(k->base.unkC & 0x8000) && away < least) {
            least = away;
            best = k;
        }
    }
    return best;
}
void DisplaySprite(struct Sprite *s);
void PpuWideTestSetNotes(const void *list, int count, int kept, u32 frame);

// The picture in two halves, as two cores would draw it: here one after the other, each timed.
static u64 work[2][PPU_WIDE_WORK_MAX / 8];
static u16 texture[VTEX_WIDE_BYTES / 2] __attribute__((aligned(32)));
static __attribute__((noinline)) void sim_half(const PpuWideFrame *f, uint16_t *out, size_t stride, int lines, int k)
{
    ppu_wide_work_begin((void *)work[k], f);
    ppu_wide_lines((void *)work[k], f, k * lines / 2, (k + 1) * lines / 2, out, stride);
}
__attribute__((noinline)) void sim_upper(const PpuWideFrame *f, uint16_t *out, size_t stride, int lines) { sim_half(f, out, stride, lines, 0); __asm__(""); }
__attribute__((noinline)) void sim_lower(const PpuWideFrame *f, uint16_t *out, size_t stride, int lines) { sim_half(f, out, stride, lines, 1); __asm__(""); }
static void Halves(const PpuWideFrame *f, uint16_t *out, size_t stride, int lines)
{
    sim_upper(f, out, stride, lines);
    sim_lower(f, out, stride, lines);
}

int sim_entry(int step, int count, int size)
{
    WidePicture p;
    int i;

    switch (step) {
    case 0: // not timed
        PpuWideInit();
        if (gGameplayHudTask)
            gGameplayHudTask->main = UpdateGameplayHud;
        PpuWideSet(TRUE);
        break;
    case 1:
        for (i = 0; i < count; i++)
            DisplaySprite((struct Sprite *)(sim_notes + i * size + 4));
        break;
    case 2:
        PortRenderFrame();
        break;
    case 3: // not timed
        PpuWidePicture(&p);
        sim_picture = (u32)p.pixels;
        return p.width;
    case 4: // not timed
        PpuWideSet(FALSE);
        break;
    case 5: // not timed: the list with the addresses of the sprites, which step 1 cannot know
        PpuWideTestSetNotes(sim_notes, count, size, sim_number);
        break;
    case 7: // not timed
        PpuWideSetDraw(count ? Halves : NULL);
        break;
    case 8: // the console's conversion of the picture to a texture
        PpuWidePicture(&p);
        if (p.width == PPU_WIDE_W)
            video_tile_wide(p.pixels, p.width, p.height, p.stride, texture);
        else
            video_tile(PpuPortPicture(NULL), texture);
        break;
    case 6: // not timed: the next frame, replayed with the wide view on
        drawn = 0;
#ifdef SIM_GONE
        memset(gUnk_02023358, 0, sizeof gUnk_02023358);
        PpuWideAheadSimGone();
#endif
        sim_number++;
        PpuWideSet(TRUE);
        break;
    }
    return 0;
}

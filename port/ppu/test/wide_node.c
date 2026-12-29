// The node build's window on the wide view, for test/wide.js.
#include <string.h>
#include "../ppu_port.h"
#include "../ppu_wide.h"
#include "../ppu_wide_game.h"

static PpuCapture sCopy;
static PpuFrame sFrame;
static PpuWork sWork;
static uint32_t sClassic[240 * 160 / 2], sWorld[400 * 240 / 2];
static uint64_t sWideFrame[PPU_WIDE_FRAME_MAX / 8], sWideWork[PPU_WIDE_WORK_MAX / 8];
static PpuWideScene sSceneCopy;
static WidePicture sPicture;
int PpuWideTestIsRoom(void);

void WideTestInit(int on) { PpuWideInit(); PpuWideSet(on); }
void WideTestSet(int on) { PpuWideSet(on); }
// The game creates and removes objects by the wide picture (1), or by the original view (0), in rooms entered from now on.
extern unsigned char gPortWideView;
unsigned char gWideTestSession; // what level.c sees as gPortSession, see wide.mk
void WideTestRule(int wide) { gPortWideView = gWideTestSession = wide; }
void WideTestWorld(int on) { gWideTestWorldOnly = on == 1; gWideTestDisplayOnly = on == 2; } // 0: everything
const WidePicture *WideTestPicture(void) { PpuWidePicture(&sPicture); return &sPicture; }
const WideStats *WideTestStats(void) { return PpuWideStats(); }

// The classic picture of the frame drawn last.
const void *WideTestClassic(void) {
    const PpuCapture *c = PpuPortCapture();
    if (!c) return NULL;
    ppu_capture_draw(c, &sFrame, &sWork, 0, (uint16_t *)sClassic, 240);
    return sClassic;
}

const PpuSheens *WideTestSheens(void) { const PpuCapture *c = PpuPortCapture(); return c ? c->sheens : NULL; } // of the frame drawn last
const uint16_t *WideTestPalette(void) { const PpuCapture *c = PpuPortCapture(); return c ? c->pal : NULL; }

void PpuWideTestGlideClassic(PpuCapture *c);
// Draws the last frame both ways without background and display, and counts the pixels of the
// original view that differ. Needs WideTestWorld(1) before the frame.
int WideTestCompare(int *where) {
    const PpuCapture *c = PpuPortCapture();
    const uint32_t *hide = PpuWideStats()->display_oam;
    WidePicture p;
    int wrong = 0;
    PpuWidePicture(&p);
    if (p.reason != WIDE_OK) return -1;
    sCopy = *c;
    sSceneCopy = *PpuWideLastScene();
    PpuWideTestGlideClassic(&sCopy); // uses the scene
    for (int y = 0; y < 160; y++) sCopy.line[y].io[0] &= ~0x300;
    for (int i = 0; i < 128; i++)
        if (hide[i >> 5] >> (i & 31) & 1) sCopy.oam[i * 4] = 0x200;
    ppu_capture_draw(&sCopy, &sFrame, &sWork, 0, (uint16_t *)sClassic, 240);
    sSceneCopy.io[0] &= ~0x300;
    ppu_wide_begin((PpuWideFrame *)sWideFrame, &sSceneCopy);
    ppu_wide_work_begin((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame);
    ppu_wide_lines((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame, 0, 240, (uint16_t *)sWorld, 400);
    const uint16_t *a = (const uint16_t *)sClassic, *b = (const uint16_t *)sWorld;
    for (int y = 0; y < 160; y++)
        for (int x = 0; x < 240; x++)
            if (a[y * 240 + x] != b[(y + p.top) * 400 + x + p.left]) {
                if (!wrong++) *where = y << 16 | x;
            }
    return wrong;
}
// The lower part of the display against the original's: rows 14 to 19 of its tiles, and its sprites in the
// lower half (needs WideTestWorld(2)). The same pixels at the same distance from the lower edge, one tile from the sides, and
// nothing else there. Sprites count only without arrows, which have places of their own.
int WideTestBottom(int sprites, int *where) {
    const uint32_t *hide = PpuWideStats()->display_oam;
    const uint16_t *a = (const uint16_t *)sClassic, *b = (const uint16_t *)sWorld;
    int wrong = 0, layer = sprites ? 0x1000 : 0x200, used = 0;
    WidePicture p;
    PpuWidePicture(&p);
    if (p.reason != WIDE_OK || p.height != 240) return -1;
    sCopy = *PpuPortCapture();
    sSceneCopy = *PpuWideLastScene();
    sSceneCopy.io[0] = (uint16_t)((sSceneCopy.io[0] & ~0x1F00) | layer);
    sSceneCopy.io[40] = 0;
    for (int y = 0; y < 160; y++) sCopy.line[y].io[0] = sSceneCopy.io[0], sCopy.line[y].io[40] = 0;
    for (int i = 0; i < 128; i++)
        if (!(hide[i >> 5] >> (i & 31) & 1)) sCopy.oam[i * 4] = 0x200;
    ppu_capture_draw(&sCopy, &sFrame, &sWork, 0, (uint16_t *)sClassic, 240);
    ppu_wide_begin((PpuWideFrame *)sWideFrame, &sSceneCopy);
    ppu_wide_work_begin((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame);
    ppu_wide_lines((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame, 0, 240, (uint16_t *)sWorld, 400);
    for (int y = sprites ? 100 : 112; y < 160; y++)
        for (int x = 0; x < 400; x++) {
            int from = sprites ? x : x >= 8 && x < 160 ? x - 8 : x >= 304 && x < 392 ? x - 152 : -1;
            uint16_t want = from >= 0 && from < 240 ? a[y * 240 + from] : (sSceneCopy.pal[0] & 0x7FFF);
            used += want != (sSceneCopy.pal[0] & 0x7FFF);
            if (want != b[(y + 80) * 400 + x] && !wrong++) *where = y << 16 | x;
        }
    return wrong ? -2 - wrong : used;
}
const void *WideTestWorldPicture(void) { return sWorld; }

// Draws the frame that was simulated last, whether or not it was drawn then.
void PortRenderFrame(void);
void PortSetRenderEnabled(int on);
void WideTestRedraw(void) { PortSetRenderEnabled(1); PortRenderFrame(); }

#define U16(a) (*(const uint16_t *)(uintptr_t)(a))
#define U32(a) (*(const uint32_t *)(uintptr_t)(a))
// The room layer alone, against the simplest possible drawing of it: pixel by pixel from the
// game's map and tiles. Returns the number of differing pixels.
// Whether pieces of other rooms lie around the room.
int PpuWideAround(const void *level, const void *map, int w, int h);
int WideTestPieces(void) {
    uint32_t level = 0x02023530 + (U32(0x0203AD3C) & 3) * 0x668, bg = level + 0x100;
    return PpuWideAround((const void *)(uintptr_t)level, (const void *)(uintptr_t)U32(bg + 0x10), U16(bg + 0x14), U16(bg + 0x16));
}
int WideTestRoom(void) {
    uint32_t bg = 0x02023530 + (U32(0x0203AD3C) & 3) * 0x668 + 0x100;
    int w = U16(bg + 0x14), h = U16(bg + 0x16), wrong = 0;
    uint32_t map = U32(bg + 0x10), cnt = U16(0x0400000E), chars = 0x06000000 + (cnt >> 2 & 3) * 0x4000;
    WidePicture p;
    int pieces = WideTestPieces();
    bool sky = U16(bg - 0x100 + 0x5F8) == 919; // it goes round
    PpuWidePicture(&p);
    if (p.reason != WIDE_OK) return -1;
    sSceneCopy = *PpuWideLastScene();
    if (!(sSceneCopy.io[0] & 0x800)) return -1;
    sSceneCopy.io[0] &= ~0x1700;
    sSceneCopy.io[40] = 0;
    ppu_wide_begin((PpuWideFrame *)sWideFrame, &sSceneCopy);
    ppu_wide_work_begin((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame);
    ppu_wide_lines((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame, 0, 240, (uint16_t *)sWorld, 400);
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 400; x++) {
            int rx = (int16_t)U16(bg + 0x30) - p.left + x, ry = (int16_t)U16(bg + 0x32) - p.top + y, i = 0;
            int sx = ((int16_t)U16(bg + 0x30) - p.left) >> 3, sy = ((int16_t)U16(bg + 0x32) - p.top) >> 3;
            // Below the last line that the game means to show: these lines again, upwards.
            int last = h * 8 - 32, view = (int16_t)U16(bg + 0x32) + 160;
            if (rx >= 0 && rx < w * 8 && ry >= last && ry < h * 8 && view <= last && !sky) ry = 2 * last - 1 - ry;
            bool inside = rx >= 0 && ry >= 0 && rx < w * 8 && ry < h * 8;
            {
                // Around the room the cells of the scene themselves; test/wide_rooms.js looks at those.
                // With pieces around it, the room's two outermost rows and columns can be drawn differently.
                bool edge = pieces && (ry < 16 || rx < 16 || rx >= w * 8 - 16);
                uint32_t e = inside && !edge ? U16(map + (uint32_t)((ry >> 3) * w + (rx >> 3)) * 2) : sSceneCopy.room.cell[(ry >> 3) - sy][(rx >> 3) - sx];
                int tx = e & 0x400 ? 7 - (rx & 7) : rx & 7, ty = e & 0x800 ? 7 - (ry & 7) : ry & 7;
                if (cnt & 0x80) {
                    i = *(const uint8_t *)(uintptr_t)(chars + (e & 0x3FF) * 64 + (uint32_t)(ty * 8 + tx));
                } else {
                    i = *(const uint8_t *)(uintptr_t)(chars + (e & 0x3FF) * 32 + (uint32_t)(ty * 4 + tx / 2)) >> (tx & 1) * 4 & 15;
                    if (i) i += (int)(e >> 12) * 16;
                }
            }
            wrong += (U16(0x05000000 + (uint32_t)i * 2) & 0x7FFF) != ((const uint16_t *)sWorld)[y * 400 + x];
        }
    return wrong;
}

// The pointer to the display's task: 0 none, 1 its task lives, 2 left behind.
void UpdateGameplayHud(void);
void UpdateBorrowLifeHud(void);
void UpdateGameOverHudIndicators(void);
int WideTestHud(void) {
    uint32_t task = U32(0x03000010), at = U32(0x03002560);
    if (!task) return 0;
    for (int n = 0; at != 0x03000000 && n < 300; n++, at = 0x03000000 + U16(at + 4))
        if (at == task) {
            uint32_t run = U32(at + 8);
            return run == (uint32_t)(uintptr_t)UpdateGameplayHud || run == (uint32_t)(uintptr_t)UpdateBorrowLifeHud
                || run == (uint32_t)(uintptr_t)UpdateGameOverHudIndicators ? 1 : 2;
        }
    return 2;
}

// In front of the functions that the game calls to display a sprite.
struct Sprite;
void WideDisplaySprite(struct Sprite *);
void Wide_sub_081564D8(struct Sprite *);
static int sNoSprites;
void DisplaySprite(struct Sprite *s) { if (!sNoSprites) WideDisplaySprite(s); }
void sub_081564D8(struct Sprite *s) { if (!sNoSprites) Wide_sub_081564D8(s); }
void WideTestNoSprites(int on) { sNoSprites = on; }
int PpuWideTestNotes(void);
// The list of sprites for OAM also in frames without a picture, for tests that draw such a frame afterwards.
extern int gWideTestAlwaysList; // see ppu_wide_game.c
void WideTestAlwaysList(int on) { gWideTestAlwaysList = on; }
int WideTestSprites(void) { return PpuWideTestNotes(); } // in the list of the last frame

// Only the background of the last wide frame. scale < 0: as it is; else that enlargement, with
// the original view in its place (mirror as in PpuWideFar), or from the artwork's corner (corner).
const void *WideTestFar(int scale, int mirror, int corner) {
    const PpuWideScene *s = PpuWideLastScene();
    uint32_t bg = 0x02023530 + (U32(0x0203AD3C) & 3) * 0x668 + 0x128;
    WidePicture p;
    PpuWidePicture(&p);
    if (p.reason != WIDE_OK) return 0;
    sSceneCopy = *s;
    sSceneCopy.io[0] = (uint16_t)((sSceneCopy.io[0] & ~0x1F00) | 0x100);
    sSceneCopy.io[40] = 0;
    if (scale >= 0) {
        PpuWideFar *f = &sSceneCopy.far;
        f->scale = (uint8_t)scale;
        f->cache = NULL; // its rows are enlarged differently
        f->flags = (uint8_t)mirror;
        f->x = corner ? 0 : (uint32_t)((int16_t)U16(bg + 0x30) - p.left + f->w * 16);
        f->y = corner ? 0 : (uint32_t)((int16_t)U16(bg + 0x32) - p.top + f->h * 16);
    }
    ppu_wide_begin((PpuWideFrame *)sWideFrame, &sSceneCopy);
    ppu_wide_work_begin((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame);
    ppu_wide_lines((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame, 0, 240, (uint16_t *)sWorld, 400);
    return sWorld;
}
int WideTestFarSize(void) { return PpuWideLastScene()->far.w << 16 | PpuWideLastScene()->far.h; }
int WideTestFarMap(void) { return (int)(uintptr_t)PpuWideLastScene()->far.map; }

const void *PpuWideTestDrawn(int *count, int *view);
const void *WideTestDrawn(int *info) { return PpuWideTestDrawn(info, info + 1); }
extern int gWideTestGlideFrames;
void WideTestGlide(int on, int frames) { gWideTestGlideFrames = frames; PpuGlideSet(on); }
void WideTestGlideOffset(int kirby, int *at) { PpuGlideOffset(kirby, at, at + 1); }
const void *WideTestRoomCells(void) { return PpuWideLastScene()->room.cell; }
int WideTestIsRoom(void) { return PpuWideTestIsRoom(); }
const void *WideTestScene(void) { return PpuWideLastScene(); }
int WideTestSceneSize(void) { return sizeof(PpuWideScene); }
const void *PpuWideTestNoteList(int *size, int *count, int *kept, uint32_t *frame);
const void *WideTestNoteList(int *info) { return PpuWideTestNoteList(info, info + 1, info + 2, (uint32_t *)info + 3); }
extern bool gWideTestNoPieces;
extern bool gWideTestNoCover;
void WideTestNoCover(int on) { gWideTestNoCover = on; } // enemies inside that ground are in front of it
void WideTestNoPieces(int on) { gWideTestNoPieces = on; } // the ground around small rooms is left out
bool PpuWideTestGround(int x, int y);
int WideTestGround(int x, int y) { return PpuWideTestGround(x, y); } // is there ground beyond the room's end?

// Sprites over the ground around a room, against the rule of the GBA for its own tiles: one with the room layer's priority or a
// smaller number is in front of it, any other behind it. The scene's sprites are laid out here once more, pixel by pixel.
// Without colour effects, and without sprites that are turned or have 256 colours. info: pixels in front and behind, the place of
// the first wrong one, sprites that reach there; the rows of the display do not count. Returns the number of wrong pixels, -1 without such a picture.
static const uint16_t *Layers(uint16_t layers, uint32_t *out) {
    sSceneCopy = *PpuWideLastScene();
    sSceneCopy.io[0] = (uint16_t)((sSceneCopy.io[0] & ~0x1F00) | (sSceneCopy.io[0] & layers));
    sSceneCopy.io[40] = 0;
    ppu_wide_begin((PpuWideFrame *)sWideFrame, &sSceneCopy);
    ppu_wide_work_begin((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame);
    ppu_wide_lines((PpuWideWork *)sWideWork, (PpuWideFrame *)sWideFrame, 0, 240, (uint16_t *)out, 400);
    return (const uint16_t *)out;
}
int WideTestFront(int *info) {
    static const uint8_t size[12][2] = { { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 }, { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 },
        { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 } };
    static uint32_t sAll[400 * 240 / 2], sNone[400 * 240 / 2];
    static uint8_t first[240][400]; // priority + 1 of the sprite that shows, 8: not known
    static uint16_t colour[240][400];
    const PpuWideScene *s = PpuWideLastScene();
    int wrong = 0, any = 0, room = s->io[7] & 3;
    WidePicture p;
    PpuWidePicture(&p);
    info[0] = info[1] = info[2] = info[3] = 0;
    if (p.reason != WIDE_OK || !PpuWideTestIsRoom() || (s->io[0] & 0x1800) != 0x1800) return -1;
    memset(first, 0, sizeof first);
    for (int i = 0; i < s->sprites; i++) {
        const PpuWideSprite *o = &s->sprite[i];
        int shape = o->a0 >> 14 << 2 | o->a1 >> 14, prio = o->a2 >> 10 & 3, over = 0;
        bool odd = (o->a0 & 0x2100) != 0;
        if (shape >= 12 || (!(o->a0 & 0x100) && (o->a0 & 0x200))) continue;
        int w = size[shape][0], h = size[shape][1], bw = odd && o->a0 & 0x200 ? w * 2 : w, bh = odd && o->a0 & 0x200 ? h * 2 : h;
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++) {
                int px = o->x + x, py = o->y + y;
                if (px < 0 || py < 0 || px >= 400 || py >= 240) continue;
                if (odd) { first[py][px] = 8; continue; }
                int tx = o->a1 & 0x1000 ? w - 1 - x : x, ty = o->a1 & 0x2000 ? h - 1 - y : y;
                uint32_t tile = ((o->a2 & 0x3FF) + (uint32_t)(ty / 8 * (w / 8) + tx / 8)) & 0x3FF;
                if (tile >= o->tile_count) continue;
                int c = o->tiles[tile * 32 + (uint32_t)(ty % 8 * 4 + tx % 8 / 2)] >> (tx & 1) * 4 & 15;
                if (!c) continue;
                over |= py >= 24 && py < 208 && PpuWideTestGround(px, py); // the display's own are above and below
                if (first[py][px] && first[py][px] <= prio + 1) continue;
                first[py][px] = (uint8_t)(prio + 1);
                colour[py][px] = s->pal[256 + (o->a2 >> 12) * 16 + c] & 0x7FFF;
            }
        any += over;
    }
    info[3] = any;
    const uint16_t *all = Layers(0x1800, sAll), *none = Layers(0x0800, sNone);
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 400; x++) {
            const PpuWideTiles *t = &s->room;
            if (!first[y][x] || first[y][x] == 8 || !PpuWideTestGround(x, y)) continue;
            int rx = x + t->fine_x, ry = y + t->fine_y;
            uint16_t e = t->cell[ry >> 3][rx >> 3];
            int tx = e & 0x400 ? 7 - (rx & 7) : rx & 7, ty = e & 0x800 ? 7 - (ry & 7) : ry & 7;
            uint32_t chars = (s->io[7] >> 2 & 3) * 0x4000u;
            bool ground = s->io[7] & 0x80 ? s->vram[chars + (e & 0x3FFu) * 64 + (uint32_t)(ty * 8 + tx)] != 0
                : (s->vram[chars + (e & 0x3FFu) * 32 + (uint32_t)(ty * 4 + tx / 2)] >> (tx & 1) * 4 & 15) != 0;
            bool front = !ground || first[y][x] - 1 <= room;
            if (ground && y >= 24 && y < 208) info[!front]++;
            if (all[y * 400 + x] != (front ? colour[y][x] : none[y * 400 + x]) && !wrong++) info[2] = y << 16 | x;
        }
    return wrong;
}
void PpuWideTestForget(void);
void WideTestForget(void) { PpuWideTestForget(); }

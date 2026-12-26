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

void WideTestInit(int on) { PpuWideInit(); PpuWideSet(on); }
void WideTestSet(int on) { PpuWideSet(on); }
void WideTestWorld(int on) { gWideTestWorldOnly = on; }
const WidePicture *WideTestPicture(void) { PpuWidePicture(&sPicture); return &sPicture; }
const WideStats *WideTestStats(void) { return PpuWideStats(); }

// The classic picture of the frame drawn last.
const void *WideTestClassic(void) {
    const PpuCapture *c = PpuPortCapture();
    if (!c) return NULL;
    ppu_capture_draw(c, &sFrame, &sWork, 0, (uint16_t *)sClassic, 240);
    return sClassic;
}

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
const void *WideTestWorldPicture(void) { return sWorld; }

// Draws the frame that was simulated last, whether or not it was drawn then.
void PortRenderFrame(void);
void PortSetRenderEnabled(int on);
void WideTestRedraw(void) { PortSetRenderEnabled(1); PortRenderFrame(); }

#define U16(a) (*(const uint16_t *)(uintptr_t)(a))
#define U32(a) (*(const uint32_t *)(uintptr_t)(a))
// The room layer alone, against the simplest possible drawing of it: pixel by pixel from the
// game's map and tiles. Returns the number of differing pixels.
int WideTestRoom(void) {
    uint32_t bg = 0x02023530 + (U32(0x0203AD3C) & 3) * 0x668 + 0x100;
    int w = U16(bg + 0x14), h = U16(bg + 0x16), wrong = 0;
    uint32_t map = U32(bg + 0x10), cnt = U16(0x0400000E), chars = 0x06000000 + (cnt >> 2 & 3) * 0x4000;
    WidePicture p;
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
            if (rx >= 0 && ry >= 0 && rx < w * 8 && ry < h * 8) {
                uint32_t e = U16(map + (uint32_t)((ry >> 3) * w + (rx >> 3)) * 2);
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
const void *WideTestScene(void) { return PpuWideLastScene(); }
int WideTestSceneSize(void) { return sizeof(PpuWideScene); }
const void *PpuWideTestNoteList(int *size, int *count, int *kept, uint32_t *frame);
const void *WideTestNoteList(int *info) { return PpuWideTestNoteList(info, info + 1, info + 2, (uint32_t *)info + 3); }

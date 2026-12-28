// The node build's window on the screens without a room, for test/screens.js.
// Draws the frame captured last with ppu_wide_screens.c, whatever the wide view did with it.
#include <string.h>
#include "../ppu_port.h"
#include "../ppu_wide.h"
#include "../ppu_wide_screens.h"
#include "../ppu_screen.h"

static PpuWideScene sScene;
static uint32_t sPixels[400 * 240 / 2 + 8];
static PpuWideScreen sScreen;

// entered: as if a room had been there before.
static const void *Draw(const PpuCapture *c, int entered) {
    if (!c) return NULL;
    sScene.vram = c->vram;
    memcpy(sScene.io, c->line[0].io, sizeof sScene.io);
    memcpy(sScene.pal, c->pal, sizeof sScene.pal);
    for (int i = 0; i < 128; i++) sScene.affine[i / 4][i % 4] = (int16_t)c->oam[i * 4 + 3];
    sScene.sprites = 0;
    sScene.arena_used = 0;
    sScreen = (PpuWideScreen){.c = c, .entered = entered, .scene = &sScene, .pixels = (uint16_t *)sPixels, .stride = PPU_WIDE_W, .left = 80, .top = 40};
    PpuWideScreenDraw(&sScreen);
    return sPixels;
}
const void *ScreensDraw(int entered) { return Draw(PpuPortCapture(), entered); }

// A screen made of the game's artwork, for the ones that a test cannot reach (errors, link cables).
// layer: 4 times number in gUnk_082D7850 (or 0x1000 + a room's background, from row 8 on; -1: none), BGxCNT.
struct Art { uint16_t w, h, a; uint8_t b, c; const void *tiles; uint32_t size; const uint16_t *pal; uint16_t pal_at, pal_size; const uint16_t *map; };
#define gUnk_082D7850 ((const struct Art *const *)0x082D7850)
#define gRoomTiledBGs ((const struct Art *const *)0x08D64A24)
void LZ77UnCompWram(const void *, void *);
const struct Art *ScreensArtOf(int n) { return n >= 0x1000 ? gRoomTiledBGs[n - 0x1000] : gUnk_082D7850[n]; }
static PpuCapture sArt;
const void *ScreensArt(const int *layer, int dispcnt, int classic) {
    static uint32_t vram[0x18000 / 4], work[0x20000 / 4];
    static PpuFrame frame;
    static PpuWork lines;
    memset(vram, 0, sizeof vram);
    memset(&sArt, 0, sizeof sArt);
    for (int b = 0; b < 4; b++) {
        int n = layer[b * 2], cnt = layer[b * 2 + 1];
        const struct Art *a;
        if (n < 0) continue;
        a = ScreensArtOf(n);
        LZ77UnCompWram(a->tiles, work);
        uint32_t size = *(const uint32_t *)a->tiles >> 8, at = (cnt >> 2 & 3) * 0x4000;
        memcpy((char *)vram + at, work, size < 0x10000 - at ? size : 0x10000 - at);
    }
    for (int b = 0; b < 4; b++) {
        int n = layer[b * 2], cnt = layer[b * 2 + 1];
        if (n < 0) continue;
        const struct Art *a = ScreensArtOf(n);
        uint16_t *map = (uint16_t *)vram + (cnt >> 8 & 31) * 0x400;
        for (int y = 0; y < 32 && y < a->h; y++)
            for (int x = 0; x < 32 && x < a->w; x++)
                map[y * 32 + x] = a->map[(y + (n >= 0x1000 ? 8 : 0)) * a->w + x];
        for (int i = 0; i < a->pal_size && a->pal_at + i < 256; i++) sArt.pal[a->pal_at + i] = a->pal[i];
    }
    for (int i = 0; i < 128; i++) sArt.oam[i * 4] = 0x200;
    for (int y = 0; y < 160; y++) {
        sArt.line[y].io[0] = dispcnt;
        for (int b = 0; b < 4; b++) sArt.line[y].io[4 + b] = layer[b * 2 + 1];
    }
    sArt.vram = (const uint8_t *)vram;
    if (classic) {
        ppu_capture_draw(&sArt, &frame, &lines, 0, (uint16_t *)sPixels, 240);
        return sPixels;
    }
    return Draw(&sArt, 1);
}
int ScreensUnknown(void) { return (int)PpuWideScreensStats()->unknown; }
int ScreensFilled(void) { return (int)PpuWideScreensStats()->filled; }
const void *ScreensScene(void) { return &sScene; }

uint32_t ScreensLayout(void) { return PpuWideScreensStats()->layout; }

// What ppu_wide_screens.c did in the last picture. Each sprite: the game's copy of it, its shift in the
// picture, whether it stays, and its first entry in the scene.
static struct { const void *sprite; int dx, dy, shown, first; } sTrace[512];
static int sTraced;
static PpuWideScene *sLastScene;
static const PpuScreen *sLastScreen;
static PpuWidePlace *sPlace;
static bool Trace(const struct Sprite *a, int *dx, int *dy) {
    int shown = sPlace ? sPlace(a, dx, dy) : 1, first = sLastScene->sprites;
    if (sTraced && sTrace[0].sprite == a) sTraced = 0; // a second attempt
    if (sTraced < 512) sTrace[sTraced++] = (__typeof__(sTrace[0])){a, *dx, *dy, shown, first};
    return shown;
}
bool ScreensAddSprites(const PpuWideScreen *s, PpuWidePlace *place) {
    sPlace = place;
    sTraced = 0;
    sLastScene = s->scene;
    if (PpuWideAddSprites(s, Trace)) return true;
    sTraced = -1;
    return false;
}
bool ScreensAddSprite(const struct Sprite *a, int dx, int dy, bool clipped) {
    int first = sLastScene->sprites;
    if (!PpuWideAddSprite(a, dx, dy, clipped)) return false;
    if (sTraced >= 0 && sTraced < 512) sTrace[sTraced++] = (__typeof__(sTrace[0])){a, dx, dy, 2, first}; // 2: the sprite itself, not a note of it
    return true;
}
void ScreensPaint(const PpuWideScene *scene, const PpuScreen *s, uint16_t *out, size_t stride) {
    if (!(scene->io[0] & 0x1000)) sTraced = 0;
    sLastScene = (PpuWideScene *)scene;
    sLastScreen = s;
    ppu_screen_draw(scene, s, out, stride);
}
// info: number of sprites (-1: straight from OAM), entries in the scene, its list, one entry, layers of tiles,
// the first layer, one layer, registers.
const void *ScreensTrace(int *info) {
    if (!sLastScene) return NULL;
    info[0] = sTraced;
    info[1] = sLastScene->sprites;
    info[2] = (int)(uintptr_t)sLastScene->sprite;
    info[3] = sizeof sLastScene->sprite[0];
    info[4] = sLastScreen->layers & ~sLastScreen->turned;
    info[5] = (int)(uintptr_t)sLastScreen->tiles;
    info[6] = sizeof sLastScreen->tiles[0];
    info[7] = (int)(uintptr_t)sLastScene->io;
    return sTrace;
}

// Starts a screen of the game that takes long to reach, the way the game does. n: a screen in the middle
// of a game (in_game_interlude.c); 100: champion, 101: game over, 102: error of a link cable, 103: 100% complete.
void StartInGameInterlude(uint16_t);
void sub_08020428(void (*)(void));
void sub_08025A80(void);
void sub_08025AD0(void);
void sub_08032E98(void);
void sub_0814EBE4(void);
void ScreensStart(int n) {
    if (n < 100) StartInGameInterlude(n);
    else sub_08020428(n == 100 ? sub_08025A80 : n == 101 ? sub_08025AD0 : n == 102 ? sub_08032E98 : sub_0814EBE4);
}

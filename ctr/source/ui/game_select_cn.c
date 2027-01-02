#include "game_select_cn.h"
#include "hud_cn.h"
#include "retry_cn.h"
#include "../map/map_int.h"
#include "zh.h"
#include <string.h>

// BG0 captions use positions relative to the displayed line, independent of colour order.
static unsigned pattern(const uint16_t *px, int stride, int w, int h, uint16_t ink) {
    unsigned sum = 0;
    for (int y = 0; y < h; y++, px += stride)
        for (int x = 0; x < w; x++)
            if (px[x] == ink) sum += (unsigned)(y * w + x + 1);
    return sum;
}

static void fill(uint16_t *px, int stride, int w, int h, uint16_t colour) {
    for (int y = 0; y < h; y++, px += stride)
        for (int x = 0; x < w; x++) px[x] = colour;
}

// File headings and the footer are flat, single-colour panels.
static void text(uint16_t *px, int stride, int centre, int top, const char *s,
                 uint16_t ink, uint16_t paper, uint16_t stripe) {
    size_t n = strlen(s);
    px += top * stride + centre - 2 * (int)n;
    for (; n >= 3; n -= 3, s += 3, px += 12) {
        const uint16_t *g = zh_columns(s, n);
        if (!g) continue;
        for (int x = 0; x < 12; x++)
            for (int y = 0; y < 12; y++) {
                uint16_t *at = px + y * stride + x;
                if ((g[x] >> y & 1) && (*at == paper || *at == stripe)) *at = ink;
            }
    }
}

static void caption(uint16_t *px, int stride) {
    // Match the displayed sentence itself, not the previous cursor position.
    // USA backgrounds 0xEC, 0xF7..FC and 0x11B..120, all 240 x 16.
    static const struct { unsigned sum; const char *line; } captions[] = {
        {1302284, "请选择存档"}, {1727790, "和四个卡比一起冒险！"},
        {1707356, "挑战小游戏！"}, {1385706, "查看收集到的宝物"},
        {1693302, "删除所选存档"}, {1537146, "单人冒险"},
        {1394325, "多人联机，支持二至四人"}, {970006, "预备，开吃！"},
        {1986338, "一拳击碎大地！"}, {2136899, "乘风破浪，勇夺第一！"},
        {2077520, "连续挑战所有首领！"}, {836933, "单人游玩"},
        {1890994, "联机游玩，支持二至四人"},
        {1747125, "请选择用于游戏的卡带"},
    };
    uint16_t paper = px[0], ink = paper;
    for (int x = 0; x < 240 && ink == paper; x++) ink = px[3 * stride + x];
    if (ink == paper) return;
    unsigned sum = 0;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 240; x++) {
            uint16_t c = px[y*stride+x];
            if (c == ink) sum += (unsigned)(y*240+x+1);
            else if (c != paper) return;
        }
    for (size_t i = 0; i < sizeof captions / sizeof *captions; i++) {
        if (sum != captions[i].sum) continue;
        fill(px, stride, 240, 16, paper);
        text(px, stride, 120, 2, captions[i].line, ink, paper, paper);
        break;
    }
}

// English 0x350/0x357 sprites are 4bpp, in 1D OBJ tile order. Work on a
// private render copy, before a jumping Kirby or the blinking cursor can
// obscure the label. Never sample or overwrite a foreground sprite.
enum { OBJ = 0x10000, VRAM_SIZE = 0x18000, TILE = 32, BAR = 154, STEP = 66, POP = 418 };
static uint8_t translated[VRAM_SIZE] __attribute__((aligned(32)));

uint8_t *game_select_cn_copy(const uint8_t *vram) {
    return memcpy(translated, vram, VRAM_SIZE);
}

// Title and bars are made of 32x16 + 32x8 strips. Only the last bar
// strip is narrower (16x16). The popup uses a 64x32 and a 32x32,
// followed by a second row of 32x16s. Coordinates include OBJ padding.
typedef enum { BUTTON, HEADER, CHOICES } Layout;
static int tile_at(int x, int y, Layout layout) {
    if (layout == CHOICES) {
        if (y < 32) return x < 64 ? y/8*8 + x/8 : 48 + y/8*4 + (x-64)/8;
        if (x >= 64) return 64 + (y-32)/8*4 + (x-64)/8;
        return 32 + x/32*8 + (y-32)/8*4 + x%32/8;
    }
    int narrow = layout == HEADER ? 128 : 160;
    return x/32*12 + y/8*(x < narrow ? 4 : 2) + x%32/8;
}

static void pixel(uint8_t *tiles, int x, int y, Layout layout, int colour) {
    int pos = tile_at(x, y, layout)*TILE + y%8*4 + x%8/2;
    int shift = (x & 1)*4;
    if (layout == BUTTON && (colour == 2 || colour == 3)) {
        int old = (tiles[pos] >> shift) & 15;
        if (old != 1 && old != 7) return; // keep the curved edge and highlights
    }
    tiles[pos] = (uint8_t)((tiles[pos] & ~(15 << shift)) | (colour << shift));
}

static void word(uint8_t *tiles, Layout layout, int centre, int top, const char *s, int ink) {
    size_t n = strlen(s);
    int left = centre - (int)n*2;
    for (; n >= 3; s += 3, n -= 3, left += 12) {
        const uint16_t *g = zh_columns(s, n);
        for (int x = 0; g && x < 12; x++)
            for (int y = 0; y < 12; y++)
                if ((g[x] >> y) & 1) pixel(tiles, left+x, top+y, layout, ink);
    }
}

static void button(uint8_t *tiles, int id, bool covered, int palette) {
    static const char *const labels[] = {
        "开始游戏", "小游戏", "收藏室", "删除存档", "刹那争食", "十亿吨拳击", "乘星踏浪", "首领连战",
    };
    for (int y = 4; y <= 15; y++)
        for (int x = id < 4 ? 53 : 35; x < 171; x++)
            pixel(tiles, x, y, BUTTON, (y%4 == 1 || y%4 == 2) && x >= 38+y/2 ? 3 : 2);
    int centre = !covered ? 106 : id == 5 ? 65 : 71;
    word(tiles, BUTTON, centre, 4, covered && !id ? "开始" : labels[id], palette == 3 ? 7 : 1);
}

static void players(uint8_t *tiles, int palette) {
    // Both choices share one sprite. The selected row swaps via OBJ palette 5/6.
    for (int i = 0; i < 2; i++) {
        int top = 7 + 19*i;
        for (int y = top; y < top+15; y++)
            for (int x = 12; x < (i ? 72 : 77); x++) pixel(tiles, x, y, CHOICES, i ? 6 : 10);
        int ink = palette == 5+i ? (i ? 4 : 8) : 15;
        word(tiles, CHOICES, 43, top+2, i ? "多人游戏" : "单人游戏", ink);
    }
}

static bool same_tiles(const uint8_t *tiles, uint32_t addr, unsigned count) {
    const uint8_t *original = rom_span(addr, count*TILE);
    return original && !memcmp(tiles, original, count*TILE);
}

const uint8_t *game_select_cn_tiles(const uint8_t *vram, const uint16_t *oam) {
    const uint8_t *hud = hud_cn_tiles(vram);
    if (hud != vram) return hud;
    const uint8_t *obj = vram + OBJ;
    bool games = same_tiles(obj, 0x08767C6C, 57);
    bool cable = !games && same_tiles(obj, 0x0876838C, 57);
    if (!games && !cable && !same_tiles(obj, 0x0876754C, 57)) return retry_cn_tiles(vram, oam);
    int popup = -100, selection = 0, row[4] = {0}, pal[4] = {0};
    bool active = false;
    for (int i = 0; i < 128; i++, oam += 4) {
        if ((oam[0] & 0xff00) != 0x4000) continue;
        int tile = oam[2] & 1023, y = oam[0] & 255, bank = oam[2] >> 12;
        if (tile == POP && (oam[1] >> 14) == 3 && (bank == 5 || bank == 6)) {
            popup = y + 2;
            selection = bank;
        }
        if ((oam[1] >> 14) != 2) continue;
        if (!tile) active = true;
        if (tile >= BAR && tile < POP && (tile-BAR)%STEP == 0 && (oam[1] & 511) != 240) {
            int slot = (tile-BAR)/STEP;
            row[slot] = y;
            pal[slot] = bank;
        }
    }
    if (!active) return vram;
    uint8_t *dst = game_select_cn_copy(vram) + OBJ;
    for (int y = 7; y < 17; y++)
        for (int x = cable ? 45 : 48; x < 137; x++) pixel(dst, x, y, HEADER, 1);
    if (cable) {
        word(dst, HEADER, 91, 6, "等待通信", 7);
        return translated;
    }
    word(dst, HEADER, 92, 6, games ? "小游戏" : "游戏选择", 7);
    if (selection && same_tiles(obj + POP*TILE, 0x087861CC, 84))
        players(dst + POP*TILE, selection);
    else popup = -100;
    for (int i = 0; i < 4; i++) {
        int offset = (BAR + i*STEP)*TILE;
        uint32_t addr = (games ? 0x0878A2CC : 0x087840CC) + i*STEP*TILE;
        if (!pal[i] || !same_tiles(obj + offset, addr, STEP)) continue;
        int dy = popup - row[i];
        button(dst + offset, i + (games ? 4 : 0), dy <= 15 && dy+44 > 4, pal[i]);
    }
    return translated;
}

void game_select_cn_draw(const AppPicture *p) {
    bool wide = p->width == APP_WIDE_W && p->height == APP_WIDE_H;
    if (!wide && (p->width != 240 || p->height != 160)) return;
    uint16_t *px = (uint16_t *)(uintptr_t)p->pixels;
    int stride = p->stride;
    // The GBA cable screen is not the port's multiplayer lobby. Match only
    // the USA connection instructions (BG 0x13b), not other link messages.
    uint16_t *box = px + (wide ? 80 + 40*stride : 0) + 108*stride + 17;
    uint16_t white = box[stride+7];
    if (box[0] != white && box[206] == box[0] && box[39*stride] == box[0] &&
        pattern(box, stride, 207, 40, white) == 5538635) {
        uint16_t paper = box[0];
        fill(box, stride, 207, 40, paper);
        text(box, stride, 103, 0, "正在等待原版通信线连接。", white, paper, paper);
        text(box, stride, 103, 14, "如需联机，请返回主菜单", white, paper, paper);
        text(box, stride, 103, 28, "选择「多人游戏」。", white, paper, paper);
        return;
    }
    // BG0 is separate from the OBJ layer. Do not gate the caption on the
    // title's pixels: the title can be covered by a character too.
    uint16_t *footer = px + (p->height-16)*stride + (wide ? 80 : 0);
    if (footer[0] == footer[239] && footer[0] == footer[15*stride] && footer[0] == footer[15*stride+239])
        caption(footer, stride);
    uint16_t ink = px[11*stride+41], blue = px[11*stride+46];
    if (ink == blue || px[0] != ink || px[4*stride+41] != blue || px[20*stride+41] != ink) return;
    unsigned title = pattern(px + 7*stride+48, stride, 89, 10, ink);
    if (title != 157613 && title != 178668) return;
    fill(px + 7*stride+48, stride, 89, 10, blue);
    text(px, stride, 92, 6, title == 157613 ? "选择存档" : "删除存档", ink, blue, blue);
}

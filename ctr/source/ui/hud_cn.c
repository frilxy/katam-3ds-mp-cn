#include "hud_cn.h"
#include "../map/map_int.h"
#include "ability_cn.h"
#include "zh.h"
#include <string.h>

// USA hud.c: sAbilityIconGraphics[1] and sHudEnemyAndAreaNameGraphics[1].
// Match the *displayed* tiles, not Kirby's current ability: hurt, waiting,
// transitions and a rolled-back frame can all show something different.
enum { ICON = 0x083235E0, NAME = 0x082F38A0, ICON_BYTES = 960, NAME_BYTES = 256 };

// Object type order. Leave the unused slots, duplicate artwork and ??? alone.
static const char *const enemy[] = {
    [0] = "瓦豆鲁迪", "飞翅球球", "潜水鱼", "海葵", "小鱿鱼", "斯卡菲", "戈鲁多", "长鼻兽",
    [8] = "奇普", "滑翔鸟", "哈雷", "滚滚球", "小天使", "方块怪", NULL, "跳跳怪",
    [16] = "杰克", "大瓦豆鲁迪", "瓦豆鲁笃", "火焰球", "火热头", "激光球", "冰企鹅", "洛奇",
    [24] = "弯刀骑士", "电火花", "剑骑士", "飞碟", "旋风怪", "轮胎怪", "瞌睡虫", "石像怪",
    [34] = "落雷球", "射手", NULL, "拳击手", "小厨师", "迷你怪", "炸弹怪", "重装骑士",
    [42] = "巨型洛奇", "钢铁守卫", NULL, "小蝙蝠", NULL, "导弹怪",
    [50] = "水滴怪", "捣蛋鬼", "镜子怪", "大炮", "影子卡比",
    [56] = "冰霜先生", "锤子星猩", "象象", "火焰蝙蝠", "拳击犬", "魔盒", "大师之手", "轰炸机",
    [69] = "克拉克", "石像王", NULL, "大嘴鲨", "魔术师", "鼹鼠王", "巨型泰坦", "泰坦头",
    [77] = "疯狂之手", "暗魅塔骑士", "黑暗心灵",
};

// Only the 40x14 nameplate or the 64x13 strip above the life meter is
// replaced. Use the actual frame's colours (including fade and pixel format).
static void label(uint16_t *dst, int stride, int w, int h, const char *text, uint16_t paper, uint16_t ink) {
    const uint16_t *glyph[5];
    int n = (int)strlen(text) / 3;
    if (n < 1 || n > 5 || n * 12 > w) return;
    for (int i = 0; i < n; i++) {
        glyph[i] = zh_columns(text + i * 3, 3);
        if (!glyph[i]) return;
    }
    for (int y = 0; y < h; y++) {
        int inset = y == 0 || (w == 40 && y == h - 1);
        for (int x = inset; x < w - inset; x++) dst[y * stride + x] = paper;
    }
    dst += (w - n * 12) / 2 + (h - 12) / 2 * stride;
    for (int i = 0; i < n; i++)
        for (int x = 0; x < 12; x++)
            for (int y = 0; y < 12; y++)
                if (glyph[i][x] >> y & 1) dst[y * stride + i * 12 + x] = ink;
}

// Check every opaque pixel. Index zero is transparent; the outline is
// index 1 on the icon and 7 on enemy names. Some names also have grey dots.
static bool match(const uint8_t *tiles, const uint16_t *src, int stride, int w,
                  int h, int outline, uint16_t paper, uint16_t *ink) {
    uint16_t colour[16] = {0};
    unsigned seen = 1u << outline;
    colour[outline] = paper;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = tiles + (y / 8 * w + y % 8) * 4;
        for (int x = 0; x < w; x++) {
            int index = row[x / 8 * 32 + x % 8 / 2] >> (x % 2 * 4) & 15;
            if (!index) continue;
            uint16_t c = src[y * stride + x];
            if (!(seen >> index & 1)) {
                if (c == paper) return false;
                seen |= 1u << index;
                colour[index] = c;
                if (index != 15) *ink = c;
            } else if (colour[index] != c) return false;
        }
    }
    return *ink != paper;
}

void hud_cn_draw(const AppPicture *p) {
    if (!p || !p->pixels || p->width < 240 || p->height < 160 || p->stride < p->width) return;
    int stride = p->stride, margin = p->width == APP_WIDE_W ? 8 : 0;
    uint16_t *bottom = (uint16_t *)(uintptr_t)p->pixels + (p->height - 16) * stride;
    // The icon slides out in five 8-pixel steps. The top edge is a solid
    // 38-pixel line; skip flat backgrounds before touching the ROM.
    bool found = false;
    for (int step = 0; step < 5 && !found; step++) {
        uint16_t *src = bottom + margin - 8 * step * stride;
        uint16_t *edge = src + 3 * stride;
        uint16_t paper = edge[1];
        if (edge[38] != paper || edge[20] != paper || edge[10] != paper) continue;
        int x = 1;
        while (x < 39 && edge[stride + x] == paper) x++;
        if (x == 39) continue;
        const uint8_t *icons = rom_span(ICON, 29 * ICON_BYTES);
        if (!icons) return;
        for (int i = 0; i < 29; i++) {
            uint16_t ink = paper;
            if (!match(icons + i * ICON_BYTES, src, stride, 40, 14, 1, paper, &ink)) continue;
            const char *s = i == 0 ? "普通" : i == 27 ? "等待" : i == 28 ? "好痛" : ability_cn[i].title;
            label(src + stride, stride, 40, 14, s, paper, ink);
            found = true;
            break;
        }
    }

    uint16_t *src = bottom + p->width - margin - 72;
    uint16_t *bar = src + 8 * stride;
    uint16_t paper = bar[0];
    if (!found || bar[63] != paper || bar[32] != paper || bar[8] != paper) return;
    for (int x = 1; x < 63; x++) if (bar[x] != paper) return;
    const uint8_t *names = rom_span(NAME, sizeof enemy / sizeof *enemy * NAME_BYTES);
    if (!names) return;
    for (unsigned i = 0; i < sizeof enemy / sizeof *enemy; i++) {
        if (!enemy[i]) continue;
        uint16_t ink = paper;
        if (match(names + i * NAME_BYTES, src, stride, 64, 8, 7, paper, &ink)) {
            label(src - 5 * stride, stride, 64, 13, enemy[i], paper, ink);
            break;
        }
    }
}

#include "collection_cn.h"
#include "zh.h"
#include <string.h>

// Cursor order, not tilemap order: gUnk_08386A50, then paint_room.inc's fifth row.
static const char *const names[] = {
    "默认颜色", "喷漆：粉红", "喷漆：黄色", "喷漆：红色", "喷漆：绿色",
    "卡比的声音", "欢乐乐谱", "战斗乐谱", "活力乐谱", "起始乐谱",
    "喷漆：雪白", "喷漆：炭黑", "喷漆：海蓝", "喷漆：宝蓝", "喷漆：葡萄紫",
    "音效", "秘密音效", "秘密乐谱", "梦幻乐谱", "敌人的声音",
    "喷漆：翡翠绿", "喷漆：橙色", "喷漆：巧克力色", "喷漆：樱桃红", "喷漆：粉笔白",
    "世界地图", "彩虹大道", "芥末山", "月光大厦", "薄荷宫殿",
    "音乐播放器", "体力上限", "体力上限", "体力上限", "体力上限",
    "橄榄海洋", "糖果星座", "萝卜遗迹", "胡萝卜城堡", "卷心菜洞窟",
    "喷漆：钴蓝", "喷漆：洋红", "喷漆：湖蓝", "喷漆：橄榄绿", "喷漆：李子紫",
    "喷漆：淡紫", "喷漆：彩虹", "喷漆：金色", "喷漆：银色", "喷漆：水晶",
};

static void clear_box(uint16_t *px, int stride, int x, int y, int w, int h, uint16_t paper) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) px[(y + j) * stride + x + i] = paper;
}

static void label(uint16_t *px, int stride, int x, int y, const char *s, uint16_t ink) {
    for (size_t n = strlen(s); n >= 3; n -= 3, s += 3, x += 12) {
        const uint16_t *g = zh_columns(s, n);
        if (!g) continue;
        for (int i = 0; i < 12; i++)
            for (int j = 0; j < 12; j++)
                if (g[i] >> j & 1) px[(y + j) * stride + x + i] = ink;
    }
}

void collection_cn_draw(const AppPicture *p, int field) {
    if (field != -2 && (unsigned)field >= sizeof names / sizeof *names) return;
    bool wide = p->width == APP_WIDE_W && p->height == APP_WIDE_H;
    if (!wide && (p->width != 240 || p->height != 160)) return;
    int stride = p->stride;
    uint16_t *title = (uint16_t *)(uintptr_t)p->pixels;
    // kCollectionPatch anchors the title at (0,0) in both modes. Sample the
    // white dot and blue ribbon from BG0 so both formats follow palette fades.
    uint16_t ink = title[11 * stride + 41], blue = title[11 * stride + 47];
    if (ink == blue || title[7 * stride + 50] != ink || title[7 * stride + 49] != blue ||
        title[16 * stride + 141] != ink || title[16 * stride + 142] != blue) return;
    clear_box(title, stride, 48, 7, 95, 10, blue);
    label(title, stride, 77, 6, "收藏室", ink);
    if (field == -2) return;

    // BG1 starts at row 13. TallGrid adds one row (21) and lifts it by 11.
    uint16_t *px = title + (wide ? 80 + 50 * stride : 0);
    uint16_t paper = px[120 * stride + 16];
    if (paper == ink || px[119 * stride + 20] != ink || px[121 * stride + 22] != ink) return;
    bool spray = field >= 40 || (field < 25 && field % 10 < 5);
    // The sound player has an A prompt or controls to the right of the name.
    // In the paint animation the moving sprite can cross the white lettering.
    int end = field == 30 ? 108 : 168;
    for (int y = 113; y <= 125; y++)
        for (int x = 25; x < end; x++)
            if (px[y * stride + x] == ink) px[y * stride + x] = paper;
    label(px, stride, 26, 114, names[field], ink);
    if (spray) {
        clear_box(px, stride, 16, 133, 71, 15, paper);
        label(px, stride, 27, 133, "更换颜色", ink);
        clear_box(px, stride, 27, 146, 48, 1, ink);
    } else if (field == 30 && px[115 * stride + 221] != paper) {
        // The B icon is beyond the blinking A prompt (x=167..193).
        // Tilemap 0x188: the two underlines carry the current selection
        // colour (OBJ 0x38b over BG1). Keep the number boxes and arrows.
        uint16_t music = px[146 * stride + 46], sound = px[146 * stride + 192];
        clear_box(px, stride, 18, 133, 58, 15, paper);
        clear_box(px, stride, 164, 133, 61, 15, paper);
        label(px, stride, 34, 133, "音乐", music);
        label(px, stride, 181, 133, "音效", sound);
        clear_box(px, stride, 34, 146, 24, 1, music);
        clear_box(px, stride, 181, 146, 24, 1, sound);
    } else {
        const char *desc = field < 25 ? "可用音乐播放器收听。" :
                           field == 30 ? "可收听已解锁的音乐和音效。" :
                           field >= 31 && field <= 34 ? "体力上限增加一格。" : "可在地图上查看路线。";
        clear_box(px, stride, 16, 129, 208, 24, paper);
        label(px, stride, 26, 134, desc, ink);
    }
}

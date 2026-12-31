#include "game_select_cn.h"
#include "zh.h"
#include <string.h>

// English menu sprites (0x350 and 0x357) and BG0 captions. Positions are
// one-based within each crop. This works with either output colour order,
// including dimmed buttons, whose palettes change when the popup opens.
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

// The only drawable pixels in a striped button are its two background
// colours. A character walking across the lettering stays in front of it.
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
    };
    uint16_t paper = px[0], ink = paper;
    for (int x = 0; x < 240 && ink == paper; x++) ink = px[3 * stride + x];
    if (ink == paper) return;
    unsigned sum = pattern(px, stride, 240, 16, ink);
    for (size_t i = 0; i < sizeof captions / sizeof *captions; i++) {
        if (sum != captions[i].sum) continue;
        fill(px, stride, 240, 16, paper);
        text(px, stride, 120, 2, captions[i].line, ink, paper, paper);
        break;
    }
}

static int brightness(const AppPicture *p, uint16_t pixel) {
    uint16_t c = app_bgr555(p, pixel);
    return 3 * (c & 31) + 6 * ((c >> 5) & 31) + (c >> 10 & 31);
}

// The player-count window uses the same tiles with palettes 5 and 6.
static void players(const AppPicture *p, uint16_t *px, uint16_t white) {
    int stride = p->stride;
    for (int i = 0; i < 2; i++) {
        int y = 5 + 19 * i;
        uint16_t *line = px + y * stride;
        uint16_t paper = line[4 * stride + 8], ink = line[4 * stride + 10];
        if (brightness(p, paper) < brightness(p, white) / 2) ink = white;
        fill(line + 9, stride, i ? 60 : 65, 15, paper);
        text(line, stride, 40, 2, i ? "多人游戏" : "单人游戏", ink, paper, paper);
    }
}

static void button(const AppPicture *p, uint16_t *px, int id, int window) {
    int stride = p->stride;
    // 25 columns clear of the moving Kirby on the left and the popup on
    // the right. Ignore bars still sliding or stacked during transitions.
    static const unsigned sums[] = {22298, 18443, 23598, 22418, 20258, 18891, 14295, 20776};
    static const char *const labels[] = {
        "开始游戏", "小游戏", "收藏室", "删除存档", "极速大胃王", "十亿吨拳击", "卡比冲浪", "首领连战",
    };
    int sample = id == 4 || id == 7 ? 81 : 78;
    uint16_t ink = px[6 * stride + sample], edge = px[4 * stride + sample];
    if (ink == edge || pattern(px + 4 * stride + 69, stride, 25, 12, ink) != sums[id]) return;
    uint16_t paper = px[4 * stride + 34], stripe = px[10 * stride + 21];
    int first = id < 4 ? 53 : 35;
    bool covered = window <= 15 && window + 44 > 4;
    for (int y = 4; y <= 15; y++) {
        int end = 171;
        if (covered && y >= window && y < window + 44) {
            // Curved left edge of the popup, whose tip points at this bar.
            int d = y - window;
            if (d > 21) d = 43 - d;
            end = 95 + (d == 0 ? 10 : d < 5 ? 9 - d : d == 5 ? 5 : d < 17 ? 4 : d < 20 ? 20 - d : 0);
        }
        for (int x = first; x < end; x++) {
            uint16_t *at = px + y * stride + x;
            if (*at == ink || *at == edge)
                *at = (y % 4 == 1 || y % 4 == 2) && x >= 38 + y / 2 ? stripe : paper;
        }
    }
    // Grey buttons have dark outlines and light interiors; gold ones the reverse.
    if (brightness(p, edge) < brightness(p, ink)) ink = edge;
    const char *label = covered && id == 4 ? "大胃王" : covered && id == 0 ? "开始" : labels[id];
    // The five-character title fits exactly before the player-count popup at x=95.
    int centre = !covered ? 106 : id == 5 ? 65 : strlen(label) <= 9 ? 76 : 71;
    text(px, stride, centre, 4, label, ink, paper, stripe);
}

void game_select_cn_draw(const AppPicture *p) {
    bool wide = p->width == APP_WIDE_W && p->height == APP_WIDE_H;
    if (!wide && (p->width != 240 || p->height != 160)) return;
    uint16_t *px = (uint16_t *)(uintptr_t)p->pixels;
    int stride = p->stride;
    uint16_t ink = px[11 * stride + 41], blue = px[11 * stride + 46];
    if (ink == blue || px[0] != ink || px[4 * stride + 41] != blue || px[20 * stride + 41] != ink) return;
    unsigned title = pattern(px + 7 * stride + 48, stride, 89, 10, ink);
    bool games = title == 181157;
    if (!games && title != 196251 && title != 157613 && title != 178668) return;
    fill(px + 7 * stride + 48, stride, 89, 10, blue);
    text(px, stride, 92, 6, games ? "小游戏" : title == 196251 ? "游戏选择" :
         title == 157613 ? "选择存档" : "删除存档", ink, blue, blue);
    // PlaceMenu anchors the ribbon and caption to opposite screen edges,
    // but centres the original 240x160 menu itself in the wide picture.
    caption(px + (p->height - 16) * stride + (wide ? 80 : 0), stride);
    if (!games && title != 196251) return;
    uint16_t *base = px + (wide ? 80 + 40 * stride : 0);
    int first = 27, count = 4;
    if (games && pattern(base + 31 * stride + 101, stride, 25, 12, base[33 * stride + 113]) != 20258)
        first = 43, count = 3;
    int popup = -1;
    for (int i = 0; i < count; i++) {
        int y = first + 21 * i - 12;
        uint16_t *win = base + y * stride + 127;
        if (pattern(win + 5 * stride + 9, stride, 60, 15, win[8 * stride + 11]) == 193036) {
            popup = y;
            break;
        }
    }
    for (int i = 0; i < count; i++) {
        int y = first + 21 * i;
        button(p, base + y * stride + 32, i + (games ? 4 : 0), popup < 0 ? 160 : popup - y);
    }
    if (popup >= 0) players(p, base + popup * stride + 127, ink);
}

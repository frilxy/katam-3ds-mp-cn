#include "story_cn.h"
#include "zh.h"
#include <string.h>

static void line(uint16_t *px, int stride, int centre, int top, const char *s, uint16_t ink) {
    size_t n = strlen(s);
    px += top * stride + centre - 2 * (int)n;
    for (; n >= 3; n -= 3, s += 3, px += 12) {
        const uint16_t *g = zh_columns(s, n);
        if (!g) continue;
        for (int x = 0; x < 12; ++x)
            for (int y = 0; y < 12; ++y)
                if (g[x] >> y & 1) px[y * stride + x] = ink;
    }
}

// USA BG3 0x30A. The ink mask stays distinct right up to the white fade;
// sample the card's current colours so the Chinese fades with the artwork.
static bool phone(uint16_t *px, int stride) {
    uint16_t ink = px[46 * stride + 44], red = px[60 * stride + 120];
    if (ink == red || px[90 * stride + 43] != ink || px[42 * stride + 45] != ink) return false;
    unsigned sum = 0;
    for (int y = 42; y < 55; ++y)
        for (int x = 40; x < 200; ++x)
            if (px[y * stride + x] == ink) sum += (y - 42) * 160 + x - 39;
    if (sum != 588065) return false;
    uint16_t blue = px[15 * stride + 75];
    for (int y = 10; y <= 31; ++y) {
        uint16_t *row = px + y * stride;
        for (int x = 75; x < 136; ++x) row[x] = row[137];
    }
    for (int y = 42; y <= 102; ++y) {
        uint16_t *row = px + y * stride;
        for (int x = 40; x < 200; ++x) {
            if (row[x] == ink) row[x] = row[x - 1];
            if (y >= 66 && y <= 77 && x >= 55 && x < 186) row[x] = px[46 * stride + 30];
        }
    }
    line(px, stride, 106, 15, "按键说明", blue);
    line(px, stride, 101, 42, "呼叫伙伴来帮忙，请按", ink);
    line(px, stride, 120, 66, "记得留意电量哦！", red);
    line(px, stride, 58, 90, "长按", ink);
    line(px, stride, 136, 90, "回到起点", ink);
    return true;
}

// USA backgrounds 0x2B9 (The End), 0x2BA..0x2BF (narration). Each pair
// marks a dark-to-light stroke at (x,y) and (x+1,y). Check contrast rather
// than colour equality: the captions blend over moving stars for 16 frames.
static const uint8_t strokes[][16][2] = {
    {{27,86},{30,73},{35,74},{35,77},{35,81},{35,84},{37,78},{42,80},{42,83},{42,86},{47,79},{48,85},{72,80},{72,82},{72,85},{74,78}},
    {{20,104},{35,109},{48,107},{59,131},{86,126},{110,129},{130,149},{139,147},{149,110},{160,127},{167,106},{174,109},{181,130},{189,143},{198,104},{207,109}},
    // Samples on both lines, clear of the moving stars during the fade.
    {{26,110},{36,112},{40,109},{53,132},{59,132},{62,126},{81,109},{88,110},{105,116},{113,116},{127,108},{131,108},{175,107},{196,106},{203,106},{78,103}},
    {{32,120},{37,130},{49,120},{60,128},{69,128},{81,128},{93,130},{107,128},{118,125},{125,126},{132,130},{146,126},{157,130},{165,132},{175,128},{185,129}},
    {{35,104},{44,130},{51,129},{63,114},{74,112},{83,129},{98,111},{108,111},{116,111},{127,115},{135,111},{142,113},{153,108},{165,130},{176,125},{189,109}},
    {{45,120},{50,123},{57,126},{64,128},{72,127},{84,124},{91,130},{98,131},{113,125},{122,134},{131,131},{140,127},{148,127},{155,126},{162,126},{165,130}},
    {{30,124},{37,132},{52,131},{72,130},{88,129},{103,128},{121,125},{132,126},{143,132},{162,107},{165,132},{173,102},{176,111},{182,130},{189,135},{194,106}},
};

static int light(const AppPicture *p, uint16_t pixel) {
    uint16_t c = app_bgr555(p, pixel);
    return (c & 31) + ((c >> 5) & 31) + ((c >> 10) & 31);
}

static int contrast(const AppPicture *p, const uint16_t *px, int page) {
    int total = 0, misses = 0;
    int8_t delta[16][3];
    for (int i = 0; i < 16; ++i) {
        const uint8_t *xy = strokes[page][i];
        const uint16_t *a = px + xy[1] * p->stride + xy[0];
        if (!page && (a[0] != px[0] || a[1] != px[86 * p->stride + 28])) return 0;
        int d = light(p, a[1]) - light(p, a[0]);
        if (d <= 2 && ++misses > 3) return 0;
        total += d;
        int dark = app_bgr555(p, a[0]), bright = app_bgr555(p, a[1]);
        for (int c = 0; c < 3; ++c)
            delta[i][c] = ((bright >> (5 * c)) & 31) - ((dark >> (5 * c)) & 31);
    }
    int level = total / 16;
    if (!page) return level;
    // A common alpha scales the RGB difference between black and cream
    // (30,30,26). Allow isolated moving sprites below a fading letter.
    int rg = (level * 30 + 43) / 86, b = (level * 26 + 43) / 86;
    int matches = 0;
    for (int i = 0; i < 16; ++i)
        if ((unsigned)(delta[i][0] - rg + 3) <= 6 && (unsigned)(delta[i][1] - rg + 3) <= 6 &&
            (unsigned)(delta[i][2] - b + 3) <= 6) ++matches;
    return matches >= 12 && level > 0 ? level : 0;
}

static uint16_t colour(const AppPicture *p, int r, int g, int b) {
    return p->colours == APP_BGR555 ? r | g << 5 | b << 10 : r << 11 | g << 6 | b << 1 | 1;
}

static uint16_t blend(const AppPicture *p, uint16_t src, uint16_t dst, int alpha) {
    unsigned a = app_bgr555(p, src), b = app_bgr555(p, dst);
    unsigned rb = ((a & 0x7c1f) * alpha + (b & 0x7c1f) * (32 - alpha)) >> 5;
    unsigned g = ((a & 0x3e0) * alpha + (b & 0x3e0) * (32 - alpha)) >> 10;
    return colour(p, rb & 31, g, rb >> 10);
}

void story_cn_draw(const AppPicture *p) {
    static const struct { int half, top, height; const char *text[3]; } pages[] = {
        {42, 67, 25, {"全剧终"}},
        {110, 98, 58, {"就这样，黑暗心灵被打败了。", "他征服镜之国的野心", "也随之破灭了。"}},
        {104, 97, 41, {"镜之国终于要恢复和平了。"}},
        {96, 115, 27, {"可大家依然不敢放松警惕。"}},
        {92, 98, 44, {"毕竟，谁也不知道", "邪恶何时会卷土重来。"}},
        {82, 113, 28, {"不过，别担心！"}},
        {96, 97, 44, {"镜之国的卡比", "会守护大家的安全！"}},
    };
    int stride = p->stride;
    uint16_t *px = (uint16_t *)(uintptr_t)p->pixels;
    if (p->width == APP_WIDE_W && p->height == APP_WIDE_H) {
        px += 40 * stride + 80;
        // ppu_wide_screens.c: kUsing (0x5BE4A687) lowers just this card
        // by 44 pixels. Keep the centred origin for other layouts and endings.
        if (phone(px + 44 * stride, stride)) return;
    } else if (p->width != 240 || p->height != 160) return;
    if (phone(px, stride)) return;
    // Caption cards use the violet sky, the last card uses letterbox bars.
    int sky = 0;
    for (int x = 0; x < 240; x += 32) {
        uint16_t c = app_bgr555(p, px[x]);
        int r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
        if (b >= 29 && b > r && r > g) ++sky;
    }
    bool bars = px[0] == px[159 * stride + 239] && px[0] == px[86 * stride + 27];
    if (sky < 6 && !bars) return;
    for (int i = 0; i < 7; ++i) {
        if (i ? sky < 6 : !bars) continue;
        int level = contrast(p, px, i);
        if (!level) continue;
        int centre = i ? 120 : 55;
        int top = pages[i].top, h = pages[i].height;
        uint16_t paper = colour(p, 5, 4, 12), edge = colour(p, 21, 19, 30);
        uint16_t ink = colour(p, 31, 30, 26);
        int alpha = level >= 48 ? 32 : 2 * level / 3;
        if (!i) {
            alpha = 32 - (app_bgr555(p, px[0]) & 31);
            ink = px[86 * stride + 27];
            paper = colour(p, 31, 30, 26);
            edge = colour(p, 28, 20, 10);
        } else if (alpha < 32) {
            ink = blend(p, ink, px[159 * stride], alpha);
        }
        for (int y = 0; y < h; ++y) {
            int d = y < h / 2 ? y : h - 1 - y;
            int span = pages[i].half - (d == 0 ? 4 : d == 1 ? 2 : d < 4 ? 1 : 0);
            uint16_t *row = px + (top + y) * stride + centre;
            for (int x = -span; x < span; ++x) {
                uint16_t c = !d || x == -span || x == span - 1 ? edge : paper;
                row[x] = alpha == 32 ? c : blend(p, c, row[x], alpha);
            }
        }
        int count = pages[i].text[2] ? 3 : pages[i].text[1] ? 2 : 1;
        int y = top + (h - 12 - 16 * (count - 1)) / 2;
        for (int j = 0; j < count; ++j)
            line(px, stride, centre, y + 16 * j, pages[i].text[j], ink);
        return;
    }
}

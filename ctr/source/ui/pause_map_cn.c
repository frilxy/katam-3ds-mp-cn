#include "pause_map_cn.h"
#include "../app.h"
#include "zh.h"
#include <string.h>

// Two masks of a 6x9 sample in the US map UI, bit 0 at top left. Ignore
// transparent pixels: the terrain, room markers and other players move there.
typedef struct { uint64_t ink, edge; } Sample;
typedef struct {
    int left, right, digit;
    Sample sample;
    const char *name;
} Title;

// The W of WORLD MAP, then the numbers following AREA. Bounds include the outline.
static const Title titles[] = {
    {85, 156, 85, {0x085145148a2880, 0x14aaaaaa555562}, "世界地图"},
    {57, 179, 91, {0x00384104106100, 0x1f44a28a2892cc}, "彩虹大道"},
    {49, 190, 82, {0x078209e410780,  0x1e85d761bae85e}, "月光大厦"},
    {57, 182, 90, {0x079041e410780,  0x1e86eba1bae85e}, "卷心菜洞窟"},
    {49, 189, 82, {0x0410792492480,  0x10a2e86db6db52}, "芥末山"},
    {57, 180, 90, {0x079041e082780,  0x1e86eba175d87e}, "胡萝卜城堡"},
    {65, 172, 98, {0x079249e082780,  0x1e86db6175d87e}, "橄榄海洋"},
    {49, 191, 82, {0x0410412492780,  0x10a28bedb6d87f}, "薄荷宫殿"},
    {65, 176, 98, {0x079249e492780,  0x1e86db61b6d85e}, "萝卜遗迹"},
    {41, 197, 74, {0x079041e492780,  0x1e86eba1b6d85e}, "糖果星座"},
};

typedef struct {
    uint16_t *row;
    int stride;
    uint16_t mask, ink, edge;
} Line;

static bool matches(const Line *l, int x, Sample s) {
    for (int y = 0; y < 9; y++) {
        const uint16_t *row = l->row + y * l->stride + x;
        for (int i = 0; i < 6; i++, s.ink >>= 1, s.edge >>= 1) {
            uint16_t v = row[i] & l->mask;
            if (((s.ink & 1) && v != l->ink) || ((s.edge & 1) && v != l->edge)) return false;
        }
    }
    return true;
}

// Extend the background vertically through the lettering, leaving gaps
// between letters alone. The source has a few shaded pixels inside strokes.
static void erase(const Line *l, int left, int right, int height) {
    for (int x = left; x < right; x++) {
        uint16_t *p = l->row + x;
        int first = height, last = -1;
        for (int y = 0; y < height; y++) {
            uint16_t c = p[y * l->stride] & l->mask;
            if (c == l->ink || c == l->edge) {
                if (y < first) first = y;
                last = y;
            }
        }
        for (int y = first; y <= last; y++)
            p[y * l->stride] = p[(y - first < last - y ? first - 1 : last + 1) * l->stride];
    }
}

static void label(const Line *l, int x, int y, const char *text) {
    for (int pass = 0; pass < 2; pass++) {
        int at = x;
        for (const char *s = text; *s; s += 3, at += 13) {
            const uint16_t *g = zh_columns(s, 3);
            for (int i = 0; g && i < 12; i++)
                for (int j = 0; j < 12; j++) if (g[i] >> j & 1) {
                    uint16_t *p = l->row + (y + j) * l->stride + at + i;
                    if (pass) *p = l->ink;
                    else p[-1] = p[1] = p[-l->stride] = p[l->stride] = l->edge;
                }
        }
    }
}

static void title(Line *l, const Title *t) {
    bool area = t != titles;
    erase(l, t->left, t->right, area ? 9 : 11);
    int x = 120 - ((int)strlen(t->name) / 3 * 13 + (area ? 38 : 0)) / 2;
    if (area) {
        label(l, x, -2, "地区");
        // Keep the original number between the two Chinese labels.
        Sample s = t->sample;
        for (int j = 0; j < 9; j++)
            for (int i = 0; i < 6; i++, s.ink >>= 1, s.edge >>= 1)
                if ((s.ink | s.edge) & 1) l->row[j * l->stride + x + 27 + i] = s.ink & 1 ? l->ink : l->edge;
        x += 38;
    }
    label(l, x, area ? -2 : -1, t->name);
}

static void command(Line l, int y, int left, int right, Sample sample, const char *text) {
    l.row += y * l.stride;
    if (!matches(&l, left, sample)) return;
    erase(&l, left, right, 11);
    label(&l, left + 2, -1, text);
}

void pause_map_cn_draw(const AppPicture *p) {
    // kMapPatch in ppu_wide_screens moves only these rows by four tiles.
    int dy = p->width == APP_WIDE_W ? 32 : 0;
    if (p->left < 0 || p->left + APP_FB_W > p->width || p->top < dy ||
        p->top + APP_FB_H + dy > p->height || p->stride < p->width) return;
    uint16_t *origin = (uint16_t *)(uintptr_t)p->pixels + p->top * p->stride + p->left;
    Line l = {.row = origin + (3 - dy) * p->stride, .stride = p->stride,
              .mask = p->colours == APP_BGR555 ? 0x7fff : 0xfffe};
    for (size_t i = 0; i < sizeof titles / sizeof *titles; i++) {
        const Title *t = &titles[i];
        // First stroke of A or W; sample both colours again during fades.
        int x = t->left + (i ? 3 : 1);
        l.edge = l.row[x] & l.mask;
        l.ink = l.row[l.stride + x] & l.mask;
        if (l.ink == l.edge || (i && !matches(&l, t->left, (Sample){0x08a2f94508200, 0x2255d06aa94508})) ||
            !matches(&l, t->digit, t->sample)) continue;
        title(&l, t);
        // A is hidden before finding the map, B on other players' screens.
        l.row = origin + dy * p->stride;
        command(l, 146, 48, 94, (Sample){0x02080e04082f00, 0x3d97a13a17d0bc}, "切换");
        if (i) command(l, 147, 120, 154, (Sample){0x02108210800f80, 0x3d29452843e07e}, "缩放");
        command(l, 147, 200, 229, (Sample){0x24482082084e00, 0x1ab5514517a138}, "返回");
        return;
    }
}

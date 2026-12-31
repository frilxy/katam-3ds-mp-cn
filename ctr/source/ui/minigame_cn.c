#include "minigame_cn.h"
#include "zh.h"
#include "minigame_logos.inc"
#include <string.h>

// Sample the current frame before changing it. This follows screen fades
// and works with either colour format, without embedding the original tiles.
static void logo(uint16_t *base, int stride, int game) {
    static const uint8_t samples[3][7][2] = {
        {{114,3},{115,4},{121,10}},
        {{18,8},{19,9},{22,14},{22,15},{26,15},{41,15}},
        {{88,3},{89,4},{88,11},{179,16},{200,6},{48,37},{17,0}},
    };
    uint16_t pal[8] = {0};
    for (int i = 0; i < 7; i++) {
        const uint8_t *xy = samples[game][i];
        pal[i+1] = base[xy[1] * stride + xy[0]];
    }
    uint16_t surf = base[34*stride+218];
    // Restore only the backdrop hidden by the larger English lettering.
    for (int y = 0; y < 64; y++) {
        uint16_t *row = base + y * stride;
        if (game == 0) {
            for (int x = 75; x < 165; x++) {
                // The original two-line title also left gaps inside the plate.
                // Rebuild the entire arc so these gaps cannot show through.
                int dx = 2*x - 239, dy = 2*y - 174;
                int d = dx*dx + dy*dy;
                row[x] = d <= 104*104 ? base[8*stride+13] : d <= 115*115 ? base[4*stride+10] : base[0];
            }
        } else if (game == 1 && y >= 8 && y <= 50) {
            for (int x = 11; x < 229; x++) {
                int ray = x + y - 165;
                row[x] = x + 3*y < 144 ? base[0] : x + 3*y < 222 && x < 93 ? base[165] :
                         ray < 0 ? base[0] : ray < 14 || (x < 200 && y > 38) ? base[165] : base[179];
            }
        } else if (game == 2 && y >= 3 && y <= 57) {
            // Mirror the undamaged side of the bubble and continue the wave.
            int left = y < 14 ? 85 : y < 51 ? 43 : 60;
            int right = y < 13 ? 154 : y < 51 ? 200 : 174;
            for (int x = left; x < right; x++) {
                if (y <= 32 && x >= 186) row[x] = row[408-x];
                else if (y < 15) row[x] = row[41];
                else if (y < 41) row[x] = pal[7];
                else if (y < 54) {
                    int crest = 43 + (x-120)*(x-120)/2400;
                    row[x] = y < crest-2 ? pal[7] : y < crest ? pal[5] : y < crest+5 ? surf : pal[5];
                } else row[x] = row[55];
            }
        }
    }
    const int w = game == 0 ? sizeof eat_logo[0] : game == 1 ? sizeof hack_logo[0] : sizeof wave_logo[0];
    const int h = game == 0 ? sizeof eat_logo / sizeof eat_logo[0] : game == 1 ? sizeof hack_logo / sizeof hack_logo[0] : sizeof wave_logo / sizeof wave_logo[0];
    int left = (240-w)/2, top = (64-h)/2;
    // Fit the fork and knife into the single-line title's side margins.
    // Ease back to their full widths where the handles meet the panels.
    if (game == 0) {
        for (int y = 4; y < 64; y++) {
            uint16_t *row = base + y*stride;
            int t = y > 51 ? y-51 : 0;
            int fork = 20 + 21*t/12, knife = 18 + 14*t/12;
            int l = 3 + 5*t/12, r = 236 - 8*t/12;
            // Copy towards the outside, so no as-yet unread pixel is overwritten.
            for (int x = 0; x < fork; x++) row[l+x] = row[8+(41*x+20)/fork];
            for (int x = 0; x < knife; x++) row[r-x] = row[228-(32*x+16)/knife];
            for (int x = l+fork; x < 49; x++) row[x] = base[0];
            for (int x = r-knife; x >= 197; x--) row[x] = base[0];
        }
    }
    for (int y = 0; y < h; y++) {
        const uint8_t *src = game == 0 ? eat_logo[y] : game == 1 ? hack_logo[y] : wave_logo[y];
        for (int x = 0; x < w; x++) if (src[x]) base[(top+y)*stride + left+x] = pal[src[x]];
    }
}

// One-based positions of the ink pixels, independent of palette and fade.
static unsigned pattern(const uint16_t *px, int stride, int w, int h, uint16_t ink) {
    unsigned sum = 0;
    for (int y = 0; y < h; y++, px += stride)
        for (int x = 0; x < w; x++)
            if (px[x] == ink) sum += (unsigned)(y * w + x + 1);
    return sum;
}

static void label(uint16_t *px, int stride, const char *s, uint16_t ink, uint16_t edge) {
    // Draw all outlines first, so adjacent characters cannot clip each other.
    for (int pass = ink == edge; pass <= 1; pass++) {
        for (size_t i = 0, n = strlen(s); i < n; i += 3) {
            const uint16_t *g = zh_columns(s + i, n - i);
            if (!g) continue;
            for (int x = 0; x < 12; x++)
                for (int y = 0; y < 12; y++) {
                    if (!(g[x] >> y & 1)) continue;
                    uint16_t *at = px + 4 * i + x + y * stride;
                    if (pass) *at = ink;
                    else at[-1] = at[1] = at[-stride] = at[stride] = edge;
                }
        }
    }
}

// Continue the surrounding background through each run of English ink. The
// button, target and reaction symbols lie outside these spans.
static void erase(uint16_t *px, int stride, int w, int h, uint16_t ink) {
    for (int y = 0; y < h; y++, px += stride)
        for (int x = 0; x < w; x++)
            if (px[x] == ink) px[x] = px[x - 1];
}

void minigame_cn_draw(const AppPicture *p) {
    bool wide = p->width == APP_WIDE_W && p->height == APP_WIDE_H;
    if (!wide && (p->width != 240 || p->height != 160)) return;
    int stride = p->stride;
    uint16_t *base = (uint16_t *)(uintptr_t)p->pixels + (wide ? 40 * stride + 80 : 0);
    // PlaceHowTo shifts the LEVEL sprites down another 16 pixels in wide mode.
    uint16_t *bar = base + (wide ? 160 : 144) * stride;
    static const int offsets[] = {13, 89, 163};
    if (bar[3 * stride + 14] == bar[3 * stride + 13]) return;
    for (int i = 0; i < 3; i++) {
        uint16_t *word = bar + 2 * stride + offsets[i];
        if (pattern(word, stride, 38, 13, word[stride + 1]) != 44309) return;
    }

    // This pixel belongs to the right-hand sentence on all three USA pages.
    uint16_t ink = base[123 * stride + 149];
    switch (pattern(base + 112 * stride, stride, 240, 32, ink)) {
    case 2963789: // Speed Eaters
        logo(base, stride, 0);
        erase(base + 114 * stride + 19, stride, 52, 24, ink);
        erase(base + 123 * stride + 137, stride, 67, 13, ink);
        label(base + 124 * stride + 44, stride, "看到", ink, ink);
        label(base + 123 * stride + 167, stride, "马上按", ink, ink);
        break;
    case 3719893: // Crackity Hack
        logo(base, stride, 1);
        erase(base + 118 * stride + 36, stride, 28, 9, ink);
        erase(base + 131 * stride + 28, stride, 63, 12, ink);
        erase(base + 118 * stride + 136, stride, 52, 9, ink);
        erase(base + 130 * stride + 158, stride, 48, 12, ink);
        label(base + 116 * stride + 53, stride, "按", ink, ink);
        label(base + 130 * stride + 54, stride, "蓄力", ink, ink);
        label(base + 115 * stride + 163, stride, "瞄准", ink, ink);
        label(base + 129 * stride + 180, stride, "再按", ink, ink);
        break;
    case 2738014: // Kirby Wave Ride
        logo(base, stride, 2);
        erase(base + 124 * stride + 56, stride, 26, 12, ink);
        erase(base + 116 * stride + 141, stride, 77, 24, ink);
        label(base + 123 * stride + 57, stride, "跳跃", ink, ink);
        label(base + 115 * stride + 156, stride, "抓准时机", ink, ink);
        label(base + 128 * stride + 156, stride, "跳跃加速", ink, ink);
        break;
    default:
        return;
    }

    // Retain the original numerals, stars, cursor and selected palette.
    for (int i = 0; i < 3; i++) {
        uint16_t *word = bar + 2 * stride + offsets[i];
        uint16_t colour = word[stride + 1], edge = word[0];
        for (int y = 0; y < 13; y++)
            for (int x = 0; x < 38; x++) word[y * stride + x] = bar[0];
        label(word + 9, stride, "难度", colour, edge);
    }
}

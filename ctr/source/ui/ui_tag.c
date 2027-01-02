#include "ui_tag.h"
#include "ui_int.h"
#include <string.h>

enum { ROW_SMALL = 14, ROW_LARGE = 18, POINT_W = 7, POINT_H = 5, KIRBY_H = 22 };
#define EDGE RGB5(1, 1, 2)

static uint16_t *texels;
static char shown[4][NAMETAG_MAX + 1];
static uint8_t width[4][2], height[4][2], paint[4];

enum { SAY_X = 152 }; // beside the large names, which are up to 133 wide
static Box place(int slot, int large) {
    return large ? (Box){0, 4 * ROW_SMALL + slot * ROW_LARGE, SAY_X, ROW_LARGE} : (Box){0, slot * ROW_SMALL, 160, ROW_SMALL};
}
// While the game stands still: "Waiting for", the large name, "..." and "Reconnecting...", beside the names.
enum { SAY_FOR, SAY_DOTS, SAY_OWN, SAYS };
static const char *const say[SAYS] = {"正在等待", "...", "正在重新连接..."};
static uint8_t say_w[SAYS];
static Box say_place(int i) { return (Box){SAY_X, 4 * ROW_SMALL + i * ROW_LARGE, TAG_TEX_W - SAY_X, ROW_LARGE}; }
static Box pointer(int slot, bool up) { return (Box){200 + slot * 8, up * 8, POINT_W, POINT_H}; }

static void dot(int x, int y, uint16_t c) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    if (x < 0 || y < 0 || x >= TAG_TEX_W || y >= TAG_TEX_H) return;
    texels[((y >> 3) * (TAG_TEX_W >> 3) + (x >> 3)) * 64 + spread[x & 7] + 2 * spread[y & 7]] =
        (uint16_t)(c << 11 | (c & 0x3E0) << 1 | (c >> 9 & 0x3E) | 1);
}

static void clear(Box b) {
    static const uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    for (int y = b.y; y < b.y + b.h; y++)
        for (int x = b.x; x < b.x + b.w; x++) texels[((y >> 3) * (TAG_TEX_W >> 3) + (x >> 3)) * 64 + spread[x & 7] + 2 * spread[y & 7]] = 0;
}

static const uint8_t *colour(int slot) {
    // The red of the player lists is too dark for letters one pixel wide over a cave.
    static const uint8_t red[3] = {255, 128, 100};
    const uint8_t *c = name_colour(slot, paint[slot]);
    if (c == name_colour(2, 0xFF)) c = red;
    return c;
}

static bool has_han(const char *s) {
    for (; *s; s++)
        if ((unsigned char)*s >= 128) return true;
    return false;
}

static void draw_pointer(int slot) {
    static const char down[POINT_H][POINT_W + 1] = {"#######", "#ooooo#", ".#ooo#.", "..#o#..", "...#..."};
    const uint8_t *body = colour(slot);
    for (int up = 0; up < 2; up++)
        for (int y = 0; y < POINT_H; y++)
            for (int x = 0; x < POINT_W; x++) {
                char c = down[up ? POINT_H - 1 - y : y][x];
                if (c != '.') dot(pointer(slot, up).x + x, pointer(slot, up).y + y, c == '#' ? EDGE : RGB5(body[0] >> 3, body[1] >> 3, body[2] >> 3));
            }
}

void tag_init(uint16_t *t) {
    texels = t;
    memset(texels, 0, 2 * TAG_TEX_W * TAG_TEX_H);
    memset(shown, 0, sizeof shown);
    memset(width, 0, sizeof width);
    memset(height, 0, sizeof height);
    memset(paint, 0xFF, sizeof paint);
    for (int s = 0; s < 4; s++) draw_pointer(s);
    for (int i = 0; i < SAYS; i++) say_w[i] = (uint8_t)(font_draw_to(dot, FONT_TEXT, say_place(i).x + 1, say_place(i).y + 1, say[i], RGB5(31, 31, 31), EDGE) + 2);
}

bool tag_set(const char *const tag[4], const uint8_t paints[4]) {
    bool any = false;
    for (int s = 0; s < 4; s++) {
        const char *t = tag[s] ? tag[s] : "";
        const uint8_t p = paints ? paints[s] : 0xFF;
        const bool painted = p != paint[s];
        if (!painted && !strncmp(t, shown[s], NAMETAG_MAX)) continue;
        any = true;
        paint[s] = p;
        if (painted) draw_pointer(s);
        strncpy(shown[s], t, NAMETAG_MAX);
        for (int large = 0; large < 2; large++) {
            Box b = place(s, large);
            clear(b);
            width[s][large] = 0;
            if (*t) {
                width[s][large] = (uint8_t)(font_draw_name_to(dot, large ? FONT_TEXT : FONT_SMALL, b.x + 1, b.y + 1, shown[s], colour(s), EDGE) + 2);
                height[s][large] = (uint8_t)(large ? ROW_LARGE - 1 : has_han(t) ? ROW_SMALL : ROW_SMALL - 3);
            }
        }
    }
    return any;
}

typedef struct {
    int x, y, w, h, tip, tip_y; // tip: left edge of the pointer
    bool under;
} Tag;

static Tag at_head(int slot, const TagHead *head, bool large, Rect view, Rect seen) {
    Tag t = {.w = width[slot][large], .h = height[slot][large]};
    float scale = view.h / 160.0f, head_y = view.y + (float)head->y * scale;
    int reach = t.h + POINT_H - 1;
    Rect r = nametag_put(head->x, head->y, (float)t.w, (float)reach, view, seen);
    t.x = (int)(r.x + 0.5f), t.y = (int)(r.y + 0.5f);
    // Pushed down onto the face by the edge of the screen: then below the feet.
    int below = (int)(head_y + KIRBY_H * scale) + POINT_H;
    t.under = r.y + (float)reach > head_y + 1 && (float)(below + t.h) <= seen.y + seen.h;
    if (t.under) t.y = below;
    t.tip = (int)(view.x + ((float)head->x + 0.5f) * scale) - POINT_W / 2;
    if (t.tip < t.x + 1) t.tip = t.x + 1;
    if (t.tip > t.x + t.w - 1 - POINT_W) t.tip = t.x + t.w - 1 - POINT_W;
    t.tip_y = t.under ? t.y - POINT_H + 1 : t.y + t.h - 1;
    return t;
}

int tag_layout(const TagHead head[4], bool large, Rect view, Rect seen, MapQuad out[TAG_QUADS]) {
    static float lift[4]; // how far a tag has given way; it glides there
    Box taken[4];
    int n = 0, placed = 0;
    const int air = large ? 3 : 2; // free pixels between two names side by side, so that they never read as one word
    for (int s = 0; s < 4; s++) {
        if (!head[s].visible || !width[s][large]) {
            lift[s] = 0;
            continue;
        }
        Tag t = at_head(s, &head[s], large, view, seen);
        int y = t.y, step = t.under ? 1 : -1;
        for (int i = 0; i < placed; i++) {
            const Box *b = &taken[i];
            if (t.x >= b->x + b->w + air || t.x + t.w + air <= b->x || y >= b->y + b->h || y + t.h <= b->y) continue;
            y = step > 0 ? b->y + b->h : b->y - t.h;
            i = -1; // against all of them again; each round moves it on, so this ends
        }
        if ((float)y < seen.y || (float)(y + t.h) > seen.y + seen.h) y = t.y; // no room: rather over each other
        taken[placed++] = (Box){t.x, y, t.w, t.h};
        lift[s] += ((float)(y - t.y) - lift[s]) / 4;
        int moved = t.y + (int)(lift[s] + (lift[s] < 0 ? -0.5f : 0.5f));
        Box b = place(s, large), p = pointer(s, t.under);
        out[n++] = (MapQuad){.x = (int16_t)t.tip, .y = (int16_t)t.tip_y, .w = POINT_W, .h = POINT_H, .u = (uint16_t)p.x, .v = (uint16_t)p.y};
        out[n++] = (MapQuad){.x = (int16_t)t.x, .y = (int16_t)moved, .w = (uint16_t)t.w, .h = (uint16_t)t.h, .u = (uint16_t)b.x, .v = (uint16_t)b.y};
    }
    return n;
}

int tag_waiting(int who, Rect seen, MapQuad out[TAG_WAITING_QUADS]) {
    enum { DOWN = 12, SPACE_W = 3 }; // from the upper edge; of a space, beside the edges of the letters
    const int part[TAG_WAITING_QUADS] = {who < 0 ? SAY_OWN : SAY_FOR, -1, SAY_DOTS};
    int w[TAG_WAITING_QUADS], all = 0, n = who < 0 ? 1 : TAG_WAITING_QUADS;
    if (who >= 4 || (who >= 0 && !width[who][1])) return 0;
    for (int i = 0; i < n; i++) w[i] = part[i] < 0 ? width[who][1] : say_w[part[i]], all += w[i];
    if (n > 1) all += SPACE_W - 1; // the dots stand as close to the name as in one word
    int x = (int)(seen.x + (seen.w - (float)all) / 2), y = (int)seen.y + DOWN;
    for (int i = 0; i < n; i++) {
        const Box b = part[i] < 0 ? place(who, 1) : say_place(part[i]);
        if (i == 2) x--;
        out[i] = (MapQuad){.x = (int16_t)x, .y = (int16_t)y, .w = (uint16_t)w[i], .h = ROW_LARGE, .u = (uint16_t)b.x, .v = (uint16_t)b.y};
        x += w[i] + (i ? 0 : SPACE_W);
    }
    return n;
}

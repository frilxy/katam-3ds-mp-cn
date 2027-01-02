// Draws every menu screen on the host. ui_test <rom or -> <directory for pictures>
// or nametags over a game picture: ui_test <rom or -> <in.ppm> <out.ppm> left top x y x y x y x y <0, 1 = small, 2 = a long name>
#include "../source/ui/ui_menu.h"
#include "../source/ui/ui_tag.h"
#include "../source/ui/ui_int.h"
#include "../source/ui/ui_pause.h"
#include "../source/ui/game_select_cn.h"
#include "../source/nametag.h"
#include "../../port/core/paints.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 400, H = 484 };
static uint8_t page[H][W][3];
static uint16_t *texel[UI_TEX_COUNT], *spare;
static unsigned errors;

static uint16_t read(int t, int u, int v) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return texel[t][(v / 8 * (ui_tex_w[t] / 8) + u / 8) * 64 + z[u & 7] + 2 * z[v & 7]];
}

static void show_quad(const UiQuad *q, int left, int top, int w) {
    if (q->u + q->w > ui_tex_w[q->tex] || q->v + q->h > ui_tex_h[q->tex]) errors++;
    for (int y = 0; y < q->h; y++)
        for (int x = 0; x < q->w; x++) {
            uint16_t c = read(q->tex, q->u + (q->flip & MAP_FLIP_X ? q->w - 1 - x : x), q->v + y);
            int sx = q->x + x, sy = q->y + y;
            if (!(c & 1) || sx < 0 || sx >= w || sy < 0 || sy >= 240) continue;
            for (int k = 0; k < 3; k++) page[top + sy][left + sx][k] = (uint8_t)((c >> (11 - 5 * k) & 31) * 255 / 31);
        }
}

static void show(bool bottom) {
    UiList l = ui_list(bottom);
    int left = bottom ? 40 : 0, top = bottom ? 244 : 0, w = bottom ? 320 : 400;
    for (int i = 0; i < l.count; i++) show_quad(&l.quads[i], left, top, w);
}

static void save_page(const char *dir, const char *name) {
    char file[512];
    snprintf(file, sizeof file, "%s/%s.ppm", dir, name);
    FILE *f = fopen(file, "wb");
    if (!f) exit(1);
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(page, 1, sizeof page, f);
    fclose(f);
}

static void save(const char *dir, const char *name) {
    memset(page, 48, sizeof page);
    show(false), show(true);
    save_page(dir, name);
}

static uint16_t tag_texel(const uint16_t *tex, int u, int v) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return tex[(v / 8 * (TAG_TEX_W / 8) + u / 8) * 64 + z[u & 7] + 2 * z[v & 7]];
}
static unsigned open_edge;

// Nametags over a picture of the game, as large as the top screen shows it.
static int tags(char **arg) {
    static uint16_t tex[TAG_TEX_W * TAG_TEX_H];
    static uint8_t in[W * 240 * 3];
    static const char *const name[] = {"Ann", "Mr. Yellow_9", "gjpqy-Lime", "Lime.Kirby"}, *const wide[] = {"Ann", "Mr. Yellow_9", "WWWWWWWWWWWW", "Lime.Kirby"};
    int w = 0, h = 0, mode = atoi(arg[14]);
    FILE *f = fopen(arg[2], "rb");
    if (!f || fscanf(f, "P6 %d %d 255", &w, &h) != 2 || w > W || h > 240 || fgetc(f) == EOF || !fread(in, 1, sizeof in, f)) return 1;
    fclose(f);
    AppPicture p = {.width = (uint16_t)w, .height = (uint16_t)h, .left = (int16_t)atoi(arg[4]), .top = (int16_t)atoi(arg[5]),
                    .reason = w > 240 ? APP_WIDE_OK : APP_WIDE_ROOM};
    const PicturePlace none = {0}, at = picture_place(&p, mode == 1 ? PICTURE_SMALL : PICTURE_WIDE, &none);
    float scale = at.enlarged ? 1.5f : 1.0f;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < W; x++) {
            int u = (int)(((float)x + 0.5f - at.drawn.x) / scale), v = (int)(((float)y + 0.5f - at.drawn.y) / scale);
            bool on = (float)x >= at.drawn.x && (float)y >= at.drawn.y && u < w && v < h;
            for (int k = 0; k < 3; k++) page[y][x][k] = on ? in[(v * w + u) * 3 + k] : 0;
        }
    tag_init(tex);
    tag_set(mode == 2 ? wide : name, NULL);
    // The edge is dark, and complete: a letter never touches the picture behind it.
    for (int slot = 0; slot < 4; slot++) {
        TagHead one[4] = {{0}};
        MapQuad q[TAG_QUADS];
        one[slot] = (TagHead){120, 80, true};
        for (int large = 0; large < 2; large++) {
            int n = tag_layout(one, large, at.view, at.seen, q);
            for (int i = 0; i < n; i++)
                for (int y = 0; y < q[i].h; y++)
                    for (int x = 0; x < q[i].w; x++) {
                        uint16_t c = tag_texel(tex, q[i].u + x, q[i].v + y);
                        if (!(c & 1) || c >> 11 < 8) continue; // nothing, or edge
                        if (i == 0) continue; // the pointer lies half under its tag
                        for (int k = 0; k < 9; k++) {
                            int nx = x + k % 3 - 1, ny = y + k / 3 - 1;
                            if (nx < 0 || ny < 0 || nx >= q[i].w || ny >= q[i].h || !(tag_texel(tex, q[i].u + nx, q[i].v + ny) & 1)) open_edge++;
                        }
                    }
        }
    }
    TagHead head[4];
    for (int s = 0; s < 4; s++) head[s] = (TagHead){atoi(arg[6 + 2 * s]), atoi(arg[7 + 2 * s]), true};
    {
        MapQuad q[TAG_QUADS];
        int n = 0;
        for (int i = 0; i < 40; i++) n = tag_layout(head, at.enlarged, at.view, at.seen, q);
        for (int i = 0; i < n; i++)
            for (int y = 0; y < q[i].h; y++)
                for (int x = 0; x < q[i].w; x++) {
                    int sx = q[i].x + x, sy = q[i].y + y;
                    uint16_t c = tag_texel(tex, q[i].u + x, q[i].v + y);
                    if (sx < 0 || sy < 0 || sx >= W || sy >= 240) errors++;
                    else if (c & 1)
                        for (int k = 0; k < 3; k++) page[sy][sx][k] = (uint8_t)((c >> (11 - 5 * k) & 31) * 255 / 31);
                }
    }
    f = fopen(arg[3], "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%d 240\n255\n", W);
    fwrite(page, 1, W * 240 * 3, f);
    fclose(f);
    printf("%u tag pixels off the screen, %u without an edge\n", errors, open_edge);
    return errors || open_edge;
}

static UiView view;
extern unsigned ui_count;
extern char ui_misfit[]; // texts that were cut off or lack a letter in their own typeface

static uint32_t moment; // as the menu counts its pictures
static int picture(const UiView *v, const MapInput *in) { return moment++, ui_update(v, in); }

// One picture; a page of the game's bottom screen is drawn to its end.
static int update(const UiView *v, const MapInput *in) {
    int tapped = picture(v, in);
    while (ui_page_step()) {}
    return tapped;
}

static void run(int frames) {
    static const MapInput none;
    while (frames--) update(&view, &none);
}

static unsigned checks, wrong;
static void expect(bool ok, const char *what) {
    checks++;
    if (!ok) wrong++, printf("FAIL %s\n", what);
}

static void check_texts(const char *name) {
    if (ui_misfit[0]) printf("%s: \"%s\" ", name, ui_misfit);
    expect(!ui_misfit[0], "does not fit, or lacks a letter");
    ui_misfit[0] = 0;
}

// Every title that is written in the program, taken from its source: the literals in argument `at` of each call of `call`.
static int titles_of(const char *text, const char *call, int at, const char *file) {
    int found = 0;
    for (const char *p = text; (p = strstr(p, call));) {
        const bool other = p > text && (p[-1] == '_' || (p[-1] >= 'a' && p[-1] <= 'z')); // the end of a longer name
        p += strlen(call);
        for (int depth = 0, arg = 0; !other && *p && depth >= 0 && arg <= at; p++) {
            if (*p == '(') depth++;
            else if (*p == ')') depth--;
            else if (*p == ',' && !depth) arg++;
            else if (*p == '"') {
                char title[200];
                size_t n = 0;
                for (p++; *p && *p != '"'; p++)
                    if (n < sizeof title - 1) title[n++] = *p;
                title[n] = 0;
                if (!*p) return found;
                if (arg != at || !n) continue;
                char where[300];
                snprintf(where, sizeof where, "title in %s", file);
                expect(n < sizeof view.title, "a title is longer than its field");
                ui_page(&view, title, "Text", "Back", NULL), run(1), check_texts(where);
                found++;
            }
        }
    }
    return found;
}

static void check_titles(void) { // hosttest runs in ctr/
    static const char *const folder[] = {"source", "source/console", "source/ui"};
    static char code[1 << 18];
    int found = 0;
    for (size_t i = 0; i < sizeof folder / sizeof *folder; i++) {
        DIR *d = opendir(folder[i]);
        expect(d != NULL, "the source is there");
        for (struct dirent *e; d && (e = readdir(d));) {
            const size_t n = strlen(e->d_name);
            char name[400];
            if (n < 3 || strcmp(e->d_name + n - 2, ".c")) continue;
            snprintf(name, sizeof name, "%s/%s", folder[i], e->d_name);
            FILE *f = fopen(name, "rb");
            const size_t got = f ? fread(code, 1, sizeof code - 1, f) : 0;
            if (f) fclose(f);
            code[got] = 0;
            expect(got && got < sizeof code - 1, "a source file is read whole");
            found += titles_of(code, "ui_page(", 1, e->d_name) + titles_of(code, "page(", 0, e->d_name) + titles_of(code, "begin(", 3, e->d_name);
        }
        if (d) closedir(d);
    }
    printf("%d titles in the source\n", found);
    expect(found >= 15, "the titles were found");
}

// The empty scene behind the pages has no mirror image and no repetition: how much of what is not plain stands again
// at the other side of a line, or further on, in percent of the worst case.
static uint16_t scene[240][400];

static int same_share(int width, int from, int to, int dx, int line_x, int line_y) {
    int detail = 0, same = 0;
    for (int y = from; y < to; y += to - from > 100 ? 3 : 1)
        for (int x = 1; x < width; x++) {
            int u = line_x ? 2 * line_x - 1 - x : x + dx, v = line_y ? 2 * line_y - 1 - y : y, side = line_x ? 1 : -1;
            if (u < 1 || u >= width - 1 || v < from || v >= to || (line_x && u < x) || (line_y && v < y)) continue;
            if (scene[y][x] == scene[y][x - 1] && scene[v][u] == scene[v][u + side]) continue;
            detail++, same += scene[y][x] == scene[v][u] && scene[y][x - 1] == scene[v][u + side];
        }
    return detail > 200 ? same * 100 / detail : 0;
}

static int worst_scene(int width, int ground) {
    int most = 0, n;
#define WORST(...) if ((n = same_share(width, __VA_ARGS__)) > most) most = n
    for (int y = 12; y < ground - 12; y++) WORST(0, ground, 0, 0, y);
    for (int part = 0; part < 2; part++) // the landscape; the stars
        for (int d = 24; d < width - 40; d++) {
            WORST(part ? ground + 9 : 0, part ? 240 : ground, d, 0, 0);
            WORST(part ? ground + 9 : 0, part ? 240 : ground, 0, d + 8, 0);
        }
#undef WORST
    return most;
}

static void check_scenes(void) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    for (int low = 0; low < 2; low++) {
        int width = low ? 320 : 400, ground = 0;
        const uint16_t *px = spare + (low ? 512 * 256 : 0);
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < width; x++) scene[y][x] = px[(y / 8 * 64 + x / 8) * 64 + z[x & 7] + 2 * z[y & 7]];
        for (ground = 239; ground > 0 && scene[ground][0] == scene[239][0]; ground--) {}
        ground -= 7; // the white begins up to 7 rows below
        bool plain = true;
        for (int y = 0; y < (low ? 40 : 16); y++)
            for (int x = 0; x < width; x++) plain &= scene[y][x] == scene[0][0];
        expect(plain, "one blue at the top of the sky");
        int most = worst_scene(width, ground);
        printf("scene %d: at most %d%% stand again\n", low, most);
        expect(most < 40, "no mirror image and no repetition behind the pages");
        for (int y = 0; y < 60; y++) memcpy(scene[y], scene[119 - y], sizeof scene[y]);
        expect(worst_scene(width, ground) > 60, "a mirrored sky is found");
        for (int y = ground; y < 240; y++)
            for (int x = 120; x < width; x++) scene[y][x] = scene[y][x - 120];
        expect(same_share(width, ground + 9, 240, 120, 0, 0) > 60, "repeated stars are found");
    }
}

static int tap(int x, int y, int to_x, int to_y) {
    MapInput in = {0};
    update(&view, &in);
    in.down = true, in.x = (int16_t)x, in.y = (int16_t)y;
    int got = update(&view, &in);
    in.x = (int16_t)to_x, in.y = (int16_t)to_y;
    if (got == UI_NOTHING) got = update(&view, &in);
    in.down = false;
    return got == UI_NOTHING ? update(&view, &in) : -2; // it must not count before the finger is up
}

static uint32_t letter_dots[20];
static void letter_dot(int x, int y, uint16_t colour) {
    if (colour && y >= 0 && y < 20) letter_dots[y] |= 1u << (x & 31);
}

// All capitals and digits of a typeface stand on one line and are as high, and no two look the same.
static void check_letters(void) {
    static const char *const capitals[FONT_SMALL] = {
        [FONT_TEXT] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", [FONT_ENTRY] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ123", [FONT_TITLE] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ3",
        [FONT_FOOT] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", [FONT_BUTTON] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ", [FONT_VALUE] = "0123456789%"};
    static const char *const signs[FONT_SMALL] = {
        [FONT_TEXT] = ".,:'!?%&+-/()=_\"", [FONT_ENTRY] = "-", [FONT_TITLE] = "?-.", [FONT_FOOT] = ".,:-/!?'", [FONT_BUTTON] = ".", [FONT_VALUE] = ""};
    for (Font f = FONT_TEXT; f < FONT_SMALL; f++) {
        static uint32_t all[40][20];
        expect(font_has(f, capitals[f]) && font_has(f, signs[f]), "a letter is missing");
        for (int i = 0; capitals[f][i]; i++) {
            const char one[2] = {capitals[f][i], 0};
            memset(letter_dots, 0, sizeof letter_dots);
            font_draw_to(letter_dot, f, 0, 0, one, 1, -1);
            int top = 0, end = 19;
            while (top < 19 && !letter_dots[top]) top++;
            while (end > 0 && !letter_dots[end]) end--;
            expect(top == (f == FONT_TEXT && *one == 'W' && ui_art_ready()) && end == font_ink(f) - 1, one); // the game's own W is lower
            for (int k = 0; k < i; k++) expect(memcmp(all[k], letter_dots, sizeof letter_dots), "two letters look the same");
            memcpy(all[i], letter_dots, sizeof letter_dots);
        }
    }
    expect(!font_has(FONT_ENTRY, "&") && !font_has(FONT_TITLE, ","), "a missing letter is found"); // also without a ROM
}

// The measures that all pages share, see ui.c.
enum { GAP = 6, SPACE = 12, PITCH = 30, LEFT = 12, RIGHT = 308, BUTTON_TOP = 194, BUTTON_W = 145, BUTTON_H = 34, STAR = 16 };

// Every point of the screen: what is tapped there is one connected choice, large enough for a finger.
static void check_touch(const char *name) {
    enum { STEP = 4 };
    int least_x[32], least_y[32], most_x[32], most_y[32], hits[32] = {0};
    for (int y = 0; y < 240; y += STEP)
        for (int x = 0; x < 320; x += STEP) {
            int t = tap(x, y, x, y);
            if (t == UI_NOTHING) continue;
            if (t < 0 || t >= 32) { expect(false, name); return; }
            if (!hits[t]++) least_x[t] = most_x[t] = x, least_y[t] = most_y[t] = y;
            least_x[t] = x < least_x[t] ? x : least_x[t], most_x[t] = x > most_x[t] ? x : most_x[t];
            most_y[t] = y;
        }
    for (int i = 0; i < view.rows; i++) expect(hits[UI_ROW + i] > 0, name);
    for (int i = 0; i < UI_BUTTONS; i++) expect((hits[UI_BUTTON + i] > 0) == (view.button[i].label[0] && !view.button[i].dim), name);
    for (int t = 0; t < 32; t++) {
        if (!hits[t]) continue;
        int w = most_x[t] - least_x[t] + STEP, h = most_y[t] - least_y[t] + STEP, mx = least_x[t] + w / 2, my = least_y[t] + h / 2;
        expect(w >= BUTTON_W - STEP && h > PITCH - STEP && hits[t] == w / STEP * (h / STEP), name);
        expect(least_x[t] >= 8 && least_y[t] >= 8 && most_x[t] < 312 && most_y[t] < 232, name);
        expect(tap(mx, my, 1, 1) == UI_NOTHING && tap(1, 1, mx, my) == UI_NOTHING, name); // slid off, slid on
    }
}

typedef struct { int x0, y0, x1, y1; } Seen; // the corners of what is visible

static Seen quad_seen(const UiQuad *q) {
    Seen s = {999, 999, -1, -1};
    for (int y = 0; y < q->h; y++)
        for (int x = 0; x < q->w; x++) {
            if (!(read(q->tex, q->u + (q->flip & MAP_FLIP_X ? q->w - 1 - x : x), q->v + y) & 1)) continue;
            int at_x = q->x + x, at_y = q->y + y;
            if (at_x < s.x0) s.x0 = at_x;
            if (at_x > s.x1) s.x1 = at_x;
            if (at_y < s.y0) s.y0 = at_y;
            if (at_y > s.y1) s.y1 = at_y;
        }
    return s;
}

static bool near(int twice_a, int twice_b) { return abs(twice_a - twice_b) <= 2; } // a pixel

// What is written in a button is in its middle, by the pixels that are visible.
static void check_button(int x, int y, int w, int h, const char *label, const char *name) {
    uint16_t field = read(UI_TEX_BOTTOM, x + 9, y + 9);
    Seen s = {999, 999, -1, -1};
    for (int j = y + 7; j < y + h - 6; j++)
        for (int i = x + 6; i < x + w - 6; i++) {
            if (read(UI_TEX_BOTTOM, i, j) == field) continue;
            if (i < s.x0) s.x0 = i;
            if (i > s.x1) s.x1 = i;
            if (j < s.y0) s.y0 = j;
            if (j > s.y1) s.y1 = j;
        }
    int below = strpbrk(label, "gjpqy") ? 3 : 0; // these letters go below the line
    expect(s.x1 > 0 && s.x0 >= x + 8 && s.x1 < x + w - 8, name);
    expect(near(s.x0 + s.x1, 2 * x + w - 1), name);
    expect(abs(s.y0 + s.y1 - (2 * y + h - 1)) <= 2 + below, name);
}

// The letter on the sign of a button is exactly in the middle of the ring, by the pixels that are visible: half a pixel
// is seen at this size. The ring and its field are the same from all sides.
static void check_keys(void) {
    static const char *const name[KEYS] = {"sign A", "sign B", "sign X", "sign START", "sign SELECT", "sign Y", "sign L", "sign R", "sign ZL", "sign ZR", "sign up", "sign down", "sign left", "sign right"};
    for (int k = 0; k < KEYS; k++) {
        const Pic *p = &art.key[k];
        expect(p->w == (k == KEY_START ? START_W : k == KEY_SELECT ? SELECT_W : k == KEY_L || k == KEY_R ? SHOULDER_W : k == KEY_ZL || k == KEY_ZR ? Z_W : KEY_W) && p->h == KEY_H, name[k]);
        Seen s = {999, 999, -1, -1};
        for (int y = 0; y < p->h; y++) {
            int from = 0, to = p->w - 1; // inside the ring
#define AT(x) p->px[y * p->w + (x)]
            while (from < p->w && !AT(from)) from++;
            while (to >= 0 && !AT(to)) to--;
            expect(from < to && from + to == p->w - 1 && AT(from) == KEY_WHITE && AT(to) == KEY_WHITE, name[k]);
            while (from < to && AT(from) == KEY_WHITE) from++;
            while (to > from && AT(to) == KEY_WHITE) to--;
            for (int x = from; from < to && x <= to; x++) { // else a row of the ring only
                if (AT(x) != KEY_WHITE) continue;
                if (x < s.x0) s.x0 = x;
                if (x > s.x1) s.x1 = x;
                if (y < s.y0) s.y0 = y;
                if (y > s.y1) s.y1 = y;
            }
        }
#undef AT
        expect(s.x1 > 0 && s.x0 + s.x1 == p->w - 1 && s.y0 + s.y1 == p->h - 1, name[k]);
        expect(s.x0 >= 3 && s.y0 == 4, name[k]); // room for the edge, and all letters of one height
    }
    for (int y = 0; y < KEY_H; y++) // one arrow, turned
        for (int x = 0; x < KEY_W; x++) {
            const int c = art.key[KEY_UP].px[y * KEY_W + x], m = KEY_W - 1;
            expect(art.key[KEY_DOWN].px[(m - y) * KEY_W + x] == c && art.key[KEY_LEFT].px[x * KEY_W + y] == c && art.key[KEY_RIGHT].px[x * KEY_W + m - y] == c, name[KEY_UP]);
        }
    for (int k = 0; k < KEYS; k++)
        for (int o = 0; o < k; o++) expect(art.key[k].w != art.key[o].w || memcmp(art.key[k].px, art.key[o].px, (size_t)(art.key[k].w * KEY_H)), name[k]);
    expect(art.key_pal[0][KEY_WHITE] == 0x7FFF && art.key_pal[1][KEY_WHITE] != 0x7FFF, "a sign that is grey");
}

static int free_h(void) { return view.button[2].label[0] ? BUTTON_TOP - GAP - BUTTON_H : BUTTON_TOP; } // above the buttons
// "Waiting for NAME..." and "Reconnecting..." on the top screen: whole, in the middle, and spaced as one sentence.
static void check_waiting(void) {
    static uint16_t tex[TAG_TEX_W * TAG_TEX_H];
    static const char *const name[] = {"Ann", "Mr. Yellow_9", "gjpqy-Lime", "WWWWWWWWWWWW"};
    static const Rect seen[] = {{0, 0, 400, 240}, {20, 0, 360, 240}, {80, 40, 240, 160}};
    tag_init(tex), tag_set(name, NULL);
    for (int who = -1; who < 4; who++)
        for (int k = 0; k < 3; k++) {
            MapQuad q[TAG_WAITING_QUADS];
            const int n = tag_waiting(who, seen[k], q);
            int from = 999, to = -1, last = -1;
            expect(n == (who < 0 ? 1 : 3), "the waiting: its parts");
            for (int i = 0; i < n; i++) {
                int x0 = 999, x1 = -1;
                expect(q[i].u + q[i].w <= TAG_TEX_W && q[i].v + q[i].h <= TAG_TEX_H, "the waiting: inside its texture");
                for (int y = 0; y < q[i].h; y++)
                    for (int x = 0; x < q[i].w; x++)
                        if (tag_texel(tex, q[i].u + x, q[i].v + y) & 1) x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1;
                expect(x0 <= 1 && x1 >= q[i].w - 2 && q[i].y == q[0].y, "the waiting: nothing cut off, all on one line");
                x0 += q[i].x, x1 += q[i].x;
                if (i) expect(i == 1 ? x0 - last >= 3 && x0 - last <= 6 : x0 - last >= -1 && x0 - last <= 2, "the waiting: spaces");
                from = x0 < from ? x0 : from, last = to = x1;
            }
            expect(near(from + to, (int)(2 * seen[k].x + seen[k].w) - 1) && from >= seen[k].x && to < seen[k].x + seen[k].w && q[0].y == (int)seen[k].y + 12, "the waiting: in the middle");
        }
    tag_set((const char *const[4]){NULL}, NULL);
    expect(!tag_waiting(2, seen[0], (MapQuad[TAG_WAITING_QUADS]){{0}}), "nobody of that name");
}

// The names in the colours of the spray paints: a new colour alone draws a name again, all 24 are light enough for letters
// with a dark edge, and no two are alike. dir: the 24 names below each other, on the blue of a window and on grey.
static void check_name_colours(const char *dir) {
    static uint16_t tex[TAG_TEX_W * TAG_TEX_H];
    static const char *const name[] = {"Mr. Yellow_9", "gjpqy-Lime", "Ann", "WWWWWWWWWWWW"};
    static const uint8_t under[2][3] = {{0, 123, 255}, {110, 110, 100}};
    tag_init(tex);
    expect(tag_set(name, NULL) && !tag_set(name, NULL), "a name is drawn once");
    memset(page, 24, sizeof page);
    for (int c = 0; c < 24; c++) {
        const uint8_t all[4] = {(uint8_t)c, (uint8_t)c, (uint8_t)c, (uint8_t)c}, *rgb = name_colour(1, (uint8_t)c);
        expect(rgb[0] * 30 + rgb[1] * 59 + rgb[2] * 11 >= (c < 14 ? 14000 : 12000), "a colour too dark for a name"); // ours: as the design was accepted
        for (int d = 0; d < c; d++) {
            const uint8_t *o = name_colour(0, (uint8_t)d);
            expect(abs(rgb[0] - o[0]) + abs(rgb[1] - o[1]) + abs(rgb[2] - o[2]) >= (c < 14 ? 60 : 50), "two colours too much alike");
        }
        expect(c < 4 ? name_colour(c, 0xFF) == rgb : name_colour(1, 200) == name_colour(1, 1), "the slot's own colour");
        expect(tag_set(name, all) && !tag_set(name, all), "a new colour draws the name again");
        for (int k = 0; k < 2; k++)
            for (int y = 0; y < 18; y++)
                for (int x = 0; x < 110; x++) {
                    uint16_t v = tag_texel(tex, x, 48 + (c % 2) * 18 + y);
                    uint8_t *to = page[3 + c / 2 * 19 + y][8 + (c % 2 * 2 + k) * 97 + x % 97];
                    if (x >= 97) continue;
                    to[0] = v & 1 ? (uint8_t)(v >> 11 << 3) : under[k][0], to[1] = v & 1 ? (uint8_t)(v >> 6 << 3) : under[k][1], to[2] = v & 1 ? (uint8_t)(v >> 1 << 3) : under[k][2];
                }
    }
    // RAINBOW's names: every letter has its own colour, the same wherever it stands, and spaces do not count.
    const uint8_t rainbow[4] = {PAINT_RAINBOW, PAINT_RAINBOW, PAINT_RAINBOW, PAINT_RAINBOW};
    static const char *const word[] = {"A b", "WWWWWWWWWWWW", "Ann", "gjpqy-Lime"};
    static const int many[] = {2, 12, 3, 10}, colours[] = {2, 7, 3, 7};
    expect(tag_set(word, rainbow), "RAINBOW's names");
    for (int s = 0; s < 4; s++)
        for (int large = 0; large < 2; large++) {
            unsigned seen = 0, order = 0;
            const int from = large ? 48 + s * 18 : s * 12;
            for (int x = 0; x < 160; x++)
                for (int y = from; y < from + (large ? 18 : 12); y++)
                    for (int k = 0; k < 7; k++) {
                        const uint8_t *c = kPaintLetters[k];
                        if (tag_texel(tex, x, y) != ((c[0] >> 3) << 11 | (c[1] >> 3) << 6 | (c[2] >> 3) << 1 | 1)) continue;
                        if (many[s] <= 7) order |= seen >> (k + 1); // from the left to the right as in the table
                        seen |= 1u << k;
                    }
            expect(__builtin_popcount(seen) == colours[s] && !order && name_letters(word[s]) == many[s], "RAINBOW's name: letter by letter");
        }
    expect(tag_set(name, NULL), "back to the colours of the slots");
    char to_file[300];
    snprintf(to_file, sizeof to_file, "%s/48_name_colours.ppm", dir);
    FILE *f = fopen(to_file, "wb");
    if (f) fprintf(f, "P6\n%d %d\n255\n", W, H), fwrite(page, 1, sizeof page, f), fclose(f);
}

static int row_h(void) {
    return view.kind == UI_TITLE || (view.kind == UI_ROWS && !view.total && view.rows >= 2 && view.rows <= 3) ? 36 : 27;
}
static int row_y(int i) {
    int pitch = row_h() == 36 ? 45 : PITCH;
    return (free_h() - ((view.rows - 1) * pitch + row_h()) + 1) / 2 + i * pitch;
}
static int cursor_y(void) {
    int y = row_y(view.cursor) - (row_h() == 36 ? 5 : 10);
    return y < 0 ? 0 : y;
}

static int value_x, label_top, label_end;
// Label and value of a row are complete, and there is room between them and at the end of the bar.
// A name and a value: two fields with a gap between them, the second ones in the column of the others.
static void check_name_row(int i, const char *name) {
    const int y = row_y(i);
    int edge[4] = {0}, edges = 0, ink = 999;
    const uint16_t bar = read(UI_TEX_BOTTOM, 64, y + 4);
    for (int x = 65; x < RIGHT - 9; x++) {
        const uint16_t c = read(UI_TEX_BOTTOM, x, y + 4);
        bool line = c != bar;
        for (int k = 4; k < row_h() - 4; k++) line &= read(UI_TEX_BOTTOM, x, y + k) == c;
        if (line && edges < 4) edge[edges] = x;
        edges += line;
        for (int k = 5; k < row_h() - 6 && edges == 1 && !line; k++)
            if (read(UI_TEX_BOTTOM, x, y + k) != read(UI_TEX_BOTTOM, edge[0] + 1, y + 5) && x < ink) ink = x;
    }
    expect(edges == 4 && edge[2] - edge[1] == GAP + 1 && edge[3] == RIGHT - 13 && ink >= edge[0] + 4 && ink <= edge[0] + 8, name);
    if (value_x && value_x != edge[2]) expect(false, "values in one column");
    value_x = edge[2];
}

static void check_row(int i, const char *name) {
    int y = row_y(i);
    if (view.row[i].name) {
        check_name_row(i, name);
        return;
    }
    uint16_t field = read(UI_TEX_BOTTOM, 66, y + 4);
    const bool sign = view.row[i].key && view.row[i].key != '?';
    const int most = sign ? RIGHT - 12 - 72 : RIGHT - 12;
    int box = most, first = most, last = 0, top = 99, end = 0;
    bool white = false;
    for (int x = 68; x < most && box == most; x++) { // the edge of the value: a column in one colour
        uint16_t c = read(UI_TEX_BOTTOM, x, y + 4);
        bool edge = c != field;
        for (int k = 4; k < row_h() - 4; k++) edge &= read(UI_TEX_BOTTOM, x, y + k) == c;
        if (edge) box = x;
        for (int k = 4; k < row_h() - 4 && !edge; k++) {
            uint16_t colour = read(UI_TEX_BOTTOM, x, y + k);
            if (colour == field) continue;
            white |= colour == 0xFFFF;
            if (x < first) first = x;
            last = x, top = k < top ? k : top, end = k > end ? k : end;
        }
    }
    expect(white, "white edge on the label");
    if (view.kind == UI_TITLE) expect(near(first + last, LEFT + STAR + RIGHT - 1), "main menu label centred");
    if ((unsigned char)view.row[i].label[0] >= 128) {
        // A 16-pixel cell with a 1-pixel outline; strokes need not touch both boundaries.
        int start = (row_h() - 16) / 2;
        expect(top >= start - 1 && end <= start + 16 && end - top >= 14 && abs(top + end - (2 * start + 15)) <= 2, "Chinese label centred in the bar");
    } else {
        int start = (row_h() + 1 - font_ink(FONT_ENTRY)) / 2;
        if (!label_end) label_top = top - start, label_end = end - start;
        expect(top - start == label_top && end - start == label_end && abs(top + end - (row_h() - 1)) <= 1, "labels of one height, in the middle of the bar");
    }
    if (sign) { // in the middle of the field that the other pages have there
        Seen s = {999, 999, -1, -1};
        for (int k = 1; k < row_h() - 1; k++)
            for (int x = most; x < RIGHT - 12; x++) {
                if (k < 3 || k > row_h() - 4 || read(UI_TEX_BOTTOM, x, y + k) == field) continue;
                if (x < s.x0) s.x0 = x;
                if (x > s.x1) s.x1 = x;
                if (y + k < s.y0) s.y0 = y + k;
                if (y + k > s.y1) s.y1 = y + k;
            }
        expect(s.x1 > 0 && near(s.x0 + s.x1, 2 * most + 71) && s.y0 == y + (row_h() - 16) / 2 && s.y1 == s.y0 + 15, "the sign of a button in a row");
    }
    if (view.row[i].value[0]) { // the fields of a page are one column
        if (value_x && value_x != box) expect(false, "values in one column");
        value_x = box;
    }
    expect(last > 68 && last < box - 3 && (box < most) == (view.row[i].value[0] || view.row[i].key == '?'), name);
    int margin = view.rows == 6 ? 8 : SPACE;
    expect(y >= margin && y + row_h() <= free_h() - margin, name);
}

// The window under the players of the lobby: in its place, with the text in the middle.
static void check_text_box(void) {
    if (view.kind != UI_LOBBY || !view.alert[0]) return;
    Seen s = {999, 999, -1, -1};
    int top = 0, bottom = 0;
    uint16_t field = read(UI_TEX_TOP, 384, 180), white = 0xFFFF;
    for (int y = 152; y < 216; y++) {
        bool in = read(UI_TEX_TOP, 384, y) == field;
        if (in && !top) top = y;
        if (in) bottom = y;
        for (int x = 17; x < 383 && in; x++) {
            if (read(UI_TEX_TOP, x, y) != white) continue;
            if (x < s.x0) s.x0 = x;
            if (x > s.x1) s.x1 = x;
            if (y < s.y0) s.y0 = y;
            if (y > s.y1) s.y1 = y;
        }
    }
    expect(top >= 160 && bottom < 206, "lobby text: window in its place");
    expect(s.x0 >= 19 && s.x1 <= 380 && near(s.x0 + s.x1, 399), "lobby text: in the middle");
    expect(s.y0 - top >= 4 && bottom - s.y1 >= 2, "lobby text: space above and below");
}

typedef struct { int x0, y0, x1, y1; } Area;

// What differs from another picture of the bottom screen; the last arguments leave out a part of it.
static Area differs(const uint16_t *from, int x0, int y0, int x1, int y1) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    Area a = {999, 999, -1, -1};
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            if (from[(y / 8 * 64 + x / 8) * 64 + z[x & 7] + 2 * z[y & 7]] == read(UI_TEX_BOTTOM, x, y)) continue;
            if (x < a.x0) a.x0 = x;
            if (x > a.x1) a.x1 = x;
            if (y < a.y0) a.y0 = y;
            if (y > a.y1) a.y1 = y;
        }
    return a;
}

// All pages end at the same edges, and what lights up is what was touched: a row or button, in its own place.
static void check_block(const char *name) {
    static uint16_t was[512 * 256];
    const uint16_t *empty = spare + 512 * 256;
    const MapInput up = {0};
    int buttons = (view.button[0].label[0] != 0) + (view.button[1].label[0] != 0);
    update(&view, &up);
    const int right = view.total > view.rows ? RIGHT : 320; // beside a long list there is its mark
    Area all = differs(empty, 0, 0, right, 240), rows = differs(empty, 0, 0, right, free_h());
    if (all.x1 >= 0) expect(all.x0 >= LEFT && all.x1 < RIGHT && all.y0 >= (view.rows == 6 ? 8 : SPACE) && all.y1 < 240 - SPACE, "the edges");
    if (buttons == 2) expect(all.x0 == LEFT && all.x1 == RIGHT - 1 && all.y1 == 240 - SPACE - 1, "the edges of two buttons");
    if (view.rows) expect(near(rows.x0 + rows.x1, LEFT + STAR + RIGHT - 1) && abs(rows.y0 + rows.y1 - (free_h() - 1)) <= 1, "the rows in the middle");
    const UiView keep = view;
    view.cursor = -1;
    update(&view, &up);
    memcpy(was, texel[UI_TEX_BOTTOM], sizeof was);
    for (int i = 0; i < view.rows + UI_BUTTONS; i++) {
        int b = i - view.rows;
        if (b >= 0 && (!view.button[b].label[0] || view.button[b].dim)) continue;
        int x = b < 0 ? LEFT : buttons == 1 ? (320 - BUTTON_W) / 2 : LEFT + b * (BUTTON_W + GAP), y = b < 0 ? row_y(i) : BUTTON_TOP;
        int w = b < 0 ? RIGHT - LEFT : BUTTON_W, h = b < 0 ? row_h() : BUTTON_H;
        if (b == 2) x = LEFT, y = free_h(), w = RIGHT - LEFT; // the wide one
        for (int corner = 0; corner < 5; corner++) {
            const MapInput in = {.down = true, .x = (int16_t)(corner == 4 ? x + w / 2 : corner & 1 ? x + w - 1 : x), .y = (int16_t)(corner == 4 ? y + h / 2 : corner & 2 ? y + h - 1 : y)};
            update(&view, &in);
            Area lit = differs(was, 0, 0, 320, 240);
            // The corners of a button are round, and a bar begins after the star.
            if (b < 0 && view.row[i].dim) expect(lit.x1 < 0, "a grey row does not light up");
            else expect(lit.x0 >= x && lit.x0 <= x + (b < 0 ? STAR + 2 : 4) && lit.x1 < x + w && lit.x1 >= x + w - 5 && lit.y0 >= y && lit.y0 <= y + 4 && lit.y1 < y + h && lit.y1 >= y + h - 5, name);
            expect(update(&view, &up) == (b < 0 ? UI_ROW + i : UI_BUTTON + b), name);
            expect(!memcmp(was, texel[UI_TEX_BOTTOM], sizeof was), "as before the tap");
        }
    }
    view = keep;
    update(&view, &up);
}

// Windows with capitals only: from the edge to the letters it is the same above and below, for any number of lines.
static void check_windows(void) {
    static const char *const text[] = {"HHHH", "HHHH\nHHHH", "HHHH\nHHHH\nHHHH", "HHHH\nHHHH\nHHHH\nHHHH", "H\nH\nH\nH\nH\nH\nH"};
    static const struct { UiKind kind; int tex, left, width, pad; } window[] = {
        {UI_WINDOW, UI_TEX_TOP, 28, 344, 10}, {UI_ASK, UI_TEX_TOP, 52, 296, 18}, {UI_LOBBY, UI_TEX_TOP, 12, 376, 10}, {UI_PLAY, UI_TEX_BOTTOM, 12, 296, 10}};
    static uint16_t empty[2][512 * 256];
    static UiView v;
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 5; i++) {
            if ((window[k].kind == UI_LOBBY && i > 1) || (window[k].kind != UI_WINDOW && i > 2)) continue;
            Seen box = {999, 999, -1, -1}, ink = box;
            for (int pass = 0; pass < 2; pass++) {
                memset(&v, 0, sizeof v);
                v.kind = window[k].kind, v.progress = v.number = -1;
                const char *s = pass ? text[i] : "";
                if (v.kind == UI_PLAY) strcpy(v.below, s);
                else if (v.kind == UI_LOBBY) strcpy(v.alert, s);
                else strcpy(v.text, s);
                update(&v, &(MapInput){0});
                if (!pass) memcpy(empty[window[k].tex], texel[window[k].tex], sizeof empty[0]);
            }
            uint16_t *now = texel[window[k].tex];
            for (int y = 0; y < 240; y++)
                for (int x = 0; x < 400; x++) {
                    uint16_t c = read(window[k].tex, x, y);
                    texel[window[k].tex] = empty[window[k].tex];
                    bool same = c == read(window[k].tex, x, y);
                    texel[window[k].tex] = now;
                    if (same) continue;
                    if (x < box.x0) box.x0 = x;
                    if (x > box.x1) box.x1 = x;
                    if (y < box.y0) box.y0 = y;
                    if (y > box.y1) box.y1 = y;
                }
            for (int y = box.y0 + 3; y <= box.y1 - 3; y++) // not the clouds behind its corners
                for (int x = box.x0 + 4; x <= box.x1 - 4; x++) {
                    if (read(window[k].tex, x, y) != 0xFFFF) continue;
                    if (x < ink.x0) ink.x0 = x;
                    if (x > ink.x1) ink.x1 = x;
                    if (y < ink.y0) ink.y0 = y;
                    if (y > ink.y1) ink.y1 = y;
                }
            expect(box.x0 == window[k].left && box.x1 == window[k].left + window[k].width - 1, "a window is as wide as the block");
            expect(ink.y0 - box.y0 == window[k].pad && box.y1 - ink.y1 == window[k].pad, "the same space above and below");
            expect(near(ink.x0 + ink.x1, box.x0 + box.x1), "text in the middle");
        }
}

static void check_looks(const char *name) {
    check_texts(name);
    int buttons = (view.button[0].label[0] != 0) + (view.button[1].label[0] != 0);
    for (int press = 0; press < 2; press++)
        for (int i = 0; i < UI_BUTTONS; i++) {
            if (!view.button[i].label[0]) continue;
            int x = buttons == 1 ? (320 - BUTTON_W) / 2 : LEFT + i * (BUTTON_W + GAP), y = BUTTON_TOP, w = BUTTON_W, h = BUTTON_H;
            if (i == 2) x = LEFT, y = free_h(), w = RIGHT - LEFT;
            MapInput in = {.down = press, .x = (int16_t)(x + 9), .y = (int16_t)(y + 9)}, off = {.down = press, .x = 1, .y = 1};
            run(1);
            update(&view, &in);
            check_button(x, y, w, h, view.button[i].label, name);
            update(&view, &off);
            run(1);
        }
    value_x = 0;
    for (int i = 0; i < view.rows; i++) check_row(i, name);
    check_block(name);
    // The star stays in one place while it turns; the Kirbys of the lobby stand level with their bars.
    for (int t = 0; t < 80; t++) {
        run(1);
        UiList l = ui_list(true);
        for (int i = 1; i < l.count; i++) {
            Seen s = quad_seen(&l.quads[i]);
            expect(s.x0 >= LEFT && near(s.x0 + s.x1, 2 * (LEFT + 16) - 1) && near(s.y0 + s.y1, 2 * cursor_y() + 31) && l.quads[i].y >= 0 && (view.cursor == 0 || s.y0 > row_y(view.cursor - 1) + row_h() - 12), "star");
        }
        l = ui_list(false);
        for (int i = 1; i < l.count; i++) {
            Seen s = quad_seen(&l.quads[i]);
            expect(s.x0 >= 0 && s.x1 < 400 && s.y1 < 216, "a Kirby off the ground");
            if (view.kind != UI_LOBBY) continue;
            int slot = 0;
            for (int left = i; slot < 4; slot++)
                if (view.player[slot].present && !--left) break;
            expect(s.x1 < LEFT + 25 && s.x0 >= LEFT && s.y0 >= 36 + slot * PITCH && s.y1 < 36 + slot * PITCH + 24, "a Kirby in the lobby");
        }
    }
}

// The spray in the lobby, against the original's own words for it: x = 0x70 - (9 * sin(t * 0x800 / 30) >> 14) and
// y = 0x81 + 18 * t / 30 for t = 1..30, with the Kirby at 0x70, 0x8A, and the pictures of its animation in turn.
static void check_spray(void) {
    static uint16_t before[2][32 * 32];
    const uint8_t own[4] = {255, 255, 255, 255}, next[4] = {13, 4, 255, 0};
    ui_kirbys(own, 0), run(40);
    for (int round = 0; round < 2; round++) { // the second one begins in the middle of the first
        ui_kirbys(next, 0xF);
        for (int t = 0; t <= 30 + (round ? 20 : -15); t++) {
            run(1);
            UiList l = ui_list(false);
            const bool on = t >= 1 && t <= 30;
            expect(l.count == (on ? 9 : 5), "spray: how long it takes");
            for (int s = 0; s < 4 && on; s++) {
                const UiQuad *k = &l.quads[1 + s], *q = &l.quads[5 + s];
                const int sine = (int)floor(sin((t * 0x800 / 30 & 0x3FF) * 6.283185307 / 1024) * 16384 + 0.5);
                const int kx = k->x + 16, ky = k->y + 20;
                expect(q->x + 8 == kx - (int)floor(9 * sine / 16384.0) && q->y + 8 == ky - 9 + 18 * t / 30, "spray: its way");
                expect(k->v == 160 && k->u == s * 32, "spray: the Kirby stands");
                expect(q->w == 16 && q->h == 16 && q->x >= 0 && q->x + 16 <= LEFT + 34, "spray: neither cut off nor over the name");
            }
        }
    }
    // The other colours arrive without a spray, and at once.
    for (int k = 0; k < 2; k++) {
        ui_kirbys(k ? next : own, 0), run(1);
        expect(ui_list(false).count == 5, "a colour without a spray");
        for (int i = 0; i < 32 * 32; i++) before[k][i] = read(UI_TEX_SPRITES, i % 32, i / 32);
    }
    expect(memcmp(before[0], before[1], sizeof before[0]) != 0, "a colour without a spray: it is there");
    ui_kirbys(own, 0), run(1);
}

// RAINBOW, GOLD, SILVER and CRYSTAL move on the small Kirby that is shown, by the rule in port/core/paints.h, worked out here pixel
// by pixel from the same Kirby in COBALT, whose colours all differ. The others and the next pages are not touched.
static void check_moving(void) {
    const uint8_t plain[4] = {PAINT_COBALT, PAINT_COBALT, PAINT_COBALT, PAINT_COBALT}, own[4] = {255, 255, 255, 255};
    static uint8_t entry[4][12][32 * 32];
    static uint16_t was[32 * 32];
    if (!ui_art_ready()) return;
    ui_kirbys(plain, 0), run(40);
    for (int s = 0; s < 4; s++)
        for (int k = 0; k < 11; k++)
            for (int i = 0; i < 32 * 32; i++) {
                const int cell = k < 10 ? s * 10 + k : 40 + s;
                const uint16_t v = read(UI_TEX_SPRITES, cell % 8 * 32 + i % 32, cell / 8 * 32 + i / 32);
                entry[s][k][i] = 0;
                for (int c = 1; c < 16; c++) {
                    const uint16_t p = kPaintBody[0][c];
                    if (v == (uint16_t)(p << 11 | (p & 0x3E0) << 1 | (p >> 9 & 0x3E) | 1)) entry[s][k][i] = (uint8_t)c;
                }
            }
    for (int first = PAINT_RAINBOW; first < PAINT_END; first++) {
        const uint8_t next[4] = {(uint8_t)first, 3, (uint8_t)(first == PAINT_CRYSTAL ? PAINT_RAINBOW : first + 1), PAINT_PLUM};
        int changes = 0;
        ui_kirbys(next, 0), run(1);
        for (int t = 0; t < 400; t++) {
            ui_count = 0, run(1);
            expect(ui_count <= 2 * 32 * 32, "moving paints: little to draw");
            const UiList list = ui_list(false);
            for (int s = 0; s < 4; s += 2) {
                const UiQuad *q = &list.quads[1 + s];
                const int at = q->v / 32 * 8 + q->u / 32, k = at < 40 ? at % 10 : 10;
                const PaintSheen *sheen = paint_sheen(next[s]);
                int off[2] = {0}; // drawn in this frame, or in the one before
                expect(at < 40 ? at / 10 == s : at == 40 + s, "moving paints: whose picture");
                for (int back = 0; back < 2; back++)
                    for (int i = 0; i < 32 * 32; i++) {
                        const int c = entry[s][k][i];
                        uint16_t pal[16];
                        paint_colours(next[s], moment - (unsigned)back, false, pal);
                        const uint16_t p = sheen ? sheen->body[paint_sheen_row(sheen, moment - (unsigned)back, i % 32 - 16, i / 32 - 20)][c] : pal[c];
                        off[back] += c && read(UI_TEX_SPRITES, q->u + i % 32, q->v + i / 32) != (uint16_t)(p << 11 | (p & 0x3E0) << 1 | (p >> 9 & 0x3E) | 1);
                    }
                expect(!off[0] || !off[1], "moving paints: every pixel");
                if (s) continue;
                for (int i = 0; i < 32 * 32; i++) {
                    const uint16_t v = read(UI_TEX_SPRITES, q->u + i % 32, q->v + i / 32);
                    if (v != was[i]) changes++;
                    was[i] = v;
                }
            }
        }
        expect(changes > 1000, "moving paints: they move");
    }
    ui_kirbys(own, 0), run(40);
    for (int i = 0; i < 32 * 32; i++) was[i] = read(UI_TEX_SPRITES, i % 32, i / 32);
    ui_kirbys((uint8_t[4]){PAINT_RAINBOW, 255, 255, 255}, 0), run(30), ui_kirbys(own, 0), run(1);
    bool back = true;
    for (int i = 0; i < 32 * 32; i++) back &= was[i] == read(UI_TEX_SPRITES, i % 32, i / 32);
    expect(back, "moving paints: gone with the colour");
}

// The small Kirby beside the name on the pause screens: the same dots in every paint, and of one with a sheen each dot as its place
// in the sprite says, at the frame that the heads on the map have.
static void check_pause(void) {
    enum { PW = 400, PH = 240 + 32 }; // the Kirby stands near the lower edge
    static uint16_t px[PH * PW];
    static uint8_t head[32 * 32];
    Pic p = {32, 32, head};
    const Anim a = rd_anim(0x08350AAC);
    int found = 0, first = 0;
    if (!ui_art_ready()) return;
    art_sprite(&p, a.anim, a.variant, 0, 16, 20);
    while (first < 32 * 32 - 1 && !head[first]) first++;
    pause_init();
    for (int c = PAINT_OURS; c < PAINT_END; c++)
        for (int wide = 0; wide < 2; wide++) {
            const AppPicture pic = {.pixels = px, .width = wide ? 400 : 240, .height = wide ? 240 : 160, .stride = PW, .left = wide ? 80 : 0, .top = wide ? 40 : 0, .colours = APP_BGR555};
            const AppPause who = {.page = APP_PAUSE_WORLD, .colour = (uint8_t)c, .ink = 0x1234, .edge = 0x4321};
            const PaintSheen *sheen = paint_sheen(c);
            const uint32_t frame = c == PAINT_RAINBOW ? 56 : 100;
            for (int i = 0; i < PH * PW; i++) px[i] = 0x8000;
            pause_draw(&pic, &who, "Ann");
            found = 0;
            for (int at = 0; at < (PH - 32) * PW && !found; at++) {
                bool same = at % PW <= PW - 32;
                for (int i = first; same && i < 32 * 32; i++) {
                    const int row = sheen ? paint_sheen_row(sheen, frame, i % 32 - 16, i / 32 - 20) : 0;
                    if (head[i]) same = px[at + i / 32 * PW + i % 32] == (sheen ? sheen->body[row] : kPaintBody[c - PAINT_OURS])[head[i]];
                }
                found += same;
            }
            expect(found == 1, "the Kirby on the pause screen");
        }
}

// A new ping or colour in the lobby takes little drawing, and looks like the whole page drawn again.
static void check_pings(void) {
    static uint16_t little[512 * 256];
    static const int ping[] = {7, 1188, -1, 999, 31};
    const UiView before = view;
    for (int i = 0; i < 20; i++) {
        view.player[i % 4].ping_ms = ping[i % 5], view.player[(i + 1) % 4].ping_ms = ping[(i + 2) % 5];
        view.player[i % 3].colour = (uint8_t)(i % 14);
        ui_count = 0, run(1);
        expect(ui_count > 0 && ui_count < 2 * 3 * 56 * 18, "pings: little to draw");
        memcpy(little, texel[UI_TEX_TOP], sizeof little);
        view.player[3].present = !view.player[3].present, run(1);
        view.player[3].present = !view.player[3].present, ui_count = 0, run(1);
        expect(ui_count > 50000, "pings: this was the whole page");
        expect(!memcmp(little, texel[UI_TEX_TOP], sizeof little), "pings: as on a page drawn whole");
    }
    const uint8_t next[4] = {1, 4, 9, 12}, own[4] = {255, 255, 255, 255};
    ui_count = 0, ui_kirbys(next, 0xF), run(1);
    expect(ui_count == 4 * 12 * 32 * 32, "four Kirbys in new colours, nothing else");
    ui_kirbys(own, 0), view = before, run(40);
}

// ui_test ROM DIR spray: each picture of it, as the lobby and as the small Kirbys alone on violet.
static void spray_pictures(const char *dir) {
    char name[16];
    ui_kirbys((uint8_t[4]){255, 255, 255, 255}, 0), run(40);
    ui_kirbys((uint8_t[4]){4, 5, 9, 12}, 0xF);
    for (int t = 0; t < 32; t++) {
        run(1);
        snprintf(name, sizeof name, "lobby_%02d", t), save(dir, name);
        UiList l = ui_list(false);
        for (size_t i = 0; i < sizeof page / 3; i++) memcpy(((uint8_t *)page) + 3 * i, "\xFF\0\xFF", 3);
        for (int i = 1; i < l.count; i++) show_quad(&l.quads[i], 0, 0, 400);
        snprintf(name, sizeof name, "kirbys_%02d", t), save_page(dir, name);
    }
}

// A page during the game takes many pictures: each does little, nothing half done is seen, and touches wait.
static UiView *leave(UiView *v, const NifLobby *lobby, uint8_t cpu_mask) {
    ui_leave(v, &(UiOver){.lobby = lobby, .cpu_mask = cpu_mask, .ask = true});
    return v;
}

static void check_page_parts(const NifLobby *lobby, const char *hints) {
    enum { SIZE = 512 * 256, MOST = 3800 }; // texels in one part
    static uint16_t shown[SIZE], whole[SIZE];
    const MapInput up = {0}, stay = {.down = true, .x = 240, .y = 210};
    static UiView menu, pages[5];
    ui_page(&menu, "Menu", "Text", "Back", NULL);
    leave(&pages[0], lobby, 4);
    leave(&pages[1], NULL, 0);
    ui_players(&pages[2], lobby, 4, 31, "Saving...", hints, "Mr. Yellow_9 已掉线。");
    ui_players(&pages[3], NULL, 0, -1, NULL, hints, NULL);
    ui_players(&pages[4], lobby, 0, 31, NULL, NULL, "WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW WWWWWWWWWW");
    unsigned most = 0, all = 0, parts = 0;
    for (int to = 0; to < 5; to++) {
        picture(&menu, &up);
        update(&pages[to], &up);
        memcpy(whole, texel[UI_TEX_BOTTOM], sizeof whole);
        for (int from = -1; from < 5; from++) {
            if (from == to) continue;
            const UiView *old = from < 0 ? &menu : &pages[from];
            const bool other = from < 0 || old->icon != pages[to].icon || (from == 1 || from == 3) != (to == 1 || to == 3);
            update(old, &up);
            memcpy(shown, texel[UI_TEX_BOTTOM], sizeof shown);
            unsigned sum = 0, n = 0;
            for (bool more = true; more; n++) {
                ui_count = 0;
                expect(picture(&pages[to], &stay) == UI_NOTHING, "a finger from before does not count");
                more = ui_page_step();
                expect(ui_page_ready() == (!other || !more), "ready when complete");
                expect(!more || !memcmp(shown, texel[UI_TEX_BOTTOM], sizeof shown), "nothing half done is seen");
                if (ui_count > most) most = ui_count;
                sum += ui_count;
            }
            if (sum > all) all = sum, parts = n;
            if (other) expect(picture(&pages[to], &stay) == UI_NOTHING && picture(&pages[to], &up) == UI_NOTHING, "nor when it is lifted");
            else picture(&pages[to], &up);
            while (ui_page_step()) {}
            expect(!memcmp(whole, texel[UI_TEX_BOTTOM], sizeof whole), "the page is complete");
            uint16_t a[UI_TEX_COUNT], b[UI_TEX_COUNT];
            ui_dirty(a, b);
            expect(a[UI_TEX_BOTTOM] < b[UI_TEX_BOTTOM], "the new texels are reported");
            view = pages[to];
            if (tap(240, 210, 240, 210) != UI_BUTTON + 1) expect(false, "a tap on the new page");
            while (ui_page_step()) {}
            ui_count = 0;
            // The same again after another view: at once, and the finger still waits.
            ui_page_opened();
            expect(picture(&pages[to], &stay) == UI_NOTHING && !ui_page_step() && ui_page_ready() && !ui_count, "the same page is there at once");
            expect(picture(&pages[to], &up) == UI_NOTHING, "a finger from before does not count");
            while (ui_page_step()) {}
            // Closed by a tap: the lit button is not seen when the page comes back.
            picture(&pages[to], &stay);
            while (ui_page_step()) {}
            expect(picture(&pages[to], &up) == UI_BUTTON + 1 && ui_page_ready(), "a tap");
            ui_page_step();
            ui_page_opened();
            picture(&pages[to], &up);
            expect(!ui_page_ready(), "waits for the button that was lit");
            while (ui_page_step()) {}
            expect(ui_page_ready() && !memcmp(whole, texel[UI_TEX_BOTTOM], sizeof whole), "no lit button left");
        }
    }
    printf("page in parts: at most %u texels in one, %u in %u\n", most, all, parts);
    expect(most <= MOST, "a part is too long");
    // Changes while it is drawn.
    for (int i = 0; i < 400; i++) {
        const UiView *v = &pages[i * 7 % 11 % 5];
        const MapInput in = {.down = i % 5 > 2, .x = (int16_t)(i * 37 % 320), .y = (int16_t)(190 + i * 11 % 40)};
        picture(v, &in);
        for (int k = i * 13 % 70; k && ui_page_step(); k--) {}
        if (i % 20) continue;
        update(v, &up);
        update(v, &up);
        memcpy(shown, texel[UI_TEX_BOTTOM], sizeof shown);
        picture(&menu, &up);
        update(v, &up);
        expect(!memcmp(shown, texel[UI_TEX_BOTTOM], sizeof shown), "changes in between");
    }
}

// The star on the chosen row is the cursor of the original's own menu. test/menu_star.js read this from the
// running original: a digit for the picture of each frame, a line where the cursor moved, and a check sum of
// the 32x32 points of each picture.
static void check_cursor(void) {
    static const char shown[] =
        "012213314411001221331441100122133144110012213314411001221331441100122133144110012213314411001221331441100122133144110"
        "0122133144110|12213314411001221331441100122133144110012|13314411001221331441100122133144110012213314|1100122133144110"
        "0122133144110012213314411|01221331441100122133144110012213314411001221|3144110012213314411001221331441100122133144110"
        "0|22133144110012213314411001221331441100122133|4411001221331441100122133144110012213314411001|21331441100122133144110"
        "01221331441100122133";
    static const uint32_t sum[5] = {0x0D5B04BD, 0x56EE0305, 0x85916101, 0xB0F18E3D, 0x0A36D981};
    uint32_t seen[5] = {0};
    memset(&view, 0, sizeof view);
    run(1);
    view.kind = UI_ROWS, view.rows = 3, view.progress = view.number = -1;
    for (int i = 0; i < 3; i++) strcpy(view.row[i].label, "FILE");
    run(1); // the original's first picture is there for two frames, and the reading begins with the second
    for (const char *c = shown; *c; c++) {
        if (*c == '|') view.cursor = (view.cursor + 1) % 3, c++;
        run(1);
        const UiList l = ui_list(true);
        const UiQuad *q = &l.quads[1];
        expect(l.count == 2 && q->w == 32 && q->h == 32 && !q->flip && q->x == LEFT && q->y == cursor_y(), "the cursor's place");
        uint32_t h = 2166136261;
        for (int i = 0; i < 1024; i++) {
            uint16_t t = read(q->tex, q->u + i % 32, q->v + i / 32), v = 0;
            if (t & 1) v = (uint16_t)(0x8000 | (t >> 1 & 31) << 10 | (t >> 6 & 31) << 5 | t >> 11);
            h = ((h ^ (v & 255)) * 16777619 ^ v >> 8) * 16777619;
        }
        int n = *c - '0';
        if (!seen[n]) seen[n] = h;
        expect(h == (ui_art_ready() ? sum[n] : seen[n]), "the cursor's picture");
    }
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < i; j++) expect(seen[i] != seen[j], "five pictures");
}

// The numbers of the players are cut out of bars of the game: nothing of a letter or its edge is left behind, and in
// the piece itself every dot of a letter has its edge on all sides.
static void check_numbers(void) {
    enum { WIDE = 208, HIGH = 24, LEFT_CUT = 22, TOP_CUT = 3, INK = 1, EDGE = 7, FIELD = 57 };
    static uint8_t px[WIDE * HIGH];
    Pic bar = {WIDE, HIGH, px};
    for (int i = 0; i < 4; i++) {
        const Pic *n = &art.number[i];
        art_sprite(&bar, ANIM_PLAYER_BARS, 7u + (unsigned)i, 0, 0, 0);
        for (int y = 0; y < HIGH; y++)
            for (int x = LEFT_CUT; x < FIELD; x++) {
                const int u = x - LEFT_CUT, v = y - TOP_CUT, c = px[y * WIDE + x];
                const bool in = u < n->w && v >= 0 && v < n->h;
                if (c == INK || c == EDGE) expect(in && n->px[v * n->w + u] == c, "a number is cut off");
            }
        for (int y = 0; y < n->h; y++)
            for (int x = 0; x < n->w; x++) {
                if (n->px[y * n->w + x] != INK) continue;
                expect(x && y && x + 1 < n->w && y + 1 < n->h, "a number without room for its edge");
                for (int d = -1; d < 2; d += 2) {
                    const int side = n->px[y * n->w + x + d], up = n->px[(y + d) * n->w + x];
                    expect((side == INK || side == EDGE) && (up == INK || up == EDGE), "a number without its edge");
                }
            }
    }
}

static void made_up(SaveList *l, int count) {
    static const char *const name[] = {"Ann and me", "Boss practice", "Hosted game", "Save 4", "gjpqy (2)", "File 1", "100% run"};
    memset(l, 0, sizeof *l);
    l->count = count, l->next_id = l->next_order = count + 1;
    for (int i = 0; i < count; i++) {
        SaveEntry *e = &l->entry[i];
        *e = (SaveEntry){.id = count - i, .order = (uint32_t)(count - i), .when = 1798329600 - i * 5 * 86400, .damaged = i == 2,
                         .percent = (uint8_t)(97 * i % 101), .chests = (uint8_t)(28 + i), .shards = (uint8_t)(i % 9)};
        snprintf(e->name, sizeof e->name, "%s", name[i % 7]);
        if (!(i % 2)) strcpy(e->who, "Ann, Ben and Cleo");
    }
}

// What lies over the map: the question and the notice. Both also with the longest names and texts.
static void check_over(const char *dir) {
    static const char *const say[] = {"Can't save. Is the SD card full, locked or missing?", "No HOME Menu in multiplayer.", "No saving without WWWWWWWWWWWW.", "Out of sync, saving is off.\nLeave and start again."};
    NifLobby l = {.player = {{true, "Ann", 17, 0, NIF_OWN_COLOUR, 0}, {true, "WWWWWWWWWWWW", 124, NIF_LEFT, NIF_OWN_COLOUR, 0}, {true, "gjpqy-Lime", 31, NIF_LOST, NIF_OWN_COLOUR, 0}, {true, "WWWWWWWWWWWW", 88, NIF_LOST, NIF_OWN_COLOUR, 0}}};
    char name[40];
    for (int kind = 0; kind < 15; kind++)
        for (int ask = 0; ask < 2; ask++) {
            UiOver o = {.lobby = kind == 3 ? NULL : &l, .ask = ask, .cursor = ask && kind == 3 ? 1 : -1, .hosting = kind == 5, .saving = kind == 6};
            if (kind >= 1 && kind <= 3) o.notice = say[kind - 1], o.trouble = kind != 2;
            if (kind >= 4 && kind < 11) o.notice = "x", o.dropped = (uint8_t)((kind - 3) << 1), o.cpu_mask = o.dropped;
            if (kind == 11) o.waiting = -1;
            if (kind == 12) o.waiting = 4;
            if (kind == 14) o.notice = say[3], o.trouble = true; // and then leaving does not stop the saving: there is none
            if (kind == 13) o.waiting = 2, o.notice = "x", o.dropped = 4; // that comes first: the waiting is on the top screen, too
            snprintf(name, sizeof name, "30_over_%02d%s", kind, ask ? "_asked" : "");
            ui_over(&view, &o);
            run(3);
            check_texts(name);
            UiList q = ui_list(true);
            const Seen box = q.count ? quad_seen(&q.quads[0]) : (Seen){0}, note = q.count > ask ? quad_seen(&q.quads[ask + (o.cursor >= 0 && ask)]) : (Seen){0};
            const int lines = kind >= 4 && kind < 11 ? __builtin_popcount(o.dropped) : kind == 12 || kind == 13;
            const bool room = !ask || lines < 3; // three names do not fit under the question; they come back after it
            expect(q.count == ask + (ask && o.cursor >= 0) + (kind && room ? 1 : 0) + (ui_art_ready() && room ? lines : 0), name);
            if (ask) expect(near(box.x0 + box.x1, 319) && near(box.y0 + box.y1, 239), name); // in the middle of the screen
            if (kind && room) {
                expect(near(note.x0 + note.x1, 319) && note.x0 >= 8 && note.y1 < (ask ? 236 : 200) && note.y0 > (ask ? box.y1 : 24), name);
                for (int i = q.count - lines; ui_art_ready() && i < q.count; i++) {
                    Seen k = quad_seen(&q.quads[i]);
                    expect(k.x0 > note.x0 + 6 && k.y0 > note.y0 + 2 && k.y1 < note.y1 - 2, "a Kirby inside the notice");
                }
            }
            expect(tap(95, 145, 95, 145) == (ask ? UI_BUTTON : UI_NOTHING) && tap(215, 145, 215, 145) == (ask ? UI_BUTTON + 1 : UI_NOTHING), name);
            expect(tap(20, 20, 20, 20) == (ask ? UI_BESIDE : UI_NOTHING) && tap(95, 145, 160, 20) == UI_NOTHING && tap(95, 145, 215, 145) == UI_NOTHING, name);
            run(2), save(dir, name);
        }
    // The touch that opened the question does not answer it.
    UiOver o = {.lobby = &l, .cursor = -1};
    const MapInput down = {.down = true, .x = 215, .y = 145}, up = {0};
    ui_over(&view, &o), run(3), update(&view, &down);
    o.ask = true, ui_over(&view, &o);
    expect(update(&view, &down) == UI_NOTHING && update(&view, &down) == UI_NOTHING && update(&view, &up) == UI_NOTHING, "still held");
    ui_over(&view, &(UiOver){0}), run(3);
    expect(!ui_list(true).count, "nothing to say, nothing over the map");
}

// Simulate idle animation above every row. OAM changes must not cause a
// fallback to English, nor may the translated graphics enter game state.
static void check_select_tiles(const uint8_t *rom) {
    static uint8_t v[0x18000], original[sizeof v], expected[sizeof v];
    uint8_t *obj = v + 0x10000;
    for (int menu = 0; menu < 3; menu++) {
        int rows = menu == 1 ? 3 : 4;
        memcpy(obj, rom + (menu ? 0x767C6C : 0x76754C), 57*32);
        memcpy(obj + 154*32, rom + (menu ? 0x78A2CC : 0x7840CC), 4*66*32);
        memcpy(obj + 418*32, rom + 0x7861CC, 84*32);
        memcpy(original, v, sizeof v);
        uint16_t oam[512] = {0};
        oam[0] = 0x4000; oam[1] = 0x8000;
        for (int i = 0; i < rows; i++) {
            oam[4+i*4] = 0x4000 + (rows == 3 ? 43 : 27) + i*21;
            oam[5+i*4] = 0x8020;
            oam[6+i*4] = 0x3000 + 154 + i*66;
        }
        for (int bank = 4; bank <= 6; bank++) {
            oam[20] = bank == 4 ? 0x200 : 0x400D;
            oam[21] = 0xC07C; oam[22] = bank*4096 + 418;
            const uint8_t *out = game_select_cn_tiles(v, oam);
            expect(out != v && memcmp(out+0x10000, obj, 57*32), "translated menu heading");
            for (int i = 0; i < rows; i++) {
                int at = 0x10000 + (154+i*66)*32;
                expect(memcmp(out+at, v+at, 66*32) != 0, "translated option");
            }
            int pop = 0x10000 + 418*32;
            expect((memcmp(out+pop, v+pop, 84*32) != 0) == (bank != 4), "active player popup");
            expect(!memcmp(out+pop, v+pop, 32), "popup top left border stays intact");
            memcpy(expected, out, sizeof v);
            for (int x = 0; x < 240; x++) {
                oam[24] = x%128; oam[25] = 0x8000+x; oam[26] = 512;
                expect(!memcmp(expected, game_select_cn_tiles(v, oam), sizeof v), "foreground cannot change menu text");
            }
            expect(!memcmp(original, v, sizeof v), "live VRAM unchanged");
        }
        obj[0] ^= 1;
        expect(game_select_cn_tiles(v, oam) == v, "unrelated screen is untouched");
    }

    // The two rows are not contiguous in character memory. The same slots
    // are reused for enemy names and HP, sometimes one row at a time.
    const uint16_t top[] = {0x184,0xF1BD,0xF1BE,0xF1BF,0xF1C0,0xF1C1,0xF1C2,0xF1C3,0xF1C4,0x184};
    const uint16_t bottom[] = {0xF184,0xF184,0xF1A5,0xF1A6,0xF1A7,0xF1A8,0xF1A9,0xF1AA,0xF1AB,0xF1AC};
    uint16_t oam[512] = {0};
    memset(v, 0, sizeof v);
    memcpy(v + 0xE4A8, top, sizeof top);
    memcpy(v + 0xE4E8, bottom, sizeof bottom);
    for (int i = 0; i <= 9; i++) {
        const uint8_t *area = rom + 0x2F8BA0 + (i % 9)*512;
        memcpy(v + 0x77A0, area, 256);
        memcpy(v + 0x74A0, area + 256, 256);
        memcpy(original, v, sizeof v);
        const uint8_t *out = game_select_cn_tiles(v, oam);
        expect(out != v && memcmp(out + 0x77A0, area, 256) && memcmp(out + 0x74A0, area + 256, 256), "both rows of area name");
        expect(!memcmp(original, v, sizeof v), "live HUD unchanged");
        if (!i) memcpy(expected, out, sizeof v);
        if (i == 9) expect(!memcmp(expected, out, sizeof v), "area restored after room changes");
        v[0x74A0] ^= 1;
        expect(game_select_cn_tiles(v, oam) == v, "leave partial enemy HP update alone");
    }
}

int main(int n, char **arg) {
    static uint8_t rom[16 << 20];
    if (n < 3) return 1;
    MapMemory mem = {.rom = rom};
    FILE *f = fopen(arg[1], "rb");
    if (f) mem.rom_size = fread(rom, 1, sizeof rom, f), fclose(f);
    for (int i = 0; i < UI_TEX_COUNT; i++) texel[i] = calloc(2, (size_t)(ui_tex_w[i] * ui_tex_h[i]));
    spare = malloc(UI_SPARE_BYTES);
    ui_init(texel, spare);
    update(&(UiView){.kind = UI_BLACK}, &(MapInput){0});
    bool dark = true; // before there is any look
    for (int i = 0; i < 2; i++)
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < (i ? 320 : 400); x++) dark &= read(i ? UI_TEX_BOTTOM : UI_TEX_TOP, x, y) == 1;
    expect(dark, "black before the look");
    if (!ui_art(f ? &mem : NULL)) return 1;
    if (mem.rom_size == sizeof rom) check_select_tiles(rom);
    if (n == 15) return tags(arg);
    const bool only_spray = n == 4 && !strcmp(arg[3], "spray");
    printf("art from the ROM: %d\n", ui_art_ready());
    if (ui_art_ready() && !only_spray) check_scenes(), check_numbers();
    if (!only_spray) check_keys(), check_name_colours(arg[2]), check_over(arg[2]);

    Config cfg;
    config_defaults(&cfg);
    strcpy(cfg.tag, "Ann"), strcpy(cfg.server, "203.0.113.5:27885"), cfg.mac_link = true;
    NifLobby lobby = {.player = {{true, "Ann", 17, 0, NIF_OWN_COLOUR, 0}, {true, "Mr. Yellow_9", 124, 0, NIF_OWN_COLOUR, 0}, {false, "", -1, 0, NIF_OWN_COLOUR, 0}, {false, "", -1, 0, NIF_OWN_COLOUR, 0}}, .leader_slot = 0};
    UiState s = {&cfg, &lobby, NIF_LOBBY, -1, false, "Connected to your computer.", "Version 0.12.0, build 1A2B3C4D", NULL, NULL};
    Menu m;
    menu_init(&m);
    if (only_spray) {
        m.screen = SCR_LOBBY, m.room = true, m.host = true;
        for (int i = 0; i < 4; i++) lobby.player[i] = (NifPlayer){.present = true, .ping_ms = 20 + 9 * i, .colour = (uint8_t[]){4, 5, 9, 12}[i]};
        for (int i = 0; i < 4; i++) strcpy(lobby.player[i].tag, (const char *[]){"Ann", "Mr. Yellow_9", "Cleo", "WWWWWWWWWWWW"}[i]);
        ui_from_menu(&view, &m, &s);
        spray_pictures(arg[2]);
        return 0;
    }
    run(300);
#define SHOT(name) ui_from_menu(&view, &m, &s), run(20), save(arg[2], name), check_touch(name), check_looks(name)
    SHOT("01_main");
    expect(!view.help[0], "nothing to say: stars");
    s.update = "Update available: 999.999.999"; SHOT("01b_main_update"); // the longest one
    expect(!strcmp(view.help, s.update), "a newer version is told in the foot line");
    m.screen = SCR_SETTINGS; ui_from_menu(&view, &m, &s); expect(!strstr(view.help, "Update"), "and only on the main menu");
    m.screen = SCR_MAIN; s.update = NULL;
    m.screen = SCR_MULTI; SHOT("02_multiplayer");
    ui_page(&view, "提示", "Can't reach the host. Move closer. (D8A01234)", "确定", NULL);
    expect(!strcmp(view.text, "无法连接房主，请靠近对方。 (D8A01234)"), "keep wireless error code");
    ui_page(&view, "提示", "The server refused the connection: The game is full.", "确定", NULL);
    expect(!strcmp(view.text, "服务器拒绝了连接: 房间已满。"), "refusal with translated reason");
    ui_page(&view, "提示", "The other console refused the connection: custom 100%", "确定", NULL);
    expect(!strcmp(view.text, "对方主机拒绝了连接: custom 100%"), "keep unknown server detail");
    s.alert = "WWWWWWWWWWWW is the host now.";
    ui_from_menu(&view, &m, &s);
    expect(!strcmp(view.alert, "WWWWWWWWWWWW 现在是房主。"), "preserve longest leader tag");
    s.alert = NULL;
    m.screen = SCR_ONLINE; SHOT("02a_internet");
    cfg.server[0] = 0; SHOT("02b_no_address"); m.cursor = 1; SHOT("02c_no_address_back"); m.cursor = 0;
    expect(view.rows == 2 && menu_rows(&m, &cfg) == 2 && !strcmp(view.row[0].label, "输入地址") && !strcmp(view.row[1].label, "返回"), "nothing to edit without an address");
    strcpy(cfg.server, "203.0.113.5:27885");
    static const NifNear near[] = {{5, "Ann", 1, NIF_NEAR_FITS}, {6, "WWWWWWWWWWWW", 2, NIF_NEAR_BUILD}, {7, "Cleo", 1, NIF_NEAR_ROM},
                                   {8, "gjpqy-Lime", 4, NIF_NEAR_FULL}, {9, "Mr. Yellow_9", 3, NIF_NEAR_STARTED}};
    m.screen = SCR_LOCAL; SHOT("22_local"); m.cursor = 1; SHOT("22b_local_join"); m.cursor = 2; SHOT("22c_local_back");
    m.screen = SCR_NEAR, m.nears = -1, m.cursor = 0; SHOT("23_near_first");
    menu_near(&m, near, 0); SHOT("23b_near_none");
    menu_near(&m, near, 2); SHOT("23c_near_two");
    menu_near(&m, near, 5); SHOT("23d_near_all");
    expect(view.rows == 6 && !view.row[0].dim && view.row[1].dim && view.row[4].dim && !view.row[5].dim, "games that nobody can join are grey");
    for (m.near_chosen = true, m.cursor = 1; m.cursor < 5; m.cursor++) { char name[24]; snprintf(name, sizeof name, "24_near_grey_%d", m.cursor); SHOT(name); }
    m.way = NIF_LOCAL_HOST, m.cursor = 0, m.screen = SCR_CONNECTING; SHOT("25_opening");
    m.way = NIF_LOCAL_JOIN, strcpy(m.near_tag, "WWWWWWWWWWWW"); SHOT("25b_joining");
    m.screen = SCR_LOBBY, m.host = false; SHOT("26_local_guest");
    m.way = NIF_INTERNET;
    m.screen = SCR_CONNECTING; SHOT("03_connecting");
    static SaveList list, single, longest;
    made_up(&list, 30), made_up(&single, 1), made_up(&longest, 7);
    for (int i = 0; i < 7; i++) {
        SaveEntry *e = &longest.entry[i];
        strcpy(e->name, "WWWWWWWWWWWWWWWW"), strcpy(e->who, "WWWWWWWWWWWW, WWWWWWWWWWWW, WWWWWWWWWWWW and WWWWWWWWWWWW");
        e->percent = 100, e->chests = 84, e->shards = 8, e->when = 1798329600;
    }
    m.screen = SCR_LOBBY; lobby.can_start = true; m.host = true;
    m.list = &list; SHOT("04_lobby_host");
    expect(!strcmp(view.help, "请选择存档") && !view.button[0].dim, "nothing is chosen by itself");
    m.save_id = list.entry[0].id, m.save = list.entry[0]; SHOT("04b_lobby_chosen");
    m.save_id = SAVE_NEW; SHOT("04c_lobby_new");
    m.save_id = 1, m.save = longest.entry[0]; SHOT("04d_lobby_longest");
    m.ask_leave = true, m.ask_cursor = 1; ui_from_menu(&view, &m, &s), run(20), save(arg[2], "04e_lobby_ask"), check_texts("04e"), m.ask_leave = false;
    m.save_id = 0;
    m.host = false;
    lobby = (NifLobby){.player = {{true, "Ann", 17, 0, NIF_OWN_COLOUR, 0}, {true, "Mr. Yellow_9", 124, 0, NIF_OWN_COLOUR, 0}, {true, "gjpqy-Lime", 31, 0, NIF_OWN_COLOUR, 0}, {true, "WWWWWWWWWWWW", 1188, 0, NIF_OWN_COLOUR, 0}}, .local_slot = 1};
    SHOT("05_lobby_guest");
    // A wide button above the two, with rows and without, and grey.
    for (int i = 0; i < 4; i++) {
        static const char *const shot[] = {"47_collection_guest", "47b_collection_grey", "47c_collection_host", "47d_collection_host_grey"};
        m.host = i > 1, m.room = i % 2 == 0, ui_from_menu(&view, &m, &s);
        expect(view.button[2].dim == (i % 2 != 0) && ui_keys(&view, UI_BUTTON + 2, &m) == MK_SELECT, "the collection room");
        run(20), save(arg[2], shot[i]), check_touch(shot[i]), check_looks(shot[i]);
    }
    m.host = false;
    if (ui_art_ready()) ui_from_menu(&view, &m, &s), run(1), check_spray(), check_pings(), check_moving();
#ifndef ONLY_MENU
    check_pause();
#endif
    s.net = NIF_STARTING, lobby.start_percent = 64; SHOT("06_sharing");
    s.net = NIF_LOBBY;
    static const SaveList none = {.next_id = 1, .next_order = 1};
    static const SaveList unreadable = {.unreadable = true};
    m.saves_for = SAVES_PLAY, m.first = m.cursor = 0;
    m.screen = SCR_SAVES, m.list = NULL; SHOT("40_saves_looking");
    m.list = NULL, menu_saves(&m, &none); SHOT("40b_saves_none");
    m.list = NULL, menu_saves(&m, &unreadable); SHOT("40c_saves_unreadable");
    expect(view.row[0].dim, "no new save on a card that cannot be read");
    m.list = NULL, menu_saves(&m, &single); SHOT("41_saves_one");
    expect(view.rows == 2 && view.cursor == 1 && view.total == 2, "one save");
    m.list = NULL, menu_saves(&m, &list); SHOT("41b_saves_30");
    expect(view.rows == 6 && view.total == 31 && !view.first && view.cursor == 1, "the list from its start, on the save played last");
    list.incomplete = true; SHOT("41c_saves_incomplete"); list.incomplete = false;
    m.cursor = 3; SHOT("41d_saves_damaged");
    m.first = 12, m.cursor = 15; SHOT("41e_saves_middle");
    m.first = 25, m.cursor = 30; SHOT("41f_saves_end");
    m.first = 0, m.cursor = 1, m.list = NULL, menu_saves(&m, &longest); SHOT("42_saves_longest");
    m.cursor = 0; SHOT("42b_saves_new");
    m.cursor = 1, m.save_edit = longest.entry[0].id, m.list_row = 1, m.screen = SCR_SAVE_EDIT, m.cursor = 0; SHOT("43_edit_longest");
    m.ask_delete = true, m.ask_cursor = 1, ui_from_menu(&view, &m, &s), run(20), save(arg[2], "43b_delete_longest"), check_texts("43b");
    m.ask_delete = false, m.list = &list, m.save_edit = list.entry[0].id; SHOT("44_edit");
    m.ask_delete = true, m.ask_cursor = 1, ui_from_menu(&view, &m, &s), run(20), save(arg[2], "44b_delete"), check_texts("44b");
    m.ask_delete = false, m.save_edit = list.entry[2].id, m.cursor = 2; SHOT("45_edit_damaged");
    // A finger moves a long list, and means no row then. A tap chooses, a second one is A.
    m.screen = SCR_SAVES, m.first = 0, m.cursor = 1, ui_from_menu(&view, &m, &s), run(2);
    ui_dragged();
    expect(tap(150, 180, 150, 180 - 2 * PITCH) == UI_NOTHING && ui_dragged() == 2 && ui_dragged() == 0, "dragged up");
    menu_scroll(&m, 2), ui_from_menu(&view, &m, &s), run(2);
    expect(m.first == 2 && m.cursor == 2 && view.first == 2 && view.cursor == 0, "the star stays on the page");
    expect(tap(150, 40, 150, 40 + PITCH) == UI_NOTHING && ui_dragged() == -1, "dragged down");
    expect(ui_keys(&view, tap(150, row_y(3) + 12, 150, row_y(3) + 14), &m) == MK_TAP && m.cursor == 5, "the first tap");
    ui_from_menu(&view, &m, &s), run(2);
    expect(ui_keys(&view, tap(150, row_y(3) + 12, 150, row_y(3) + 12), &m) == MK_A && m.cursor == 5, "the second tap");
    expect(ui_keys(&view, tap(80, 210, 80, 210), &m) == MK_X && ui_keys(&view, tap(240, 210, 240, 210), &m) == MK_B, "the buttons of the list");
    for (int i = 0; i < 2; i++) { // a finger on a button
        update(&view, &(MapInput){.down = true, .x = (int16_t)(i ? 240 : 80), .y = 210}), save(arg[2], i ? "46b_held_right" : "46_held_left");
        update(&view, &(MapInput){.down = true, .x = 160, .y = 4}), run(2); // and off it again
    }
    m.list = NULL, m.save_id = 0;
    m.screen = SCR_SETTINGS; m.cursor = 1; SHOT("07_settings");
    m.cursor = 5; SHOT("07b_settings_credits");
    m.screen = SCR_BUTTONS, m.first = m.cursor = 0; SHOT("07d_buttons");
    expect(view.rows == 6 && view.total == GAME_BUTTONS && view.button[0].dim, "the list of buttons");
    ui_dragged();
    expect(tap(150, 180, 150, 180 - 2 * PITCH) == UI_NOTHING && ui_dragged() == 2, "the list of buttons, dragged");
    menu_scroll(&m, 4), ui_from_menu(&view, &m, &s), run(2);
    expect(m.first == 4 && ui_keys(&view, tap(150, row_y(3) + 12, 150, row_y(3) + 12), &m) == MK_A && m.cursor == 7, "a tap means the row that is shown there");
    buttons_choose(cfg.button, 0, 2), buttons_choose(cfg.button, 9, 1u << 14), m.cursor = 9; SHOT("07e_buttons_end");
    expect(!view.button[0].dim, "something to reset");
    m.choosing = true; SHOT("07f_buttons_choosing");
    expect(ui_keys(&view, tap(160, 210, 160, 210), &m) == MK_TAP && ui_keys(&view, UI_ROW + 1, &m) == MK_TAP && ui_keys(&view, UI_NOTHING, &m) == 0 && m.cursor == 9, "a tap cancels");
    m.choosing = false;
    for (int from = 0; from < 2; from++) { // every button there is, 14 of them in lists of ten
        static const uint8_t all[2][GAME_BUTTONS] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {10, 11, 14, 15, 0, 1, 2, 3, 4, 5}};
        memcpy(cfg.button, all[from], sizeof cfg.button);
        for (m.first = 0; m.first <= 4; m.first += 4) m.cursor = m.first, ui_from_menu(&view, &m, &s), run(20), save(arg[2], from ? m.first ? "07h_buttons_new_end" : "07g_buttons_new" : "07i_buttons_old"), check_looks("the signs");
    }
    m.first = 4, m.cursor = 9, m.choosing = true;
    s.number = 1, ui_from_menu(&view, &m, &s);
    expect(ui_keys(&view, UI_BUTTON, &m) == MK_A, "the question of the link is answered all the same");
    s.number = -1, m.choosing = false, m.first = 0, buttons_defaults(cfg.button);
    m.screen = SCR_CREDITS; m.cursor = 0; SHOT("07c_credits");
    m.screen = SCR_LINK; m.cursor = 0; SHOT("08_link");
    expect(!strcmp(view.text, "已连接到电脑。"), "connected");
    s.link = "Off"; SHOT("08b_link_off"); expect(!view.text[0], "off: the row says it");
    s.link = "Looking for a computer..."; SHOT("08c_link_looking"); expect(!strcmp(view.text, "正在搜索电脑..."), "looking");
    s.link = "Pairing failed. Trying again..."; SHOT("08d_link_failed"); expect(!strcmp(view.text, "配对失败，正在重试..."), "trouble is told");
    s.link = "Connected to your computer.";
    s.number = 482913, s.number_early = true; SHOT("09b_number_early"); s.number_early = false; SHOT("09_number");
    s.number = -1; m.screen = SCR_FORGET; SHOT("10_forget");
    menu_message(&m, SCR_ONLINE, "The server has a different version."); SHOT("11_notice");
    menu_init(&m); m.cursor = 2; s.alert = "Can't save the settings.\nIs the SD card full or locked?"; SHOT("12_alert"); s.alert = "No sound. Press L + D-Pad down + SELECT, then Miscellaneous options, Dump DSP firmware."; SHOT("12b_alert_long"); s.alert = NULL;
    ui_page(&view, "Speed test", "Step 3 of 6: playing back 12 frames", NULL, "Cancel"); view.icon = UI_ICON_SETTINGS; view.progress = 47; run(20); save(arg[2], "13_speedtest"); check_looks("13_speedtest");
    ui_page(&view, "Speed test", "Classic view: PASS, 8 frames (target 12)\nWide view: FAIL, 8 frames do not fit\nHeavy rooms, 12: classic 3/3, wide 3/3\nPage at address 0: yes\nFile: /3ds/katam/speedtest.txt", "Back", NULL); view.icon = UI_ICON_SETTINGS; run(20); save(arg[2], "14_speedresult"); check_looks("14_speedresult");
    ui_page(&view, "Speed test as an Old 3DS", "Classic view: not even 2 frames back fit\nWide view: not even 2 frames back fit\nHeavy rooms, 4: classic 0/3, wide 0/3\nPage at address 0: yes\nA real Old 3DS can only be slower.\nFile: /3ds/katam/speedtest-old3ds.txt", "Back", NULL); view.icon = UI_ICON_SETTINGS; run(20); save(arg[2], "14b_speedresult_old"); check_looks("14b_speedresult_old");
    ui_page(&view, "ROM problem", "No ROM found. Copy your own USA dump to the SD card.\n\n/3ds/katam/katam.gba", "Try again", "Quit"); run(20); save(arg[2], "15_rom_missing"); check_looks("15_rom_missing");
    lobby.player[3].present = false;
    leave(&view, &lobby, 0);
    expect(view.player[3].cpu && !view.player[0].cpu, "an empty slot is a CPU in play");
    ui_players(&view, &lobby, 0, 31, NULL, NULL, NULL);
    expect(view.player[3].cpu && !view.player[0].cpu, "an empty slot is a CPU in play");
    m.screen = SCR_LOBBY;
    ui_from_menu(&view, &m, &s);
    expect(!view.player[3].cpu, "an empty slot waits in the lobby");
    lobby.player[3].present = true;
    leave(&view, &lobby, 0); run(20); save(arg[2], "16_leave"); check_looks("16_leave"); check_touch("leave");
    // Dropped out: still named, but no longer lit, and the CPU stands where the time was.
    ui_players(&view, &lobby, 4, 31, NULL, NULL, "Mr. Yellow_9 已掉线。");
    expect(view.player[2].cpu && !view.player[2].present && !strcmp(view.player[2].tag, lobby.player[2].tag), "a dropped player keeps the name");
    expect(view.player[0].present && !view.player[0].cpu, "the others are as before");
    run(20); save(arg[2], "17b_dropped"); check_looks("17b_dropped"); check_touch("play");
    static const int far[] = {0, 88, 999, 1000, 1205, 9999, 20000};
    for (size_t i = 0; i < sizeof far / sizeof far[0]; i++) lobby.player[1].ping_ms = far[i], ui_players(&view, &lobby, 4, 31, NULL, NULL, NULL), run(1);
    leave(&view, &lobby, 4); run(20); save(arg[2], "16b_leave_dropped"); check_looks("16b_leave_dropped");
    leave(&view, NULL, 0); run(20); save(arg[2], "19_leave_single"); check_looks("19_leave_single"); check_touch("leave alone");
    lobby.player[2].present = false;
    ui_players(&view, &lobby, 6, 31, NULL, NULL, "WWWWWWWWWWWW 已掉线。\nWWWWWWWWWWWW 已掉线。"); run(20); check_texts("two dropped at once");
    ui_players(&view, &lobby, 14, 31, NULL, NULL, "WWWWWWWWWWWW, WWWWWWWWWWWW\n和 WWWWWWWWWWWW 已掉线。"); run(20); save(arg[2], "17c_all_dropped"); check_texts("three dropped at once");
    static const char hints[] = "A hint of two lines\nThis is the second one.";
    ui_players(&view, &lobby, 4, 31, NULL, hints, NULL); run(20); save(arg[2], "17_play"); check_looks("17_play"); check_touch("play");
    ui_players(&view, &lobby, 4, 31, "Saving...", hints, "Mr. Yellow_9 已掉线。"); run(20); save(arg[2], "20_play_alert"); check_looks("20_play_alert"); check_touch("play");
    // A text wider than the window breaks after a sentence; one that fits stays in one line.
    static const char *const sentence[][2] = {
        {"Can't use the Wi-Fi. Try to restart the console.", "Can't use the Wi-Fi.\nTry to restart the console."},
        {"No answer. Check the address. Is it the right one?", "No answer.\nCheck the address. Is it the right one?"}};
    for (size_t i = 0; i < sizeof sentence / sizeof *sentence; i++) {
        static uint8_t first[H][W][3];
        for (int k = 0; k < 2; k++) {
            ui_players(&view, &lobby, 0, 31, NULL, NULL, sentence[i][k]), run(20);
            memset(page, 48, sizeof page), show(true);
            if (!k) memcpy(first, page, sizeof page);
        }
        expect(!memcmp(first, page, sizeof page), sentence[i][0]);
    }
    expect(font_wrap(-1, FONT_TEXT, 0, 0, 276, 16, 9, true, "No answer. Try again.", 0) == 1, "a short text stays in one line");
    expect(font_has(FONT_TEXT, "设置") && font_width(FONT_TEXT, "设置") == 33, "Chinese menu glyphs");
    expect(font_width_n(FONT_TEXT, "设置", 5) == 16, "ignore a partial UTF-8 glyph");
    expect(font_wrap(-1, FONT_TEXT, 0, 0, 33, 21, 9, true, "单人游戏", 0) == 2, "wrap between Chinese glyphs");
    expect(font_has(FONT_COMPACT, "设置") && font_width(FONT_COMPACT, "设置") == 25, "compact Chinese glyphs");
    expect(font_width_n(FONT_COMPACT, "设置", 5) == 12, "ignore a partial compact glyph");
    expect(font_wrap(-1, FONT_COMPACT, 0, 0, 25, 16, 9, true, "单人游戏", 0) == 2, "wrap between compact glyphs");
    ui_players(&view, NULL, 0, -1, NULL, hints, NULL); run(20); save(arg[2], "21_play_single"); check_looks("21_play_single");
    menu_init(&m);
    for (const char *c = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,:'!?%&+-/()=_\""; *c; c++) {
        const char one[2] = {*c, 0};
        expect(font_has(FONT_TEXT, one) && font_has(FONT_SMALL, one), one);
    }
    check_letters();
    check_waiting();
    check_titles();
    // The longest messages of the program, each where it can appear.
    static const char *const message[] = {
        "The server has a different version.",
        "WWWWWWWWWWWW has a different version.",
        "Can't write to the SD card. Is it full?",
        "Is the SD card full or locked?",
        "This is the Europe version. Only the USA version works.\n\n/3ds/katam/katam.gba",
        "You need a recent Luma3DS with the plugin loader off (L + D-Pad down + SELECT).\n\nROM and save 0x08000000+0x1010000: svcControlMemory failed E0A01BF5"};
    static const char *const notice[] = {
        "The game didn't close properly last time.\nReport: /3ds/katam/diag",
        "No sound. Press L + D-Pad down + SELECT, then Miscellaneous options, Dump DSP firmware.",
        "The SD card is full. Some saves are missing here."};
    static const char *const in_play[] = {
        "Can't save.\nIs the SD card full, locked or missing?", "No saving without WWWWWWWWWWWW.", "No HOME Menu in multiplayer."};
    static const char *const title[] = {"Not saved", "Startup problem", "ROM problem"};
    static const char *const report[] = {"Saving...", "Saved", "Not saved", "Not available", "Report problem"};
    for (size_t i = 0; i < sizeof message / sizeof *message; i++)
        ui_page(&view, title[i % 3], message[i], "Try again", "Leave anyway"), view.button[1].key = 'X', run(1), check_texts(message[i]);
    for (size_t i = 0; i < sizeof notice / sizeof *notice; i++)
        s.alert = notice[i], ui_from_menu(&view, &m, &s), run(1), check_texts(notice[i]);
    s.alert = NULL;
    for (size_t i = 0; i < 3; i++) ui_players(&view, &lobby, 0, 31, NULL, NULL, in_play[i]), run(1), check_texts(in_play[i]);
    for (size_t i = 0; i < 5; i++) ui_players(&view, &lobby, 0, 31, report[i], NULL, NULL), run(1), check_texts(report[i]);
    // Every help line and text of the menus: all rows of all pages, with the longest name and address.
    for (int pic = 0; pic < PICTURE_SIZES; pic++) {
        Menu all;
        Config long_ = cfg;
        const UiState at = {&long_, &lobby, NIF_LOBBY, -1, false, "The computer doesn't know this console. Forget it here and pair again.", "Version 63.63.15, build 1a2b3c4d", NULL, NULL};
        static const Screen page_of[] = {SCR_MAIN, SCR_MULTI, SCR_LOCAL, SCR_ONLINE, SCR_SETTINGS, SCR_LINK, SCR_CONNECTING, SCR_FORGET, SCR_CREDITS, SCR_BUTTONS};
        strcpy(long_.tag, "WWWWWWWWWWWW"), strcpy(long_.server, pic ? "255.255.255.255:65535" : ""), long_.picture = (PictureSize)pic;
        for (size_t i = 0; i < sizeof page_of / sizeof *page_of; i++) {
            menu_init(&all), all.screen = page_of[i];
            for (int n_rows = menu_rows(&all, &long_); all.cursor < (n_rows ? n_rows : 1); all.cursor++) all.first = all.cursor >= MENU_LIST_ROWS ? all.cursor - MENU_LIST_ROWS + 1 : 0, ui_from_menu(&view, &all, &at), run(1), check_texts(view.title);
        }
    }
    // Rows of any number and length, also in the lobby. -1: none is chosen.
    static const char *const game[] = {"Ann and me", "Boss practice", "Hosted game", "Save 4", "File 1", "NEW SAVE"}, *const percent[] = {"34%", "40%", "12%", "43%", "100%", ""};
    static const char *const label[] = {"MULTIPLAYER", "SINGLE PLAYER", "NEW GAME", "FORGET COMPUTER", "SPEED TEST", "BACK"},
                             *const value[] = {"34%", "100%", "", "", "Damaged", ""};
    for (int lob = 0; lob < 2; lob++)
        for (int rows = 1; rows <= UI_ROWS_MAX; rows++)
            for (int cursor = -1; cursor < rows; cursor++) {
                char shot[24];
                memset(&view, 0, sizeof view);
                view.kind = lob ? UI_LOBBY : UI_ROWS, view.rows = rows, view.cursor = cursor, view.progress = view.number = -1;
                strcpy(view.title, lob ? "Lobby" : "Rows");
                for (int i = 0; i < rows; i++) strcpy(view.row[i].label, lob && rows > 4 ? game[i] : label[i]), strcpy(view.row[i].value, lob && rows > 4 ? percent[i] : value[i]), view.row[i].name = lob && rows > 4 && percent[i][0];
                for (int i = 0; lob && i < 4; i++) view.player[i] = (UiPlayer){.present = i < rows, .ping_ms = 20, .tag = "Ann"};
                if (lob) {
                    strcpy(view.button[0].label, "Begin"), view.button[0].key = 'S', strcpy(view.button[1].label, "Leave"), view.button[1].key = 'B';
                    strcpy(view.alert, rows == 1 ? "This save is damaged." : "Can't read the save. Check the SD card.");
                }
                run(20);
                snprintf(shot, sizeof shot, "3%d_%s_rows", rows, lob ? "lobby" : "menu");
                if (cursor == (rows == 4 ? -1 : 0)) check_text_box(), save(arg[2], shot), check_touch(shot);
                check_looks(shot);
            }
    ui_black(&view, 2); run(20); save(arg[2], "18_loading");
    printf("%u quads leave their texture\n", errors);
    // Drawn in parts it must look like drawn at once.
    static uint16_t part[512 * 256];
    for (int round = 0; round < 60; round++) {
        lobby.player[round % 4].present = round % 7 < 5;
        lobby.player[(round + 1) % 4].ping_ms = round * 37 % 300;
        if (round % 11 == 10) leave(&view, &lobby, 0);
        else ui_players(&view, &lobby, (uint8_t)(round % 16), round * 11, round % 6 ? NULL : "Saved", round % 9 < 6 ? hints : NULL, round % 8 ? NULL : "A problem.");
        MapInput in = {.down = round % 3 == 1, .x = 60, .y = 210};
        update(&view, &in);
        memcpy(part, texel[UI_TEX_BOTTOM], sizeof part);
        if (in.down) continue;
        UiView v = view, black;
        ui_black(&black, 0);
        update(&black, &in);
        update(&v, &in);
        expect(!memcmp(part, texel[UI_TEX_BOTTOM], sizeof part), "drawn in parts");
    }
    check_page_parts(&lobby, hints);
    ui_misfit[0] = 0; // one of them is too long on purpose
    check_windows();
    check_cursor();
    // From one look to the other and back, as after a ROM that turned out to be bad: each is the same again.
    if (f) {
        static uint16_t sprites[256 * 256];
        menu_init(&m);
        s.number = -1;
        ui_from_menu(&view, &m, &s);
        run(2);
        memcpy(part, texel[UI_TEX_TOP], sizeof part), memcpy(sprites, texel[UI_TEX_SPRITES], sizeof sprites);
        expect(ui_art(NULL) && !ui_art_ready(), "the simple look");
        check_keys();
        run(2), save(arg[2], "24_simple");
        expect(memcmp(part, texel[UI_TEX_TOP], sizeof part), "it is another one");
        MapMemory other = {.rom = rom, .rom_size = 0x100000};
        expect(!ui_art(&other) && !ui_art_ready(), "not a ROM this knows");
        expect(ui_art(&mem) && ui_art_ready(), "the look of the ROM again");
        run(2);
        expect(!memcmp(part, texel[UI_TEX_TOP], sizeof part) && !memcmp(sprites, texel[UI_TEX_SPRITES], sizeof sprites), "the same as the first time");
    }

    // A tap on a row acts like the pad: cursor there, then A.
    menu_init(&m);
    ui_from_menu(&view, &m, &s);
    expect(ui_keys(&view, UI_ROW + 2, &m) == MK_A && m.cursor == 2, "row to keys");
    expect(ui_keys(&view, UI_BUTTON, &m) == MK_START && ui_keys(&view, UI_NOTHING, &m) == 0, "button to keys");
    s.number = 7, s.number_early = true;
    ui_from_menu(&view, &m, &s);
    run(2);
    expect(tap(80, 210, 80, 210) == UI_NOTHING && tap(240, 210, 240, 210) == UI_NOTHING, "number: no answer too early");
    s.number_early = false;
    ui_from_menu(&view, &m, &s);
    run(2);
    expect(ui_keys(&view, tap(80, 210, 80, 210), &m) == MK_A && ui_keys(&view, tap(240, 210, 240, 210), &m) == MK_B, "number: answers");
    printf("%u checks, %u wrong\n", checks, wrong);
    return errors || wrong;
}

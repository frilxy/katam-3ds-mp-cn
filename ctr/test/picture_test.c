// Host tests for the size and place of the game picture. See picture.mk.
#include "../source/app.h"
#include "../source/picture.h"
#include "../source/stub/app_wide_stub.h"
#include "../source/video_conv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long checks;
#define CHECK(c)                                                          \
    do {                                                                  \
        checks++;                                                         \
        if (!(c)) {                                                       \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c);         \
            exit(1);                                                      \
        }                                                                 \
    } while (0)

static uint32_t seed = 20250101;
static uint32_t rnd(uint32_t below) {
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed % below;
}

static bool same(Rect a, float x, float y, float w, float h) { return a.x == x && a.y == y && a.w == w && a.h == h; }
static bool within(Rect a, Rect b) {
    return a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w + 0.01f && a.y + a.h <= b.y + b.h + 0.01f;
}
static bool overlap(Rect a, Rect b) {
    return a.x + 0.01f < b.x + b.w && b.x + 0.01f < a.x + a.w && a.y + 0.01f < b.y + b.h && b.y + 0.01f < a.y + a.h;
}

// The texture is taken apart again by the definition of the format.
static void test_tiles(void) {
    static const int strides[] = {400, 401, 512};
    enum { TEXELS = VTEX_WIDE_W * VTEX_WIDE_H };
    uint16_t *dst = malloc(TEXELS * 2);
    for (int k = 0; k < 3; k++) {
        int stride = strides[k];
        size_t n = (size_t)stride * 239 + 400; // exactly what may be read
        uint16_t *src = malloc(n * 2);
        for (size_t i = 0; i < n; i++) src[i] = (uint16_t)rnd(0x10000);
        memset(dst, 0xAA, TEXELS * 2);
        video_tile_wide(src, 400, 240, stride, dst);
        for (int y = 0; y < VTEX_WIDE_H; y++)
            for (int x = 0; x < VTEX_WIDE_W; x++) {
                int z = 0;
                for (int b = 0; b < 3; b++) z |= (x >> b & 1) << (2 * b) | (y >> b & 1) << (2 * b + 1);
                int at = (y / 8 * (VTEX_WIDE_W / 8) + x / 8) * 64 + z;
                if (x >= 400 || y >= 240) {
                    CHECK(dst[at] == 0xAAAA);
                    continue;
                }
                CHECK((unsigned)at * 2 < VTEX_WIDE_BYTES);
                int c = src[y * stride + x];
                CHECK(dst[at] == ((c & 31) << 11 | (c >> 5 & 31) << 6 | (c >> 10 & 31) << 1 | 1));
            }
        free(src);
    }
    free(dst);
}

static AppPicture made(bool wide, AppWideReason why) {
    return wide ? (AppPicture){NULL, 400, 240, 400, 80, 40, why} : (AppPicture){NULL, 240, 160, 240, 0, 0, why};
}

static void test_place(void) {
    PicturePlace p = {0};
    AppPicture w = made(true, APP_WIDE_OK), c = made(false, APP_WIDE_ROOM), off = made(false, APP_WIDE_OFF);
    for (int want = 0; want < PICTURE_SIZES; want++) { // a wide frame is never scaled, whatever is wanted next
        p = picture_place(&w, (PictureSize)want, &p);
        CHECK(same(p.drawn, 0, 0, 400, 240) && same(p.view, 80, 40, 240, 160) && !p.enlarged);
    }
    w.left = 13, w.top = 71;
    p = picture_place(&w, PICTURE_WIDE, &p);
    CHECK(same(p.view, 13, 71, 240, 160));
    p = picture_place(&c, PICTURE_WIDE, &p);
    CHECK(same(p.drawn, 20, 0, 360, 240) && same(p.view, 20, 0, 360, 240) && p.enlarged);
    p = picture_place(&off, PICTURE_BIG, &p);
    CHECK(same(p.drawn, 20, 0, 360, 240) && p.enlarged);
    p = picture_place(&off, PICTURE_WIDE, &p); // not one step smaller on the way
    CHECK(same(p.drawn, 20, 0, 360, 240));
    p = picture_place(&off, PICTURE_SMALL, &p);
    CHECK(same(p.drawn, 80, 40, 240, 160) && !p.enlarged);
    p = picture_place(&off, PICTURE_WIDE, &p); // the last classic frame after the switch is not enlarged
    CHECK(same(p.drawn, 80, 40, 240, 160));
    p = picture_place(&c, PICTURE_WIDE, &p); // but a room without a wide view is
    CHECK(same(p.drawn, 20, 0, 360, 240));
    AppPicture mid = {NULL, 268, 160, 272, 14, 0, APP_WIDE_OK}; // fills the screen, with one pixel over on each side
    for (int want = 0; want < PICTURE_SIZES; want++) {
        p = picture_place(&mid, (PictureSize)want, &p);
        CHECK(same(p.drawn, -1, 0, 402, 240) && same(p.seen, 0, 0, 400, 240) && same(p.view, 20, 0, 360, 240) && p.enlarged);
    }
    CHECK(!strcmp(picture_label(&mid, PICTURE_WIDE), "Wide 1.5x (small room)") && !strcmp(picture_label(&w, PICTURE_WIDE), "Wide"));
    CHECK(!strcmp(picture_label(&c, PICTURE_WIDE), "Classic 1.5x (small room)") && !strcmp(picture_label(&c, PICTURE_SMALL), "Classic 1x"));
    CHECK(!strcmp(picture_label(&off, PICTURE_WIDE), "Wide") && !strcmp(picture_label(&w, PICTURE_BIG), "Classic 1.5x"));
    PicturePlace start = {0};
    CHECK(same(picture_place(&off, PICTURE_WIDE, &start).drawn, 20, 0, 360, 240));
}

static void test_setting(void) {
    CHECK(picture_next(PICTURE_WIDE) == PICTURE_BIG && picture_next(PICTURE_BIG) == PICTURE_SMALL && picture_next(PICTURE_SMALL) == PICTURE_WIDE);
    for (int i = 0; i < PICTURE_SIZES; i++) {
        PictureSize got = picture_next((PictureSize)i);
        picture_parse(&got, picture_key[i]);
        CHECK(got == (PictureSize)i && picture_name[i][0]);
        CHECK(!strpbrk(picture_key[i], "=\r\n") && strlen(picture_key[i]) < 40);
        picture_parse(&got, "");
        picture_parse(&got, "WIDE");
        picture_parse(&got, "1");
        CHECK(got == (PictureSize)i);
    }
}

static void test_tags(void) {
    const Rect screen = {0, 0, 400, 240}, views[] = {{80, 40, 240, 160}, {0, 0, 240, 160}, {160, 80, 240, 160}};
    for (int v = 0; v < 3; v++) {
        Rect view = views[v];
        Rect r = nametag_put(120, 80, 41, 13, view, screen); // same place as the classic picture has it
        CHECK(r.x + 20.5f == view.x + 120.5f && r.y + 13 + 2 == view.y + 80);
        int seen = 0;
        for (int i = 0; i < 300000; i++) {
            int px = (int)rnd(700) - 250, py = (int)rnd(500) - 200;
            float w = 10 + (float)rnd(90), x = view.x + (float)px + 0.5f - w / 2, y = view.y + (float)py - 15;
            r = nametag_put(px, py, w, 13, view, screen);
            CHECK(within(r, screen));
            CHECK(!overlap(r, (Rect){0, 0, 34, 18}) && !overlap(r, (Rect){0, 224, 134, 16}) && !overlap(r, (Rect){316, 222, 84, 18}));
            bool free_spot = x >= 0 && x + w <= 400 && y >= 18 && y + 13 <= 222;
            if (free_spot) { // also for heads outside the original view
                CHECK(r.x == x && r.y == y);
                seen += px < 0 || px > 239 || py < 0 || py > 159;
            }
        }
        CHECK(seen > 10000);
    }
    const Rect classic[] = {{80, 40, 240, 160}, {20, 0, 360, 240}}; // in the classic sizes too
    for (int k = 0; k < 2; k++) {
        Rect p = classic[k];
        float s = p.w / 240;
        for (int i = 0; i < 200000; i++) {
            Rect r = nametag_place((int)rnd(65536) - 32768, (int)rnd(65536) - 32768, (float)rnd(90), 13, p);
            CHECK(within(r, p));
            CHECK(!overlap(r, (Rect){p.x, p.y, 34 * s, 18 * s}) && !overlap(r, (Rect){p.x, p.y + 144 * s, 134 * s, 16 * s}));
        }
    }
    CHECK(nametag_put(0, 0, 1000, 13, views[0], screen).x == 0);
}

static void test_stub(void) {
    const uint16_t left[APP_PLAYERS] = {0x20}, none[APP_PLAYERS] = {0};
    AppInit in = {.player_mask = 1};
    AppPicture p;
    char err[80];
    CHECK(app_init(&in, err, sizeof err));
#define FRAME(k) (app_run_frame(k, 0xE, 0), app_wide_stub_draw(), app_picture(&p))
    FRAME(none);
    CHECK(p.width == 240 && p.height == 160 && p.stride == 240 && p.reason == APP_WIDE_OFF && p.pixels == app_framebuffer());
    app_wide_set(true);
    app_picture(&p);
    CHECK(p.reason == APP_WIDE_OFF); // not before the next frame
    FRAME(none);
    CHECK(p.width == 400 && p.height == 240 && p.stride == 400 && p.reason == APP_WIDE_OK && p.left == 80 && p.top == 40);
    for (int y = 0; y < 160; y++) CHECK(!memcmp(p.pixels + (y + 40) * 400 + 80, app_framebuffer() + y * 240, 480));
    for (int i = 0; i < 100; i++) FRAME(left);
    CHECK(p.width == 240 && p.reason == APP_WIDE_ROOM);
    app_exit();
}

int main(void) {
    test_tiles();
    test_place();
    test_setting();
    test_tags();
    test_stub();
    printf("picture_test: all passed, %lu checks\n", checks);
    return 0;
}

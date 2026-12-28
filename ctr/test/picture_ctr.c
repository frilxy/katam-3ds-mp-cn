// Shows made-up pictures in changing sizes and reads the screen back after each
// one. Every refresh must show exactly the picture that was handed over last:
// not the one before, not black, not a mixture. Result: 3ds/katam/picture_test.txt
#include "../source/console/input.h"
#include "../source/console/video.h"
#include "../source/app.h"
#include "../source/video_conv.h"
#include "diag.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DIR "sdmc:/3ds/katam"
#define FRAMES 600
#define DEAF 500 // from here on the graphics chip does not answer: no picture may be wrong, one is late, and the log says it

static bool gave_up;
static char logged[300]; // what the program would have in its log
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) {
    size_t n = strlen(logged);
    gave_up |= strstr(text, "no answer from the graphics chip") != NULL;
    if (e == DIAG_E_NOTE) snprintf(logged + n, sizeof logged - n, "log: %ld %ld %s\n", (long)a, (long)b, text);
}

static u16 pixels[400 * 240] __attribute__((aligned(4))), ready[400 * 240] __attribute__((aligned(4)));
static u32 seed = 1;
static u32 rnd(u32 below) {
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed % below;
}

// What the game library does: draws where it is told, after asking.
static u16 *chip_wide, *chip_classic;
static void (*before_drawing)(void);
static u32 by_chip;
void autotest_after_frame(void) {}
void input_scan(void) { hidScanInput(); }
u32 input_down(void) { return hidKeysDown(); }
void app_picture_memory(uint16_t *wide, uint16_t *classic, void (*before)(void)) { chip_wide = wide, chip_classic = classic, before_drawing = before; }

// size: 0 classic, 1 wide
static AppPicture make(int size, AppWideReason why, u32 frame) {
    AppPicture p = {pixels, 240, 160, 240, 0, 0, why, APP_BGR555, false};
    if (size == 1) p.width = p.stride = 400, p.height = 240, p.left = 80, p.top = 40;
    u32 kind = frame % 3, n = (u32)(p.stride * p.height);
    for (u32 i = 0; i < n; i++) {
        u32 x = i % (u32)p.stride, y = i / (u32)p.stride;
        pixels[i] = (u16)(kind == 0 ? rnd(0x8000)                                  // every pixel different
                        : kind == 1 ? ((x ^ y ^ frame / 3) & 1 ? 0x7FFF : 0)       // one-pixel checkerboard
                                    : (x + frame) % 32 | y % 32 << 5 | (x / 32 + y / 32) % 32 << 10);
    }
    if (chip_wide && frame / 6 % 2) before_drawing(); // this may take the memory away
    if (chip_wide && frame / 6 % 2) { // for the graphics chip
        p.stride = size == 1 ? VTEX_WIDE_W : VTEX_SIZE;
        u16 *to = size == 1 ? chip_wide : chip_classic;
        p.pixels = to, p.colours = APP_RGBX5551, p.for_chip = true;
        for (int y = 0; y < p.height; y++)
            for (int x = 0; x < p.width; x++) {
                u16 c = pixels[y * p.width + x];
                to[y * p.stride + x] = (u16)(c << 11 | (c & 0x3E0) << 1 | (c >> 9 & 0x3E) | rnd(2));
            }
        by_chip++;
    } else if (frame / 3 % 2) { // the same in the texture's colours, with anything in the spare bit
        p.pixels = ready, p.colours = APP_RGBX5551;
        for (u32 i = 0; i < n; i++) ready[i] = (u16)(pixels[i] << 11 | (pixels[i] & 0x3E0) << 1 | (pixels[i] >> 9 & 0x3E) | rnd(2));
    }
    return p;
}

// The buffer that the display controller is reading now, from its registers.
static const u8 *on_display(void) {
    static const u8 *known[2]; // gfxGetFramebuffer() gives them in turn
    u32 at[2], select;
    u16 h, w;
    const u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &h, &w);
    if (fb != known[0] && fb != known[1]) known[known[0] != NULL] = fb;
    if (R_FAILED(GSPGPU_ReadHWRegs(0x400468, at, 8)) || R_FAILED(GSPGPU_ReadHWRegs(0x400478, &select, 4))) return NULL;
    for (int i = 0; i < 2; i++)
        if (known[i] && osConvertVirtToPhys(known[i]) == at[select & 1]) return known[i];
    return NULL;
}

static int channel(int x, int y, int c) { // c: 0 red
    int v = pixels[y * 240 + x] >> (5 * c) & 31;
    return v << 3 | v >> 2;
}

static struct { u32 frames[3]; int worst, rounding; } seen;

// size: 0 wide, 1 enlarged, 2 small. Returns the number of wrong pixels.
static u32 compare(const u8 *fb, int size) {
    static u8 copy[400 * 240 * 3];
    u32 bad = 0;
    GSPGPU_InvalidateDataCache(fb, sizeof copy);
    memcpy(copy, fb, sizeof copy);
    seen.frames[size]++;
    for (int x = 0; x < 400; x++)
        for (int y = 0; y < 240; y++) {
            const u8 *got = copy + (x * 240 + 239 - y) * 3; // blue first
            for (int c = 0; c < 3; c++) {
                // 32 levels are 8 apart; a graphics chip may round 5 bits to 8 either way.
                int have = got[2 - c], want = 0, slack = 1;
                if (size == 0) {
                    int v = pixels[y * 400 + x] >> (5 * c) & 31;
                    want = v << 3 | v >> 2;
                } else if (size == 2) {
                    if (x >= 80 && x < 320 && y >= 40 && y < 200) want = channel(x - 80, y - 40, c);
                } else if (x >= 20 && x < 380) {
                    // Of every three pixels the middle one is the average of its two neighbours.
                    int px = x - 20, x0 = px / 3 * 2 + (px % 3 == 2), x1 = px / 3 * 2 + (px % 3 != 0);
                    int y0 = y / 3 * 2 + (y % 3 == 2), y1 = y / 3 * 2 + (y % 3 != 0);
                    want = (channel(x0, y0, c) + channel(x1, y0, c) + channel(x0, y1, c) + channel(x1, y1, c) + 2) / 4;
                    slack = 2;
                }
                int d = abs(have - want);
                int *most = size & 1 ? &seen.worst : &seen.rounding;
                if (d > *most) *most = d;
                if (d > slack) {
                    bad++;
                    break;
                }
            }
        }
    return bad;
}

static void save(const u8 *fb, const char *name) {
    static u8 out[54 + 400 * 240 * 3];
    u32 size = sizeof out, head[] = {size, 0, 54, 40, 400, 240, 1 | 24 << 16, 0, size - 54};
    memset(out, 0, 54);
    memcpy(out, "BM", 2);
    memcpy(out + 2, head, sizeof head);
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 400; x++) memcpy(out + 54 + (y * 400 + x) * 3, fb + (x * 240 + y) * 3, 3);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    fwrite(out, 1, size, f);
    fclose(f);
}

static void tags(PicturePlace place) {
    static const struct { int x, y; const char *name; } who[] = {
        {120, 70, "Middle"}, {-60, 100, "Left"}, {300, 20, "Far right"}, {-70, 185, "On the lives"},
        {-75, -30, "On the phone"}, {500, 60, "Off the screen"}, {290, 195, "On the name"}};
    for (int i = 0; i < 7; i++) {
        float x = place.view.x + ((float)who[i].x + 0.5f) * place.view.w / 240, y = place.view.y + (float)who[i].y * place.view.h / 160;
        box(x - 1, y, 2, 14, player_rgba(i % 4)); // the head
        Rect r = nametag_put(who[i].x, who[i].y, (float)(int)(text_width(0.4f, who[i].name) + 7), 13, place.view, place.seen);
        box(r.x, r.y, r.w, r.h, SHADE);
        text(r.x + 3, r.y + 0.5f, 0.4f, player_rgba(i % 4), who[i].name);
    }
}

// A frame whose picture is left out, as after a rollback on an older console: the game has drawn something, nobody hands it
// over, and nothing is drawn. The display has to keep what it shows. Returns 0 if it does.
static u32 left_out(void) {
    static u8 before[400 * 240 * 3];
    const u8 *fb = on_display();
    if (!fb) return 1;
    GSPGPU_InvalidateDataCache(fb, sizeof before);
    memcpy(before, fb, sizeof before);
    if (chip_wide) before_drawing();
    if (chip_wide) memset(chip_wide, 0x35, VTEX_WIDE_W * APP_WIDE_H * 2), memset(chip_classic, 0x35, VTEX_SIZE * APP_FB_H * 2);
    video_wait_refresh();
    video_begin(), video_end();
    video_wait_refresh();
    gspWaitForEvent(GSPGPU_EVENT_VBlank1, true);
    if (!(fb = on_display())) return 1;
    GSPGPU_InvalidateDataCache(fb, sizeof before);
    return memcmp(before, fb, sizeof before) != 0;
}

int main(void) {
    if (!video_init()) return 1;
    video_chip_picture(true);
    osSetSpeedupEnable(true);
    mkdir("sdmc:/3ds", 0777), mkdir(DIR, 0777), mkdir(DIR "/shots", 0777);
    char said[1200];
    int n = 0;
    u32 bad_frames = 0, unseen = 0, late = 0, black_start = 0;
    u64 wide_ticks = 0, classic_ticks = 0;
    float gpu[3] = {0};
    u32 chip_until_then = 0, tried = 0, changed = 0;
    PictureSize want = PICTURE_WIDE;
    PicturePlace place;

    video_forget_picture(); // nothing must be drawn before the first upload
    const u8 *fb = NULL;
    for (int i = 0; i < 3; i++) {
        video_begin(), video_top(C2D_Color32(0, 0, 0, 255));
        place = video_show_picture(want);
        video_end();
        gspWaitForVBlank(), gspWaitForVBlank();
        fb = on_display();
    }
    memset(pixels, 0, sizeof pixels);
    black_start = !fb || place.drawn.w != 0 || compare(fb, 0);
    memset(&seen, 0, sizeof seen);

    int shown = 1; // what the frame before was drawn as
    for (u32 f = 0; f < FRAMES && aptMainLoop(); f++) {
        // Every frame another size, then every third, then at random, with the setting changing too.
        int wide = (int)(f < 200 ? f % 2 : f < 400 ? f / 3 % 2 : rnd(2));
        AppWideReason why = wide ? APP_WIDE_OK : APP_WIDE_OFF;
        if (f >= 100 && rnd(3) == 0) want = picture_next(want);
        if (f == DEAF) video_chip_deaf(), chip_until_then = by_chip;
        AppPicture p = make(wide, why, f);
        int size = wide ? 0 : want == PICTURE_SMALL || (want == PICTURE_WIDE && shown == 2) ? 2 : 1;
        video_forget_refreshes();
        video_wait_refresh();
        video_begin();
        u64 t = svcGetSystemTick();
        video_upload_picture(&p);
        t = svcGetSystemTick() - t;
        *(wide ? &wide_ticks : &classic_ticks) += t;
        video_top(C2D_Color32(0, 0, 0, 255));
        video_show_picture(want);
        video_end();
        late += video_wait_refresh() != 1;
        gspWaitForEvent(GSPGPU_EVENT_VBlank1, true); // the registers are set at the refresh; look in the next one
        fb = on_display();
        if (!fb) unseen++;
        u32 bad = fb ? compare(fb, size) : 1;
        if (bad && !bad_frames++) {
            n += snprintf(said + n, sizeof said - (size_t)n, "first wrong frame %lu, size %d: %lu pixels\n", f, size, bad);
            if (fb) save(fb, DIR "/shots/wrong_picture.bmp");
            FILE *e = fopen(DIR "/shots/wanted.bin", "wb");
            if (e) fwrite(pixels, 1, sizeof pixels, e), fclose(e);
        }
        gpu[size] = video_gpu_ms();
        shown = size;
        if (f % 7 == 3) tried++, changed += left_out();
    }
    for (int k = 0; k < 2; k++) {
        AppPicture p = make(!k, k ? APP_WIDE_OFF : APP_WIDE_OK, 2);
        for (int i = 0; i < 400 * 240; i++) pixels[i] = pixels[i] >> 1 & 0x3DEF;
        video_begin(), video_upload_picture(&p), video_top(C2D_Color32(0, 0, 0, 255));
        tags(video_show_picture(PICTURE_WIDE));
        video_end();
        gspWaitForVBlank(), gspWaitForVBlank();
        if ((fb = on_display())) save(fb, k ? DIR "/shots/tags_classic.bmp" : DIR "/shots/tags_wide.bmp");
    }

    bool heard = gave_up && !chip_wide && by_chip <= chip_until_then + 1;
    s64 v = 0;
    bool emulator = R_SUCCEEDED(svcGetSystemInfo(&v, 0x20000, 0)) && v != 0;
    n += snprintf(said + n, sizeof said - (size_t)n,
                  "%s: %lu of %d frames wrong, %lu not readable, start %s, chip given up %s\n"
                  "frames compared: wide %lu, enlarged %lu, small %lu; enlarged: worst difference %d of 255\n"
                  "one to one: worst difference %d of 255 (levels are 8 apart)\n"
                  "refreshes missed: %lu, textures made by the graphics chip: %lu; pictures left out: %lu, display changed: %lu\n"
                  "%supload: wide %.0f us, classic %.0f us. GPU: %.2f / %.2f / %.2f ms\n%sEND\n",
                  bad_frames || black_start || !heard || changed ? "FAILED" : "passed", bad_frames, FRAMES, unseen, black_start ? "NOT BLACK" : "black", heard ? "as it must" : "NOT", seen.frames[0],
                  seen.frames[1], seen.frames[2], seen.worst, seen.rounding, late, by_chip, tried, changed, emulator ? "EMULATOR, times mean nothing: " : "",
                  (double)wide_ticks / (SYSCLOCK_ARM11 / 1e6) / (seen.frames[0] + 1),
                  (double)classic_ticks / (SYSCLOCK_ARM11 / 1e6) / (seen.frames[1] + seen.frames[2] ? seen.frames[1] + seen.frames[2] : 1), gpu[0],
                  gpu[1], gpu[2], logged);
    FILE *f = fopen(DIR "/picture_test.txt", "w");
    if (f) fputs(said, f), fclose(f);
    while (!emulator && aptMainLoop()) {
        video_wait_refresh();
        input_scan();
        if (input_down() & KEY_START) break;
        video_begin(), video_top(NAVY), text_wrap(10, 20, 0.45f, WHITE, 380, said), video_bottom(NAVY);
        text_center(160, 100, 0.6f, WHITE, "START: quit");
        video_end();
    }
    video_exit();
    return 0;
}

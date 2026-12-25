// Scripted input and screenshots, for running the shell in an emulator without
// hands. Only in the build made by `make autotest`. The script is
// sdmc:/3ds/katam/input.txt; frames count input_scan() calls.
//
//   60 A          press A at frame 60 for 4 frames (names joined with +)
//   90 hold A     keep it down until "90 hold -"
//   95 touch 30 200
//   99 type 1.2.3.4       answer to the next keyboard; without one it is cancelled
//   120 shot name         both screens to sdmc:/3ds/katam/shots/name_{top,bottom}.bmp
//
// sdmc:/3ds/katam/autotest.txt gets a line per picture and "end" after a clean exit.
#include "../source/console/input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DIR "sdmc:/3ds/katam/"
#define LINES 200

static struct { u32 frame; char what[60]; } script[LINES];
static int count = -1, at;
static u32 frame, held, down, pulse, pulse_end, latched;
static touchPosition touch;
static char typed[64], shot[40];

static void log_line(const char *s) {
    FILE *f = fopen(DIR "autotest.txt", "a");
    if (!f) return;
    fprintf(f, "%lu %s\n", frame, s);
    fclose(f);
}

static void load(void) {
    char line[100];
    count = 0;
    FILE *f = fopen(DIR "input.txt", "r");
    if (!f) return;
    while (count < LINES && fgets(line, sizeof line, f))
        if (sscanf(line, "%lu %59[^\r\n]", &script[count].frame, script[count].what) == 2) count++;
    fclose(f);
}

static u32 keys(const char *s) {
    static const struct { const char *name; u32 key; } names[] = {
        {"A", KEY_A}, {"B", KEY_B}, {"X", KEY_X}, {"Y", KEY_Y}, {"L", KEY_L}, {"R", KEY_R}, {"ZL", KEY_ZL}, {"ZR", KEY_ZR},
        {"START", KEY_START}, {"SELECT", KEY_SELECT}, {"UP", KEY_DUP}, {"DOWN", KEY_DDOWN}, {"LEFT", KEY_DLEFT}, {"RIGHT", KEY_DRIGHT}};
    char copy[60];
    u32 k = 0;
    snprintf(copy, sizeof copy, "%s", s);
    for (char *p = strtok(copy, "+"); p; p = strtok(NULL, "+"))
        for (size_t i = 0; i < sizeof names / sizeof *names; i++)
            if (!strcmp(p, names[i].name)) k |= names[i].key;
    return k;
}

void input_scan(void) {
    if (count < 0) load();
    hidScanInput(); // keep the real path running too
    frame++;
    for (; at < count && script[at].frame <= frame; at++) {
        const char *w = script[at].what;
        int x, y;
        if (sscanf(w, "touch %d %d", &x, &y) == 2) {
            touch = (touchPosition){(u16)x, (u16)y};
            pulse = KEY_TOUCH, pulse_end = frame + 4;
        } else if (!strncmp(w, "hold ", 5)) latched = keys(w + 5);
        else if (!strncmp(w, "type ", 5)) snprintf(typed, sizeof typed, "%s", w + 5);
        else if (!strncmp(w, "shot ", 5)) snprintf(shot, sizeof shot, "%s", w + 5);
        else pulse = keys(w), pulse_end = frame + 4;
    }
    if (frame >= pulse_end) pulse = 0;
    u32 now = pulse | latched;
    down = now & ~held;
    held = now;
}

u32 input_down(void) { return down; }
u32 input_held(void) { return held; }
void input_touch(touchPosition *t) { *t = touch; }

bool autotest_typed(char *out, size_t size) {
    bool any = typed[0] != 0;
    if (any) snprintf(out, size, "%s", typed);
    log_line(any ? "keyboard answered" : "keyboard cancelled");
    typed[0] = 0;
    return any;
}

static void save_screen(gfxScreen_t screen, const char *suffix) {
    u16 h, w; // the framebuffer lies on its side
    char path[120];
    // gfxGetFramebuffer() gives the hidden buffer. Two swaps in a row show us
    // the one the player sees and leave the screen as it was.
    gfxScreenSwapBuffers(screen, false);
    const u8 *fb = gfxGetFramebuffer(screen, GFX_LEFT, &h, &w);
    gfxScreenSwapBuffers(screen, false);
    GSPGPU_InvalidateDataCache(fb, (u32)w * h * 3);
    u32 size = (u32)w * h * 3;
    u8 *out = malloc(size + 54), *p = out ? out + 54 : NULL;
    if (!out) return;
    memset(out, 0, 54);
    memcpy(out, "BM", 2);
    u32 head[] = {size + 54, 0, 54, 40, w, h, 1 | 24 << 16, 0, size};
    memcpy(out + 2, head, sizeof head);
    for (u32 y = 0; y < h; y++) // bottom row first, as in the framebuffer
        for (u32 x = 0; x < w; x++, p += 3) memcpy(p, fb + (x * h + y) * 3, 3);
    snprintf(path, sizeof path, DIR "shots/%s_%s.bmp", shot, suffix);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(out, 1, size + 54, f);
        fclose(f);
    }
    free(out);
}

void autotest_after_frame(void) {
    if (!shot[0]) return;
    mkdir(DIR "shots", 0777);
    gspWaitForVBlank(); // GPU done, swapped and on display
    gspWaitForVBlank();
    save_screen(GFX_TOP, "top");
    save_screen(GFX_BOTTOM, "bottom");
    log_line(shot);
    shot[0] = 0;
}

void autotest_end(void) { log_line("end"); }

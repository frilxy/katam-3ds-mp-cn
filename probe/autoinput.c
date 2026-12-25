#include "autoinput.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_LINES 512
#define SHOT_DIR "sdmc:/3ds/katam/shots"

typedef struct { u32 frame, keys; char cmd; char arg[24]; } Step;
static Step sSteps[MAX_LINES];
static int sCount, sNext;
static u32 sHeld;
static bool sExit;
static char sShot[24];

static const struct { const char *name; u32 key; } kNames[] = {
    {"A", KEY_A}, {"B", KEY_B}, {"SELECT", KEY_SELECT}, {"START", KEY_START},
    {"RIGHT", KEY_DRIGHT}, {"LEFT", KEY_DLEFT}, {"UP", KEY_DUP}, {"DOWN", KEY_DDOWN},
    {"R", KEY_R}, {"L", KEY_L}, {"X", KEY_X}, {"Y", KEY_Y},
};

static u32 parse_keys(char *s) {
    u32 keys = 0;
    for (char *t = strtok(s, "+"); t; t = strtok(NULL, "+"))
        for (size_t i = 0; i < sizeof kNames / sizeof *kNames; i++)
            if (!strcmp(t, kNames[i].name)) keys |= kNames[i].key;
    return keys;
}

bool autoinput_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[96], word[32], arg[24];
    unsigned long frame;
    sCount = sNext = 0; sHeld = 0; sExit = false; sShot[0] = 0;
    while (sCount < MAX_LINES && fgets(line, sizeof line, f)) {
        arg[0] = 0;
        if (line[0] == '#' || sscanf(line, "%lu %31s %23s", &frame, word, arg) < 2) continue;
        Step *s = &sSteps[sCount++];
        s->frame = frame; s->keys = 0; s->cmd = 'k';
        strcpy(s->arg, arg);
        if (!strcmp(word, "!shot")) s->cmd = 's';
        else if (!strcmp(word, "!exit")) s->cmd = 'x';
        else s->keys = parse_keys(word);
    }
    fclose(f);
    return true;
}

u32 autoinput_step(u32 frame) {
    while (sNext < sCount && sSteps[sNext].frame <= frame) {
        const Step *s = &sSteps[sNext++];
        if (s->cmd == 'k') sHeld = s->keys;
        else if (s->cmd == 's') strcpy(sShot, s->arg[0] ? s->arg : "shot");
        else sExit = true;
    }
    return sHeld;
}

bool autoinput_should_exit(void) { return sExit; }

void autoinput_shots(void) {
    if (!sShot[0]) return;
    char path[96];
    mkdir(SHOT_DIR, 0777);
    snprintf(path, sizeof path, SHOT_DIR "/%s_top.bmp", sShot);
    screenshot_bmp(path, GFX_TOP);
    snprintf(path, sizeof path, SHOT_DIR "/%s_bottom.bmp", sShot);
    screenshot_bmp(path, GFX_BOTTOM);
    sShot[0] = 0;
}

static void put32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

// Framebuffers are stored as columns, bottom to top; BMP rows also run bottom to top.
bool screenshot_bmp(const char *path, gfxScreen_t screen) {
    u16 fbw, fbh; // rotated: fbw is the visible height, fbh the visible width
    const u8 *fb = gfxGetFramebuffer(screen, GFX_LEFT, &fbw, &fbh);
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(screen);
    u32 bpp = gspGetBytesPerPixel(fmt), w = fbh, h = fbw, stride = (w * 3 + 3) & ~3u;
    u32 size = 54 + stride * h;
    u8 *out = calloc(1, size);
    if (!out) return false;
    GSPGPU_InvalidateDataCache(fb, (u32)fbw * fbh * bpp);
    out[0] = 'B'; out[1] = 'M';
    put32(out + 2, size); put32(out + 10, 54); put32(out + 14, 40);
    put32(out + 18, w); put32(out + 22, h);
    out[26] = 1; out[28] = 24;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            const u8 *s = fb + (x * fbw + y) * bpp;
            u8 *d = out + 54 + y * stride + x * 3;
            if (fmt == GSP_BGR8_OES) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; }
            else if (fmt == GSP_RGBA8_OES) { d[0] = s[1]; d[1] = s[2]; d[2] = s[3]; }
            else if (fmt == GSP_RGB565_OES) {
                u16 v = s[0] | s[1] << 8;
                d[0] = (v & 31) << 3; d[1] = (v >> 5 & 63) << 2; d[2] = (v >> 11) << 3;
            } else {
                u16 v = s[0] | s[1] << 8; // RGB5_A1
                d[0] = (v >> 1 & 31) << 3; d[1] = (v >> 6 & 31) << 3; d[2] = (v >> 11) << 3;
            }
        }
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(out, 1, size, f) == size;
    if (f && fclose(f)) ok = false;
    free(out);
    return ok;
}

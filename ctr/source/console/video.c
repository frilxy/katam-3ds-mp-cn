#include "video.h"
#include "../app.h"
#include "../video_conv.h"
#include "input.h"

static C3D_RenderTarget *top, *bottom;
static C3D_Tex tex[2]; // two, so the GPU never reads one while the CPU writes it
static int shown;
static C2D_TextBuf glyphs;
static u32 last_refresh;

bool video_init(void) {
    gfxInitDefault();
    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE) || !C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) return false;
    C2D_Prepare();
    top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    glyphs = C2D_TextBufNew(4096);
    if (!top || !bottom || !glyphs) return false;
    for (int i = 0; i < 2; i++) {
        if (!C3D_TexInit(&tex[i], VTEX_SIZE, VTEX_SIZE, GPU_RGBA5551)) return false;
        u16 *p = tex[i].data;
        for (int k = 0; k < VTEX_SIZE * VTEX_SIZE; k++) p[k] = 1; // opaque black
        C3D_TexFlush(&tex[i]);
    }
    video_forget_refreshes();
    return true;
}

void video_exit(void) {
    for (int i = 0; i < 2; i++)
        if (tex[i].data) C3D_TexDelete(&tex[i]);
    if (glyphs) C2D_TextBufDelete(glyphs);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
}

u32 video_wait_refresh(void) {
    u32 now;
    while ((now = C3D_FrameCounter(0)) == last_refresh) gspWaitForAnyEvent();
    u32 passed = now - last_refresh;
    last_refresh = now;
    return passed;
}

void video_forget_refreshes(void) { last_refresh = C3D_FrameCounter(0); }

bool video_begin(void) {
    bool in_time = C3D_FrameBegin(C3D_FRAME_NONBLOCK);
    if (!in_time) C3D_FrameBegin(0);
    C2D_TextBufClear(glyphs);
    return in_time;
}

static void target(C3D_RenderTarget *t, u32 clear) {
    C2D_TargetClear(t, clear);
    C2D_SceneBegin(t);
}

void video_top(u32 clear) { target(top, clear); }
void video_bottom(u32 clear) { target(bottom, clear); }
void video_bottom_keep(void) { C2D_SceneBegin(bottom); }
void video_end(void) {
    C3D_FrameEnd(0);
#ifdef AUTOTEST
    autotest_after_frame();
#endif
}
float video_gpu_ms(void) { return C3D_GetDrawingTime(); }

void video_upload(const uint16_t *bgr555) {
    shown ^= 1;
    video_tile(bgr555, tex[shown].data);
    C3D_TexFlush(&tex[shown]);
}

Rect video_picture(bool big) {
    float s = big ? 1.5f : 1.0f, w = APP_FB_W * s, h = APP_FB_H * s;
    return (Rect){(400 - w) / 2, (240 - h) / 2, w, h};
}

void video_draw_picture(bool big) {
    static const Tex3DS_SubTexture part = {
        APP_FB_W, APP_FB_H, 0.0f, 1.0f, (float)APP_FB_W / VTEX_SIZE, 1.0f - (float)APP_FB_H / VTEX_SIZE};
    Rect r = video_picture(big);
    float s = r.w / APP_FB_W;
    GPU_TEXTURE_FILTER_PARAM f = big ? GPU_LINEAR : GPU_NEAREST;
    C3D_TexSetFilter(&tex[shown], f, f);
    C2D_DrawImageAt((C2D_Image){&tex[shown], &part}, r.x, r.y, 0.5f, NULL, s, s);
}

static bool parse(C2D_Text *t, const char *s) {
    if (!*s || C2D_TextBufGetNumGlyphs(glyphs) > 3500) return false;
    C2D_TextParse(t, glyphs, s);
    C2D_TextOptimize(t);
    return true;
}

void text(float x, float y, float scale, u32 colour, const char *s) {
    C2D_Text t;
    if (parse(&t, s)) C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, scale, scale, colour);
}

void text_center(float x, float y, float scale, u32 colour, const char *s) {
    C2D_Text t;
    if (parse(&t, s)) C2D_DrawText(&t, C2D_WithColor | C2D_AlignCenter, x, y, 0.5f, scale, scale, colour);
}

void text_wrap(float x, float y, float scale, u32 colour, float width, const char *s) {
    C2D_Text t;
    if (parse(&t, s)) C2D_DrawText(&t, C2D_WithColor | C2D_WordWrap, x, y, 0.5f, scale, scale, colour, width);
}

float text_width(float scale, const char *s) {
    C2D_Text t;
    float w = 0;
    if (parse(&t, s)) C2D_TextGetDimensions(&t, scale, scale, &w, NULL);
    return w;
}

void box(float x, float y, float w, float h, u32 colour) { C2D_DrawRectSolid(x, y, 0.5f, w, h, colour); }

u32 player_rgba(int slot) {
    const uint8_t *c = player_colour[slot];
    return C2D_Color32(c[0], c[1], c[2], 255);
}

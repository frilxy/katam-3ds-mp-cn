#include "video.h"
#include "../app.h"
#include "../pacing.h"
#include "../video_conv.h"
#include "diag.h"
#include "input.h"
#include "picture_gx.h"
#include <string.h>


static C3D_RenderTarget *top, *bottom;
// Two of each, so the GPU never reads one while the CPU writes it.
static C3D_Tex tex[2], wide_tex[2];
static int shown;
// The picture at twice its size, as a step to 1.5 times. In video memory.
#define TWICE_W 1024
#define TWICE_H 512
static C3D_Tex twice_tex;
static C3D_RenderTarget *twice; // NULL: no memory, then the plain filter has to do
static bool twice_done;          // for the last upload
static AppPicture picture; // the last upload; width 0: none
static PicturePlace place;
static C2D_TextBuf glyphs;
static u32 last_refresh;
static u64 refreshed_at;
static bool in_frame;

// 1: the graphics chip turns the picture into the texture, in the same queue as the drawing. 0: the processor does it. The
// speed test says whether the chip makes the same texture.
#ifndef CHIP_PICTURE
#define CHIP_PICTURE 1
#endif
#define CHIP_PATIENCE 50000000 // ns; it needs one or two milliseconds
static u16 *chip_wide, *chip_classic; // where the game draws then
static LightEvent chip_done;
static bool chip_queued, chip_reads;
static bool chip_given_up;
static bool chip_deaf; // for tests: no answer arrives any more

// The first transfer that ends after video_upload_picture() is that of the picture: the queue is empty when a frame begins.
static void transfer_ended(void *unused) {
    (void)unused;
    if (!chip_deaf) LightEvent_Signal(&chip_done);
}

// The next picture is drawn into the same memory. In play the chip is always done: video_begin() waits for the whole queue.
// Only frames outside of video_begin() and video_end() can follow so closely that there is something to wait for. If no
// answer comes, the chip may still read there: the game draws into its own memory from now on, and the processor takes over.
static void chip_wait(void) {
    if (chip_reads && LightEvent_WaitTimeout(&chip_done, CHIP_PATIENCE)) {
        chip_given_up = true;
        app_picture_memory(NULL, NULL, NULL);
        diag_event(DIAG_E_NOTE, CHIP_PATIENCE / 1000000, 0, "no answer from the graphics chip, the processor makes the pictures: ms waited");
    }
    chip_reads = false;
}

void video_wait_chip(void) { chip_wait(); }
#ifdef AUTOTEST
void video_chip_deaf(void) { chip_deaf = true; }
#endif

void video_chip_picture(bool on) {
    if (!on || !app_picture_memory || chip_wide) return;
    chip_wide = linearAlloc(GX_WIDE_BYTES), chip_classic = linearAlloc(GX_CLASSIC_BYTES);
    if (!chip_wide || !chip_classic) {
        linearFree(chip_wide), linearFree(chip_classic);
        chip_wide = chip_classic = NULL;
        return;
    }
    memset(chip_wide, 0, GX_WIDE_BYTES), memset(chip_classic, 0, GX_CLASSIC_BYTES);
    LightEvent_Init(&chip_done, RESET_STICKY);
    gspSetEventCallback(GSPGPU_EVENT_PPF, transfer_ended, NULL, false);
    app_picture_memory(chip_wide, chip_classic, chip_wait);
}

static bool make_texture(C3D_Tex *t, u16 w, u16 h) {
    if (!C3D_TexInit(t, w, h, GPU_RGBA5551)) return false;
    u16 *p = t->data;
    for (int k = 0; k < w * h; k++) p[k] = 1; // opaque black
    C3D_TexFlush(t);
    C3D_TexSetFilter(t, GPU_NEAREST, GPU_NEAREST);
    return true;
}

bool video_init(void) {
    gfxInitDefault();
    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE) || !C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) return false;
    C2D_Prepare();
    top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    glyphs = C2D_TextBufNew(4096);
    if (!top || !bottom || !glyphs) return false;
    for (int i = 0; i < 2; i++)
        if (!make_texture(&tex[i], VTEX_SIZE, VTEX_SIZE) || !make_texture(&wide_tex[i], VTEX_WIDE_W, VTEX_WIDE_H)) return false;
    if (C3D_TexInitVRAM(&twice_tex, TWICE_W, TWICE_H, GPU_RGBA5551)) {
        C3D_TexSetFilter(&twice_tex, GPU_LINEAR, GPU_LINEAR);
        twice = C3D_RenderTargetCreateFromTex(&twice_tex, GPU_TEXFACE_2D, 0, -1);
    }
    video_forget_refreshes();
    video_chip_picture(CHIP_PICTURE);
    return true;
}

void video_exit(void) {
    for (int i = 0; i < 2; i++) {
        if (tex[i].data) C3D_TexDelete(&tex[i]);
        if (wide_tex[i].data) C3D_TexDelete(&wide_tex[i]);
    }
    if (twice) C3D_RenderTargetDelete(twice);
    if (twice_tex.data) C3D_TexDelete(&twice_tex);
    if (glyphs) C2D_TextBufDelete(glyphs);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
}

u32 video_wait_refresh(void) {
    u32 now;
    bool waited = false;
    while ((now = C3D_FrameCounter(0)) == last_refresh) gspWaitForAnyEvent(), waited = true;
    u32 passed = now - last_refresh;
    // Whoever comes too late does not wait: then it began some time ago, a whole number of refreshes after the one before.
    const u64 tick = svcGetSystemTick(), counted = refreshed_at + (u64)passed * PACE_VBLANK_TICKS;
    refreshed_at = waited || counted > tick || tick - counted > PACE_VBLANK_TICKS ? tick : counted;
    last_refresh = now;
    return passed;
}

u64 video_refreshed_at(void) { return refreshed_at; }
void video_forget_refreshes(void) { last_refresh = C3D_FrameCounter(0); }

bool video_begin(void) {
    bool in_time = C3D_FrameBegin(C3D_FRAME_NONBLOCK);
    if (!in_time) C3D_FrameBegin(0);
    if (!chip_deaf) chip_reads = false; // the queue is empty
    C2D_TextBufClear(glyphs);
    in_frame = true;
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
    in_frame = false;
    chip_reads |= chip_queued, chip_queued = false;
#ifdef AUTOTEST
    autotest_after_frame();
#endif
}
float video_gpu_ms(void) { return C3D_GetDrawingTime(); }

void video_forget_picture(void) {
    picture = (AppPicture){0};
    place = (PicturePlace){0};
}

// Conversion and cache flush of each size on its own, for the log: after the
// first second, then every ten seconds.
static void log_cost(bool wide, u64 ticks) {
    static const char *const what[2][2] = {{"classic picture to texture: us, average and worst", "wide picture to texture: us, average and worst"},
                                           {"classic picture to the graphics chip: us, average and worst", "wide picture to the graphics chip: us, average and worst"}};
    static struct { u32 frames, next; float sum, worst; } cost[2];
    float us = (float)ticks * 1000000.0f / (float)SYSCLOCK_ARM11;
    cost[wide].sum += us;
    if (us > cost[wide].worst) cost[wide].worst = us;
    if (++cost[wide].frames < (cost[wide].next ? cost[wide].next : 60)) return;
    diag_event(DIAG_E_NOTE, (s32)(cost[wide].sum / (float)cost[wide].frames), (s32)cost[wide].worst, what[picture.for_chip && !chip_given_up][wide]);
    cost[wide].frames = 0, cost[wide].next = 600, cost[wide].sum = cost[wide].worst = 0;
}

// No cache flush in a frame: C3D_FrameEnd(0) writes back all linear memory before the graphics chip starts. Outside
// of one, which is for tests, that very flush is done here: so its time still counts.
extern u32 __ctru_linear_heap, __ctru_linear_heap_size;
static bool keep_caches;
void video_keep_caches(bool on) { keep_caches = on; }
static void flush_outside(const void *picture_at, u32 bytes) {
    if (in_frame) return;
    if (keep_caches) GSPGPU_FlushDataCache(picture_at, bytes);
    else GSPGPU_FlushDataCache((void *)__ctru_linear_heap, __ctru_linear_heap_size);
}

static u32 convert_ticks, flush_ticks; // of the last upload
void video_upload_ticks(uint32_t *convert, uint32_t *flush) { *convert = convert_ticks, *flush = flush_ticks; }

void video_upload_picture(const AppPicture *p) {
    bool wide = p->width > APP_FB_W;
    if (p->width != picture.width) diag_event(DIAG_E_NOTE, picture.width, p->width, "width of the picture: from, to; 0 = none yet");
    u64 start = svcGetSystemTick(), converted;
    shown ^= 1;
    twice_done = false;
    picture = *p;
    if (p->for_chip) chip_wait(); // for one made outside a frame
    if (p->for_chip && !chip_given_up) {
        if (!wide) picture_gx_edges(chip_classic);
        converted = svcGetSystemTick();
        flush_outside(p->pixels, (u32)(p->stride * p->height) * 2);
        u64 end = svcGetSystemTick();
        LightEvent_Clear(&chip_done);
        picture_gx_start(p->pixels, wide ? &wide_tex[shown] : &tex[shown], wide);
        chip_queued = in_frame, chip_reads = !in_frame;
        flush_ticks = (u32)(end - converted), convert_ticks = (u32)(converted - start);
        log_cost(wide, end - start);
        return;
    }
    if (wide) {
        if (p->colours == APP_RGBX5551) video_order_wide(p->pixels, p->stride, wide_tex[shown].data);
        else video_tile_wide(p->pixels, p->width, p->height, p->stride, wide_tex[shown].data);
        converted = svcGetSystemTick();
    } else {
        if (p->colours == APP_RGBX5551) video_order(p->pixels, p->stride, tex[shown].data);
        else video_tile(p->pixels, tex[shown].data);
        converted = svcGetSystemTick();
    }
    flush_outside(wide ? wide_tex[shown].data : tex[shown].data, wide ? VTEX_WIDE_BYTES : tex[shown].size);
    u64 end = svcGetSystemTick();
    flush_ticks = (u32)(end - converted), convert_ticks = (u32)(converted - start);
    log_cost(wide, end - start);
}

static void draw_part(C3D_Tex *t, float x, float y, float w, float h, float scale) { // the top left w x h of it
    Tex3DS_SubTexture part = {(u16)w, (u16)h, 0.0f, 1.0f, w / t->width, 1.0f - h / t->height};
    if (picture.for_chip) { // its alpha bit means nothing
        C2D_Flush();
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    }
    C2D_DrawImageAt((C2D_Image){t, &part}, x, y, 0.5f, NULL, scale, scale);
    if (picture.for_chip) {
        C2D_Flush();
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    }
}

// Enlarged 1.5 times, two pixels A B become A, (A+B)/2, B in both directions: the
// picture is drawn twice as large without a filter and that at 3/4 with one. The
// middle of every third pixel then lies between A and B, those of the others inside
// A or B. Both steps belong to the same frame.
PicturePlace video_show_picture(PictureSize want) {
    if (!picture.width) return place;
    place = picture_place(&picture, want, &place);
    C3D_Tex *t = picture.width > APP_FB_W ? &wide_tex[shown] : &tex[shown];
    float w = (float)picture.width, h = (float)picture.height;
    GPU_TEXTURE_FILTER_PARAM f = place.enlarged && !twice ? GPU_LINEAR : GPU_NEAREST;
    C3D_TexSetFilter(t, f, f);
    if (!place.enlarged || !twice) {
        draw_part(t, place.drawn.x, place.drawn.y, w, h, place.enlarged ? 1.5f : 1.0f);
        return place;
    }
    if (!twice_done) {
        C2D_SceneBegin(twice);
        draw_part(t, 0, 0, w, h, 2);
        C2D_SceneBegin(top);
        twice_done = true;
    }
    draw_part(&twice_tex, place.drawn.x, place.drawn.y, w * 2, h * 2, 0.75f);
    return place;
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

void text_fit(float x, float y, float scale, u32 colour, float width, const char *s) {
    char cut[160];
    float w = text_width(scale, s), narrow = scale;
    C2D_Text t;
    snprintf(cut, sizeof cut, "%s", s);
    if (w > width) narrow = scale * (width / w > 0.8f ? width / w : 0.8f);
    for (size_t n = strlen(cut); n > 3 && w * narrow / scale > width; w = text_width(scale, cut)) {
        n -= n > 60 ? 4 : 2;
        snprintf(cut + n, 3, "..");
    }
    if (parse(&t, cut)) C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, narrow, scale, colour);
}

float text_width(float scale, const char *s) {
    C2D_Text t;
    float w = 0;
    if (parse(&t, s)) C2D_TextGetDimensions(&t, scale, scale, &w, NULL);
    return w;
}

void box(float x, float y, float w, float h, u32 colour) { C2D_DrawRectSolid(x, y, 0.5f, w, h, colour); }

u32 player_rgba(int slot) {
    const uint8_t *c = name_colour(slot, 0xFF);
    return C2D_Color32(c[0], c[1], c[2], 255);
}

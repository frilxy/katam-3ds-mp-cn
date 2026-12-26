#include "ui_draw.h"
#include "video.h"
#include <stdlib.h>

enum { TAGS = UI_TEX_COUNT, TEXTURES };
#define STEP_BUDGET_US 3000 // reading the art, per picture

static C3D_Tex tex[TEXTURES];
static uint16_t *spare;
static bool ready;
static UiTimes times;

static float since(u64 start) { return (float)(svcGetSystemTick() - start) * (1000000.0f / (float)SYSCLOCK_ARM11); }

void ui_draw_exit(void) {
    ready = false;
    for (int i = 0; i < TEXTURES; i++) {
        if (tex[i].data) C3D_TexDelete(&tex[i]);
        tex[i].data = NULL;
    }
    free(spare);
    spare = NULL;
}

bool ui_draw_init(void) {
    ui_draw_exit();
    spare = malloc(UI_SPARE_BYTES);
    bool ok = spare != NULL;
    for (int i = 0; ok && i < TEXTURES; i++) {
        bool tags = i == TAGS;
        ok = C3D_TexInit(&tex[i], tags ? TAG_TEX_W : ui_tex_w[i], tags ? TAG_TEX_H : ui_tex_h[i], GPU_RGBA5551);
        if (ok) C3D_TexSetFilter(&tex[i], GPU_NEAREST, GPU_NEAREST);
        else tex[i].data = NULL;
    }
    if (!ok) {
        ui_draw_exit();
        return false;
    }
    uint16_t *const texels[UI_TEX_COUNT] = {tex[UI_TEX_TOP].data, tex[UI_TEX_BOTTOM].data, tex[UI_TEX_SPRITES].data};
    for (int i = 0; i < UI_TEX_COUNT; i++) memset(tex[i].data, 0, tex[i].size);
    ui_init(texels, spare);
    tag_init(tex[TAGS].data);
    C3D_TexFlush(&tex[TAGS]);
    times = (UiTimes){0};
    return ready = true;
}

bool ui_draw_art(const uint8_t *rom, size_t rom_size) {
    const MapMemory mem = {.rom = rom, .rom_size = rom_size};
    return ready && ui_art_begin(&mem);
}

bool ui_draw_art_ready(void) { return ready && ui_art_ready(); }

// The GPU is done with the last frame here, so the textures may change.
static void read_art(bool all) {
    u64 start = svcGetSystemTick();
    bool more = !ui_art_ready();
    while (more) {
        u64 one = svcGetSystemTick();
        more = ui_art_step();
        if (!more && !ui_art_ready()) return; // nothing to read
        float us = since(one);
        if (us > times.worst_step_us) times.worst_step_us = us;
        times.steps++;
        if (!more) tag_init(tex[TAGS].data), C3D_TexFlush(&tex[TAGS]); // the letters are others now
        if (!all && since(start) > STEP_BUDGET_US) return;
    }
}

static bool flush(void) {
    uint16_t from[UI_TEX_COUNT], to[UI_TEX_COUNT];
    bool any = false;
    ui_dirty(from, to);
    for (int i = 0; i < UI_TEX_COUNT; i++) {
        if (from[i] >= to[i]) continue;
        u32 row = 2u * ui_tex_w[i], a = from[i] & ~7u, b = (to[i] + 7u) & ~7u; // tiles are 8 rows high
        GSPGPU_FlushDataCache((u8 *)tex[i].data + a * row, (b - a) * row);
        any = true;
    }
    return any;
}

static void draw_quad(const MapQuad *q, int t) {
    float w = tex[t].width, h = tex[t].height;
    Tex3DS_SubTexture part = {q->w, q->h, (float)q->u / w, 1.0f - (float)q->v / h, (float)(q->u + q->w) / w, 1.0f - (float)(q->v + q->h) / h};
    C2D_DrawImageAt((C2D_Image){&tex[t], &part}, q->x, q->y, 0.5f, NULL, q->flip & MAP_FLIP_X ? -1.0f : 1.0f, 1.0f);
}

static void show(bool low, float black) {
    UiList l = ui_list(low);
    if (low) video_bottom(C2D_Color32(0, 0, 0, 255));
    else video_top(C2D_Color32(0, 0, 0, 255));
    for (int i = 0; i < l.count; i++) draw_quad(&l.quads[i], l.quads[i].tex);
    if (black > 0) box(0, 0, low ? 320 : 400, 240, C2D_Color32(0, 0, 0, (u8)(black >= 1 ? 255 : black * 255)));
}

static void count(u64 start) {
    float us = since(start);
    if (us > times.worst_us) times.worst_us = us;
}

int ui_draw(const UiView *v, const MapInput *touch, float black) {
    if (!ready) return UI_NOTHING;
    read_art(v->kind == UI_BLACK);
    u64 start = svcGetSystemTick();
    int tapped = ui_update(v, touch);
    flush();
    show(false, black);
    show(true, black);
    count(start);
    return tapped;
}

int ui_draw_bottom(const UiView *v, const MapInput *touch, bool again, float black) {
    if (!ready) return UI_NOTHING;
    u64 start = svcGetSystemTick();
    int tapped = ui_update(v, touch);
    if (flush() || again) show(true, black);
    count(start);
    return tapped;
}

void ui_draw_tags(const char *const tag[4], const TagHead head[4], PicturePlace place) {
    MapQuad q[TAG_QUADS];
    if (!ready) return;
    if (tag_set(tag)) C3D_TexFlush(&tex[TAGS]);
    if (!place.drawn.w) return; // no picture yet
    int n = tag_layout(head, place.enlarged, place.view, place.seen, q);
    for (int i = 0; i < n; i++) draw_quad(&q[i], TAGS);
}

UiTimes ui_draw_times(void) { return times; }

#include "ui_draw.h"
#include "platform.h"
#include "video.h"
#include <stdlib.h>

enum { TAGS = UI_TEX_COUNT, TEXTURES };
#define PAGE_BUDGET_US 1500 // drawing a page during the game, per picture; the part after that still ends

static C3D_Tex tex[TEXTURES];
static uint16_t *spare;
static bool ready, page_ready, simple_due;
static UiTimes times;

static float since(u64 start) { return (float)(svcGetSystemTick() - start) * (1000000.0f / (float)SYSCLOCK_ARM11); }

static void after_art(bool changed) { // the letters are others now
    if (changed) tag_init(tex[TAGS].data);
}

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
    for (int i = 0; i < UI_TEX_COUNT; i++) memset(tex[i].data, 0, tex[i].size);
    uint16_t *const texels[UI_TEX_COUNT] = {tex[UI_TEX_TOP].data, tex[UI_TEX_BOTTOM].data, tex[UI_TEX_SPRITES].data};
    ui_init(texels, spare);
    times = (UiTimes){0};
    return ready = true;
}

// Only while the picture is black, which needs none of what changes here.
bool ui_draw_art(const uint8_t *rom, size_t rom_size) {
    // With the game's memory too: the map may have begun already, and it reads through the same description.
    const MapMemory mem = {rom, rom_size, (const uint8_t *)0x02000000, (const uint8_t *)0x03000000};
    bool ok = ready && ui_art(&mem);
    if (ok) simple_due = false;
    after_art(ok);
    return ok;
}

void ui_draw_simple(void) { simple_due = true; }

// No cache flush for any texture here: video_end() writes back all linear memory.
static bool any_dirty(void) {
    uint16_t from[UI_TEX_COUNT], to[UI_TEX_COUNT];
    bool any = false;
    ui_dirty(from, to);
    for (int i = 0; i < UI_TEX_COUNT; i++) any |= from[i] < to[i];
    return any;
}

static void draw_quad(const MapQuad *q, C3D_Tex *from) {
    float w = from->width, h = from->height;
    Tex3DS_SubTexture part = {q->w, q->h, (float)q->u / w, 1.0f - (float)q->v / h, (float)(q->u + q->w) / w, 1.0f - (float)(q->v + q->h) / h};
    C2D_DrawImageAt((C2D_Image){from, &part}, q->x, q->y, 0.5f, NULL, q->flip & MAP_FLIP_X ? -1.0f : 1.0f, 1.0f);
}

static void show(bool low, float black) {
    UiList l = ui_list(low);
    if (low) video_bottom(C2D_Color32(0, 0, 0, 255));
    else video_top(C2D_Color32(0, 0, 0, 255));
    for (int i = 0; i < l.count; i++) draw_quad(&l.quads[i], &tex[l.quads[i].tex]);
    if (black > 0) box(0, 0, low ? 320 : 400, 240, C2D_Color32(0, 0, 0, (u8)(black >= 1 ? 255 : black * 255)));
}

static void count_play(u64 start) {
    float us = since(start);
    if (us > times.worst_play_us) times.worst_play_us = us;
}

static void count(u64 start) {
    float us = since(start);
    if (us > times.worst_us) times.worst_us = us;
}

int ui_draw(const UiView *v, const MapInput *touch, float black) {
    if (!ready) return UI_NOTHING;
    u64 start = svcGetSystemTick();
    if (simple_due) after_art(ui_art(NULL)); // only now is the GPU done with the last picture
    simple_due = false;
    int tapped = ui_update(v, touch);
    any_dirty();
    show(false, black);
    show(true, black);
    count(start);
    return tapped;
}

int ui_draw_bottom(const UiView *v, const MapInput *touch, bool again, float black) {
    if (!ready) return UI_NOTHING;
    u64 start = svcGetSystemTick();
    static float was_black;
    if (again && black <= 0 && was_black <= 0) ui_page_opened();
    was_black = black;
    int tapped = ui_update(v, touch);
    while (ui_page_step() && since(start) < PAGE_BUDGET_US) {}
    page_ready = ui_page_ready();
    if (page_ready && (any_dirty() || again)) show(true, black);
    count_play(start);
    return tapped;
}

int ui_draw_over(const UiView *v, const MapInput *touch, bool *shown) {
    *shown = false;
    if (!ready) return UI_NOTHING;
    u64 start = svcGetSystemTick();
    const bool waits = v->ask || v->alert[0] || v->below[0];
    int tapped = ui_update(v, touch);
    while (ui_page_step() && waits && since(start) < PAGE_BUDGET_US) {}
    any_dirty();
    *shown = ui_list(true).count > 0;
    count_play(start);
    return tapped;
}

void ui_draw_over_show(void) {
    UiList l = ui_list(true);
    for (int i = 0; i < l.count; i++) draw_quad(&l.quads[i], &tex[l.quads[i].tex]);
}

bool ui_draw_bottom_ready(void) { return !ready || page_ready; }

void ui_draw_tags(const char *const tag[4], const uint8_t colour[4], const TagHead head[4], PicturePlace place) {
    MapQuad q[TAG_QUADS];
    if (!ready) return;
    tag_set(tag, colour);
    if (!place.drawn.w) return; // no picture yet
    int n = tag_layout(head, place.enlarged, place.view, place.seen, q);
    for (int i = 0; i < n; i++) draw_quad(&q[i], &tex[TAGS]);
}

void ui_draw_waiting(int who, PicturePlace place) {
    MapQuad q[TAG_WAITING_QUADS];
    if (!ready || !place.drawn.w) return;
    int n = tag_waiting(who, place.seen, q);
    for (int i = 0; i < n; i++) draw_quad(&q[i], &tex[TAGS]);
}

UiTimes ui_draw_times(void) { return times; }

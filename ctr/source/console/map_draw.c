#include "map_draw.h"
#include "video.h"

static C3D_Tex tex[MAP_TEX_COUNT];
static const uint16_t tex_w[MAP_TEX_COUNT] = {MAP_BACK_W, MAP_ATLAS_W}, tex_h[MAP_TEX_COUNT] = {MAP_BACK_H, MAP_ATLAS_H};
static bool ready;
static MapTimes times;
static u64 spent;

static float micros(u64 ticks) { return (float)ticks * (1000000.0f / (float)SYSCLOCK_ARM11); }

bool map_draw_init(const uint8_t *rom, size_t rom_size) {
    map_draw_exit();
    for (int i = 0; i < MAP_TEX_COUNT; i++) {
        if (!C3D_TexInit(&tex[i], tex_w[i], tex_h[i], GPU_RGBA5551)) {
            tex[i].data = NULL;
            map_draw_exit();
            return false;
        }
        C3D_TexSetFilter(&tex[i], GPU_NEAREST, GPU_NEAREST);
    }
    MapMemory mem = {rom, rom_size, (const uint8_t *)0x02000000, (const uint8_t *)0x03000000};
    ready = map_init(&mem, tex[MAP_TEX_BACK].data, tex[MAP_TEX_ATLAS].data);
    if (!ready) map_draw_exit();
    return ready;
}

void map_draw_exit(void) {
    ready = false;
    for (int i = 0; i < MAP_TEX_COUNT; i++) {
        if (tex[i].data) C3D_TexDelete(&tex[i]);
        tex[i].data = NULL;
    }
}

void map_draw_reset(void) {
    if (ready) map_reset();
    times = (MapTimes){0};
    spent = 0;
}

static void draw_quad(const MapQuad *q) {
    if (q->tex == MAP_PLAIN) {
        C2D_DrawRectSolid(q->x, q->y, 0.5f, q->w, q->h, q->rgba);
        return;
    }
    float w = tex_w[q->tex], h = tex_h[q->tex];
    Tex3DS_SubTexture part = {q->w, q->h, (float)q->u / w, 1.0f - (float)q->v / h, (float)(q->u + q->w) / w, 1.0f - (float)(q->v + q->h) / h};
    C2D_DrawImageAt((C2D_Image){&tex[q->tex], &part}, q->x, q->y, 0.5f, NULL, q->flip & MAP_FLIP_X ? -1.0f : 1.0f, q->flip & MAP_FLIP_Y ? -1.0f : 1.0f);
}

bool map_draw(const MapInput *touch, const MapPlayers *players, bool again) {
    if (!ready) return false;
    u64 start = svcGetSystemTick();
    bool change = map_update(touch, players);
    float update = micros(svcGetSystemTick() - start);
    if (change || again) {
        MapDrawList l = map_draw_list();
        for (int i = 0; i < MAP_TEX_COUNT; i++) {
            u32 row = 2u * tex_w[i];
            if (l.from[i] < l.to[i]) GSPGPU_FlushDataCache((u8 *)tex[i].data + l.from[i] * row, (l.to[i] - l.from[i]) * row);
        }
        video_bottom(C2D_Color32(255, 255, 255, 255));
        for (int i = 0; i < l.count; i++) draw_quad(&l.quads[i]);
        times.redraws++;
    }
    u64 took = svcGetSystemTick() - start;
    float us = micros(took);
    spent += took;
    times.frames++;
    times.over_1ms += us > 1000;
    if (us > times.worst_us) times.worst_us = us;
    if (update > times.worst_update_us) times.worst_update_us = update;
    if (us - update > times.worst_draw_us) times.worst_draw_us = us - update;
    times.average_us = micros(spent) / (float)times.frames;
    return true;
}

MapTimes map_draw_times(void) { return times; }

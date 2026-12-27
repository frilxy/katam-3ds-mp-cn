// Shows the map on the bottom screen and reads the screen back: every pixel must be what
// map_view.h draws from the same list and textures. Result: 3ds/katam/map_test.txt
// Reads 3ds/katam/katam.gba and 3ds/katam/map_state.bin (made by map_states.js).
#include "../source/console/map_draw.c"
#include "../source/map/map_int.h"
#include "map_view.h"
#include "diag.h"
#include <sys/stat.h>

#define DIR "sdmc:/3ds/katam/"

void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) { (void)e, (void)a, (void)b, (void)text; } // video.c reports there

static u8 *load(const char *name, size_t *size) {
    FILE *f = fopen(name, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    u8 *p = malloc(*size);
    if (p && fread(p, 1, *size, f) != *size) p = NULL;
    fclose(f);
    return p;
}

static u8 screens[2][320 * 240 * 3];
static int grab(void) { // both buffers, because it is not known here which one is on display
    int n = 0;
    for (int i = 0; i < 2; i++) {
        const u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        GSPGPU_InvalidateDataCache(fb, sizeof screens[0]);
        memcpy(screens[n++], fb, sizeof screens[0]);
        gfxScreenSwapBuffers(GFX_BOTTOM, false);
    }
    return n;
}

static u32 wrong(const Picture *p, const u8 *fb, int *worst) {
    u32 bad = 0;
    for (int x = 0; x < 320; x++)
        for (int y = 0; y < 240; y++)
            for (int c = 0; c < 3; c++) {
                int d = abs(fb[(x * 240 + 239 - y) * 3 + 2 - c] - p->px[y][x][c]);
                if (d <= 4 && d > *worst) *worst = d;
                if (d > 4) { // 32 levels are 8 apart
                    bad++;
                    break;
                }
            }
    return bad;
}

int main(void) {
    static char said[1600];
    static Picture want;
    static const struct { int frames, x, y; const char *what; } act[] = {
        {120, 0, 0, "area"},          {4, 248, 220, ""}, {60, 0, 0, "small scale"}, {4, 248, 220, ""},
        {30, 160, 120, ""},           {60, 0, 0, "room chosen"}, {4, 300, 10, ""}, {60, 0, 0, "next area"},
        {4, 200, 220, ""},            {60, 0, 0, "world"}, {4, 300, 220, ""},       {90, 0, 0, "back"}};
    size_t rom_size = 0, ram_size = 0;
    int n = 0, failed = 0;
    if (!video_init()) return 1;
    osSetSpeedupEnable(true);
    u8 *rom = load(DIR "katam.gba", &rom_size), *ram = load(DIR "map_state.bin", &ram_size);
    u32 linear = linearSpaceFree();
    if (!rom || ram_size != 0x48000 || !map_draw_init(rom, rom_size)) {
        n += snprintf(said, sizeof said, "FAILED: no ROM, no state or no memory\n");
        failed = 1;
    } else {
        rom_use(&(MapMemory){rom, rom_size, ram, ram + 0x40000});
        map_draw_reset();
        MapPlayers who = {.people = 7, .tag = {"Kirby", "Mr. Yellow_9", "gjpqy-Lime"}};
        n += snprintf(said, sizeof said, "linear memory %lu bytes\n", linear - linearSpaceFree());
        for (unsigned k = 0; k < sizeof act / sizeof *act; k++) {
            for (int i = 0; i < act[k].frames; i++) {
                MapInput in = {act[k].x != 0, (s16)act[k].x, (s16)act[k].y};
                video_begin(), video_top(NAVY);
                map_draw(&in, &who, false);
                video_end();
                gspWaitForVBlank();
            }
            if (!act[k].what[0]) continue;
            // The last change stays as it is: textures and list of that frame are still there.
            gspWaitForVBlank(), gspWaitForVBlank();
            memcpy(view_back, tex[MAP_TEX_BACK].data, sizeof view_back);
            memcpy(view_atlas, tex[MAP_TEX_ATLAS].data, sizeof view_atlas);
            video_begin(), video_bottom(C2D_Color32(255, 255, 255, 255));
            MapDrawList l = map_draw_list();
            for (int i = 0; i < l.count; i++) draw_quad(&l.quads[i]);
            video_end();
            gspWaitForVBlank(), gspWaitForVBlank();
            memset(&want, 255, sizeof want);
            view_draw(&want, &l, NULL);
            int worst = 0, shown = 0, seen = grab();
            u32 bad = 320 * 240;
            for (int i = 0; i < seen; i++) {
                u32 b = wrong(&want, screens[i], &worst);
                if (b < bad) bad = b, shown = i;
            }
            u32 sum = 2166136261u; // of the screen itself: two builds that show the same say the same
            for (u32 i = 0; i < sizeof screens[0]; i++) sum = (sum ^ screens[shown][i]) * 16777619u;
            failed |= bad > 0;
            n += snprintf(said + n, sizeof said - (size_t)n, "%s: %d quads, %lu wrong pixels, worst accepted difference %d, screen %08lx\n", act[k].what, l.count, bad, worst, sum);
        }
        MapTimes t = map_draw_times();
        s64 v = 0;
        bool emulator = R_SUCCEEDED(svcGetSystemInfo(&v, 0x20000, 0)) && v != 0;
        n += snprintf(said + n, sizeof said - (size_t)n, "%s%lu frames, %lu redrawn: %.0f us on average, %.0f at worst (update %.0f, drawing %.0f), %lu over 1 ms\n",
                      emulator ? "EMULATOR, times mean nothing: " : "", t.frames, t.redraws, t.average_us, t.worst_us, t.worst_update_us, t.worst_draw_us, t.over_1ms);
    }
    snprintf(said + n, sizeof said - (size_t)n, "%s\nEND\n", failed ? "FAILED" : "passed");
    FILE *f = fopen(DIR "map_test.txt", "w");
    if (f) fputs(said, f), fclose(f);
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        video_begin(), video_top(NAVY), text_wrap(10, 10, 0.4f, WHITE, 380, said);
        video_end();
        gspWaitForVBlank();
    }
    map_draw_exit();
    video_exit();
    return 0;
}

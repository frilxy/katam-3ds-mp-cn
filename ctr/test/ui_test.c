// Draws every menu screen on the host. ui_test <rom or -> <directory for pictures>
// or nametags over a game picture: ui_test <rom or -> <in.ppm> <out.ppm> left top x y x y x y x y <0, 1 = small, 2 = a long name>
#include "../source/ui/ui_menu.h"
#include "../source/ui/ui_tag.h"
#include "../source/ui/ui_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 400, H = 484 };
static uint8_t page[H][W][3];
static uint16_t *texel[UI_TEX_COUNT], *spare;
static unsigned errors;

static uint16_t read(int t, int u, int v) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return texel[t][(v / 8 * (ui_tex_w[t] / 8) + u / 8) * 64 + z[u & 7] + 2 * z[v & 7]];
}

static void show(bool bottom) {
    UiList l = ui_list(bottom);
    int left = bottom ? 40 : 0, top = bottom ? 244 : 0, w = bottom ? 320 : 400;
    for (int i = 0; i < l.count; i++) {
        const UiQuad *q = &l.quads[i];
        if (q->u + q->w > ui_tex_w[q->tex] || q->v + q->h > ui_tex_h[q->tex]) errors++;
        for (int y = 0; y < q->h; y++)
            for (int x = 0; x < q->w; x++) {
                uint16_t c = read(q->tex, q->u + (q->flip & MAP_FLIP_X ? q->w - 1 - x : x), q->v + y);
                int sx = q->x + x, sy = q->y + y;
                if (!(c & 1) || sx < 0 || sx >= w || sy < 0 || sy >= 240) continue;
                for (int k = 0; k < 3; k++) page[top + sy][left + sx][k] = (uint8_t)((c >> (11 - 5 * k) & 31) * 255 / 31);
            }
    }
}

static void save(const char *dir, const char *name) {
    char file[512];
    snprintf(file, sizeof file, "%s/%s.ppm", dir, name);
    memset(page, 48, sizeof page);
    show(false), show(true);
    FILE *f = fopen(file, "wb");
    if (!f) exit(1);
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(page, 1, sizeof page, f);
    fclose(f);
}

static uint16_t tag_texel(const uint16_t *tex, int u, int v) {
    static const uint8_t z[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return tex[(v / 8 * (TAG_TEX_W / 8) + u / 8) * 64 + z[u & 7] + 2 * z[v & 7]];
}
static unsigned open_edge;

// Nametags over a picture of the game, as large as the top screen shows it.
static int tags(char **arg) {
    static uint16_t tex[TAG_TEX_W * TAG_TEX_H];
    static uint8_t in[W * 240 * 3];
    static const char *const name[] = {"Ann", "Mr. Yellow_9", "gjpqy-Lime", "Lime.Kirby"}, *const wide[] = {"Ann", "Mr. Yellow_9", "WWWWWWWWWWWW", "Lime.Kirby"};
    int w = 0, h = 0, mode = atoi(arg[14]);
    FILE *f = fopen(arg[2], "rb");
    if (!f || fscanf(f, "P6 %d %d 255", &w, &h) != 2 || w > W || h > 240 || fgetc(f) == EOF || !fread(in, 1, sizeof in, f)) return 1;
    fclose(f);
    AppPicture p = {.width = (uint16_t)w, .height = (uint16_t)h, .left = (int16_t)atoi(arg[4]), .top = (int16_t)atoi(arg[5]),
                    .reason = w > 240 ? APP_WIDE_OK : APP_WIDE_ROOM};
    const PicturePlace none = {0}, at = picture_place(&p, mode == 1 ? PICTURE_SMALL : PICTURE_WIDE, &none);
    float scale = at.enlarged ? 1.5f : 1.0f;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < W; x++) {
            int u = (int)(((float)x + 0.5f - at.drawn.x) / scale), v = (int)(((float)y + 0.5f - at.drawn.y) / scale);
            bool on = (float)x >= at.drawn.x && (float)y >= at.drawn.y && u < w && v < h;
            for (int k = 0; k < 3; k++) page[y][x][k] = on ? in[(v * w + u) * 3 + k] : 0;
        }
    tag_init(tex);
    tag_set(mode == 2 ? wide : name);
    // The edge is dark, and complete: a letter never touches the picture behind it.
    for (int slot = 0; slot < 4; slot++) {
        TagHead one[4] = {{0}};
        MapQuad q[TAG_QUADS];
        one[slot] = (TagHead){120, 80, true};
        for (int large = 0; large < 2; large++) {
            int n = tag_layout(one, large, at.view, at.seen, q);
            for (int i = 0; i < n; i++)
                for (int y = 0; y < q[i].h; y++)
                    for (int x = 0; x < q[i].w; x++) {
                        uint16_t c = tag_texel(tex, q[i].u + x, q[i].v + y);
                        if (!(c & 1) || c >> 11 < 8) continue; // nothing, or edge
                        if (i == 0) continue; // the pointer lies half under its tag
                        for (int k = 0; k < 9; k++) {
                            int nx = x + k % 3 - 1, ny = y + k / 3 - 1;
                            if (nx < 0 || ny < 0 || nx >= q[i].w || ny >= q[i].h || !(tag_texel(tex, q[i].u + nx, q[i].v + ny) & 1)) open_edge++;
                        }
                    }
        }
    }
    TagHead head[4];
    for (int s = 0; s < 4; s++) head[s] = (TagHead){atoi(arg[6 + 2 * s]), atoi(arg[7 + 2 * s]), true};
    {
        MapQuad q[TAG_QUADS];
        int n = 0;
        for (int i = 0; i < 40; i++) n = tag_layout(head, at.enlarged, at.view, at.seen, q);
        for (int i = 0; i < n; i++)
            for (int y = 0; y < q[i].h; y++)
                for (int x = 0; x < q[i].w; x++) {
                    int sx = q[i].x + x, sy = q[i].y + y;
                    uint16_t c = tag_texel(tex, q[i].u + x, q[i].v + y);
                    if (sx < 0 || sy < 0 || sx >= W || sy >= 240) errors++;
                    else if (c & 1)
                        for (int k = 0; k < 3; k++) page[sy][sx][k] = (uint8_t)((c >> (11 - 5 * k) & 31) * 255 / 31);
                }
    }
    f = fopen(arg[3], "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%d 240\n255\n", W);
    fwrite(page, 1, W * 240 * 3, f);
    fclose(f);
    printf("%u tag pixels off the screen, %u without an edge\n", errors, open_edge);
    return errors || open_edge;
}

static UiView view;
static void run(int frames) {
    static const MapInput none;
    while (frames--) ui_update(&view, &none);
}

static unsigned checks, wrong;
static void expect(bool ok, const char *what) {
    checks++;
    if (!ok) wrong++, printf("FAIL %s\n", what);
}

static int tap(int x, int y, int to_x, int to_y) {
    MapInput in = {0};
    ui_update(&view, &in);
    in.down = true, in.x = (int16_t)x, in.y = (int16_t)y;
    int got = ui_update(&view, &in);
    in.x = (int16_t)to_x, in.y = (int16_t)to_y;
    if (got == UI_NOTHING) got = ui_update(&view, &in);
    in.down = false;
    return got == UI_NOTHING ? ui_update(&view, &in) : -2; // it must not count before the finger is up
}

// Every point of the screen: what is tapped there is one connected choice, large enough for a finger.
static void check_touch(const char *name) {
    int least_x[32], least_y[32], most_x[32], most_y[32], hits[32] = {0};
    for (int y = 0; y < 240; y += 2)
        for (int x = 0; x < 320; x += 2) {
            int t = tap(x, y, x, y);
            if (t == UI_NOTHING) continue;
            if (t < 0 || t >= 32) { expect(false, name); return; }
            if (!hits[t]++) least_x[t] = most_x[t] = x, least_y[t] = most_y[t] = y;
            least_x[t] = x < least_x[t] ? x : least_x[t], most_x[t] = x > most_x[t] ? x : most_x[t];
            most_y[t] = y;
        }
    for (int i = 0; i < view.rows; i++) expect(hits[UI_ROW + i] > 0, name);
    for (int i = 0; i < UI_BUTTONS; i++) expect((hits[UI_BUTTON + i] > 0) == (view.button[i].label[0] && !view.button[i].dim), name);
    for (int t = 0; t < 32; t++) {
        if (!hits[t]) continue;
        int w = most_x[t] - least_x[t] + 2, h = most_y[t] - least_y[t] + 2, mx = least_x[t] + w / 2, my = least_y[t] + h / 2;
        expect(w >= 100 && h >= 32 && hits[t] == w / 2 * (h / 2), name);
        expect(least_x[t] >= 8 && least_y[t] >= 8 && most_x[t] < 312 && most_y[t] < 232, name);
        expect(tap(mx, my, 1, 1) == UI_NOTHING && tap(1, 1, mx, my) == UI_NOTHING, name); // slid off, slid on
    }
}

int main(int n, char **arg) {
    static uint8_t rom[16 << 20];
    if (n < 3) return 1;
    MapMemory mem = {.rom = rom};
    FILE *f = fopen(arg[1], "rb");
    if (f) mem.rom_size = fread(rom, 1, sizeof rom, f), fclose(f);
    for (int i = 0; i < UI_TEX_COUNT; i++) texel[i] = calloc(2, (size_t)(ui_tex_w[i] * ui_tex_h[i]));
    spare = malloc(UI_SPARE_BYTES);
    ui_init(texel, spare);
    int steps = 0;
    if (f && !ui_art_begin(&mem)) return 1;
    while (ui_art_step()) steps++;
    if (n == 15) return tags(arg);
    printf("art from the ROM: %d, %d steps\n", ui_art_ready(), steps);

    Config cfg;
    config_defaults(&cfg);
    strcpy(cfg.tag, "Ann"), strcpy(cfg.server, "203.0.113.5:27885"), cfg.mac_link = true;
    NifLobby lobby = {.player = {{true, "Ann", 17}, {true, "Mr. Yellow_9", 124}, {false, "", -1}, {false, "", -1}}, .leader_slot = 0};
    UiState s = {&cfg, &lobby, NIF_LOBBY, -1, false, "Connected to the computer.", "Version 5, build 1A2B3C4D", NULL};
    Menu m;
    menu_init(&m);
    run(300);
#define SHOT(name) ui_from_menu(&view, &m, &s), run(20), save(arg[2], name), check_touch(name)
    SHOT("01_main");
    m.screen = SCR_ONLINE; SHOT("02_multiplayer");
    m.screen = SCR_CONNECTING; SHOT("03_connecting");
    m.screen = SCR_LOBBY; lobby.can_start = true; SHOT("04_lobby_host");
    lobby = (NifLobby){.player = {{true, "Ann", 17}, {true, "Mr. Yellow_9", 124}, {true, "gjpqy-Lime", 31}, {true, "WWWWWWWWWWWW", 1188}}, .local_slot = 1};
    SHOT("05_lobby_guest");
    s.net = NIF_STARTING, lobby.start_percent = 64; SHOT("06_sharing");
    s.net = NIF_LOBBY;
    m.screen = SCR_SETTINGS; m.cursor = 1; SHOT("07_settings");
    m.screen = SCR_LINK; m.cursor = 0; SHOT("08_link");
    s.number = 482913, s.number_early = true; SHOT("09b_number_early"); s.number_early = false; SHOT("09_number");
    s.number = -1; m.screen = SCR_FORGET; SHOT("10_forget");
    menu_message(&m, SCR_ONLINE, "The server is full: four players are in the game already."); SHOT("11_notice");
    menu_init(&m); m.cursor = 2; s.alert = "The settings could not be saved. Check that the SD card is not full or locked."; SHOT("12_alert"); s.alert = NULL;
    ui_page(&view, "Speed test", "Step 3 of 6: playing back 12 frames", NULL, "Cancel"); view.icon = UI_ICON_SETTINGS; view.progress = 47; run(20); save(arg[2], "13_speedtest");
    ui_page(&view, "Speed test", "PASS, 8 frames back fit, target is 12\nWide view: PASS, 8 frames back fit\nClock: 804 MHz, L2 cache on\nMemory map: good\n\nEverything is in /3ds/katam/speedtest.txt", "Back", NULL); view.icon = UI_ICON_SETTINGS; run(20); save(arg[2], "14_speedresult");
    ui_page(&view, "ROM problem", "No ROM found. Copy your own USA version to the SD card, as\n/3ds/katam/katam.gba", "Try again", NULL); run(20); save(arg[2], "15_rom_missing");
    lobby.player[3].present = false;
    ui_leave(&view, &lobby);
    expect(view.player[3].cpu && !view.player[0].cpu, "an empty slot is a CPU in play");
    ui_players(&view, &lobby, 0, 31, NULL, NULL, NULL);
    expect(view.player[3].cpu && !view.player[0].cpu, "an empty slot is a CPU in play");
    m.screen = SCR_LOBBY;
    ui_from_menu(&view, &m, &s);
    expect(!view.player[3].cpu, "an empty slot waits in the lobby");
    lobby.player[3].present = true;
    ui_leave(&view, &lobby); run(20); save(arg[2], "16_leave"); check_touch("leave");
    ui_leave(&view, NULL); run(20); save(arg[2], "19_leave_single"); check_touch("leave alone");
    lobby.player[2].present = false;
    static const char hints[] = "X: picture (Wide)\nZL + ZR + START + SELECT: log";
    ui_players(&view, &lobby, 4, 31, NULL, hints, NULL); run(20); save(arg[2], "17_play"); check_touch("play");
    ui_players(&view, &lobby, 4, 31, "Saving...", hints, "Mr. Yellow_9 has left the game. The CPU plays that Kirby now."); run(20); save(arg[2], "20_play_alert"); check_touch("play");
    ui_players(&view, NULL, 0, -1, NULL, hints, NULL); run(20); save(arg[2], "21_play_single");
    menu_init(&m);
    m.screen = SCR_CONTINUE;
    strcpy(m.choice[0].label, "GROUP GAME"), strcpy(m.choice[0].value, "+12 min"), strcpy(m.choice[1].label, "OWN GAME");
    strcpy(m.choice_text, "Which game do you want to continue?\n\nThe game with Ann and Mr. Yellow_9.\nIt is 12 minutes further than your own.");
    SHOT("22_continue");
    ui_black(&view, 2); run(20); save(arg[2], "18_loading");
    printf("%u quads leave their texture\n", errors);
    // Drawn in parts it must look like drawn at once.
    static uint16_t part[512 * 256];
    for (int round = 0; round < 60; round++) {
        lobby.player[round % 4].present = round % 7 < 5;
        lobby.player[(round + 1) % 4].ping_ms = round * 37 % 300;
        if (round % 11 == 10) ui_leave(&view, &lobby);
        else ui_players(&view, &lobby, (uint8_t)(round % 16), round * 11, round % 6 ? NULL : "Saved", round % 9 < 6 ? hints : NULL, round % 8 ? NULL : "A problem.");
        MapInput in = {.down = round % 3 == 1, .x = 60, .y = 210};
        ui_update(&view, &in);
        memcpy(part, texel[UI_TEX_BOTTOM], sizeof part);
        if (in.down) continue;
        UiView v = view, black;
        ui_black(&black, 0);
        ui_update(&black, &in);
        ui_update(&v, &in);
        expect(!memcmp(part, texel[UI_TEX_BOTTOM], sizeof part), "drawn in parts");
    }
    // Hidden until complete: the old picture stays while the art is read, and a tap still works.
    if (f) {
        ui_init(texel, spare);
        menu_init(&m);
        s.number = -1;
        ui_from_menu(&view, &m, &s);
        run(1);
        memcpy(part, texel[UI_TEX_TOP], sizeof part);
        ui_art_begin(&mem);
        for (bool more = true; more;) {
            m.cursor = (m.cursor + 1) % 3;
            ui_from_menu(&view, &m, &s);
            run(1);
            expect(!memcmp(part, texel[UI_TEX_TOP], sizeof part), "picture stays while reading");
            expect(tap(60, 60, 60, 60) == UI_ROW, "tap while reading");
            more = ui_art_step();
        }
        run(1);
        expect(ui_art_ready() && memcmp(part, texel[UI_TEX_TOP], sizeof part), "new picture after reading");
    }

    // A tap on a row acts like the pad: cursor there, then A.
    menu_init(&m);
    ui_from_menu(&view, &m, &s);
    expect(ui_keys(&view, UI_ROW + 2, &m) == MK_A && m.cursor == 2, "row to keys");
    expect(ui_keys(&view, UI_BUTTON, &m) == MK_START && ui_keys(&view, UI_NOTHING, &m) == 0, "button to keys");
    s.number = 7, s.number_early = true;
    ui_from_menu(&view, &m, &s);
    run(2);
    expect(tap(80, 210, 80, 210) == UI_NOTHING && tap(240, 210, 240, 210) == UI_NOTHING, "number: no answer too early");
    s.number_early = false;
    ui_from_menu(&view, &m, &s);
    run(2);
    expect(ui_keys(&view, tap(80, 210, 80, 210), &m) == MK_A && ui_keys(&view, tap(240, 210, 240, 210), &m) == MK_B, "number: answers");
    printf("%u checks, %u wrong\n", checks, wrong);
    return errors || wrong;
}

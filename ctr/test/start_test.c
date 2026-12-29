// The waiting for the ROM and the start of a session: the functions themselves, cut out of source/console/main.c
// (see `hosttest` in the Makefile), with a clock, a card, a network and a player made up here.
#include "../source/fade.h"
#include "../source/menu.h"
#include "../source/net_if.h"
#include "../source/netaddr.h"
#include "../source/roms.h"
#include "../source/romread.h"
#include "../source/ui/ui.h"
#include "../source/ui/ui_menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
enum { KEY_B = 2, KEY_START = 8, NET_FOR_SESSION = 1, NET_FOR_LINK = 2 };
#define BUILD_ID {0}
#define OLD_ROLLBACK 8
#define OLD_TOLD 4
#define diag_event(...) ((void)0)
#define diag_timer_start(t) ((void)0)
#define diag_timer_stop(t) ((void)0)

// What happens and when, in pictures; -1 = never.
static struct { int art, all, home, b, start; bool bad, skips_art; } plan;
static int now, checks, wrong, sessions, art_from_rom, simple, blacks;
static bool resumed, busy, is_slow;
static int free_at, scans, scan_at, scan_stops, link_waits;
static const char *scan_fails;
static NifConnect asked;
static uint8_t limit, my_colour = 9, wished;
static NifState net;
static unsigned network;

static Menu menu;
static Config cfg;
static Fade menu_fade;
static struct { int header_age; struct { bool again; } map; } g;
static const uint8_t *rom;
static size_t rom_size;
static uint8_t rom_sha1[20], bytes[4];
static enum { ROM_LOADING, ROM_READY, ROM_BAD } rom_at;
static bool have_look, music_due, link_ending, net_closing, near_on;
static u64 net_closing_since;

static u64 platform_ms(void) { return (u64)now * 17; }
static bool platform_resumed(void) { bool v = resumed; resumed = false; return v; }
static void platform_set_online(bool a) { (void)a; }
static bool network_used(unsigned who) { return network & who; }
static const char *network_up(unsigned who) { network |= who; return NULL; }
static void network_down(unsigned who) { network &= ~who; }
bool nif_connect(const NifConnect *c, uint64_t t) { (void)t; net = NIF_CONNECTING, sessions++, wished = NIF_OWN_COLOUR, limit = c->max_rollback, asked = *c; return true; }
void nif_set_colour(uint8_t c) { wished = c; }
void nif_leave(void) { net = NIF_OFF; }
bool nif_closing(void) { return now < free_at; } // of the wireless hardware
static bool link_out_of_the_way(u32 ms) { if (ms) link_waits++; return !(network &= ~NET_FOR_LINK); }
static bool update_out_of_the_way(u32 ms) { (void)ms; return true; } // the check for a newer version: not part of this
const char *nif_scan_start(const uint8_t r[20], const uint8_t b[16]) { (void)r, (void)b; scans++, scan_at = now; return scan_fails; }
void nif_scan_stop(void) { scan_stops++; }
int nif_scan_list(NifNear out[NIF_NEAR_MAX]) { out[0] = (NifNear){7, "Ann", 1, NIF_NEAR_FITS}; return 1; }
void nif_poll(uint64_t t) { (void)t; }
NifState nif_state(void) { return net; }
const char *nif_notice(void) { return NULL; }
static void notice(const char *s) { (void)s; }
static void restart_timing(void) {}
static void video_forget_refreshes(void) {}
static bool slow(void) { return is_slow; }
static void start_step(const char *s) { (void)s; }
static void menu_fade_out(void) {}
static void menu_music_start(const uint8_t *r, size_t n) { (void)r, (void)n; }
static void show_black(int busy_) { (void)busy_; blacks++; }
static void input_scan(void) {}
static u32 input_down(void) { return (now == plan.b ? KEY_B : 0) | (now == plan.start ? KEY_START : 0); }
static void ui_draw_simple(void) { simple++; }
static bool ui_draw_art(const uint8_t *r, size_t n) { art_from_rom += r == rom && n == rom_size; return r != NULL; }

RomStage romload_stage(void) { return !busy ? ROM_AT_ALL : now >= plan.art && !plan.skips_art ? ROM_AT_SOUND : (RomStage)0; }
const uint8_t *romload_data(void) { return bytes; }
size_t romload_size(void) { return sizeof bytes; }
bool romload_other(void) { return plan.bad; }
static bool romload_busy(void) { return busy = busy && now < plan.all; }
static const void *romload_result(void) { return NULL; }
static void rom_finish(const void *l) {
    (void)l;
    rom_at = plan.bad ? ROM_BAD : ROM_READY;
    if (!plan.bad) rom = bytes, rom_size = sizeof bytes;
}

static void net_poll(void);
static bool wait_picture(void) {
    now++;
    if (now == plan.home) resumed = true;
    net_poll();
    return now < 1000;
}

static void saves_wanted(void) {}
#include "start_parts.h"

static void expect(bool ok, const char *what) {
    checks++;
    if (!ok) wrong++, printf("FAIL %s\n", what);
}

static void begin(int art, int all) {
    memset(&plan, -1, sizeof plan);
    plan.art = art, plan.all = all, plan.bad = plan.skips_art = false;
    now = sessions = art_from_rom = simple = blacks = 0;
    resumed = link_ending = net_closing = have_look = near_on = false;
    free_at = scans = scan_at = scan_stops = link_waits = 0, scan_fails = NULL, net_closing_since = 0;
    busy = music_due = true;
    net = NIF_OFF, network = 0, rom = NULL, rom_size = 0, rom_at = ROM_LOADING;
    menu_init(&menu);
    config_defaults(&cfg);
    strcpy(cfg.server, "127.0.0.1");
    menu.screen = SCR_CONNECTING;
}
static bool joined(void) { // and still after the next round of run()
    came_back();
    return sessions == 1 && net == NIF_CONNECTING && network_used(NET_FOR_SESSION) && menu.screen == SCR_CONNECTING;
}

int main(void) {
    begin(0, 0), busy = false, rom_at = ROM_READY;
    join();
    expect(joined() && !limit && wished == my_colour, "join");
    resumed = true, came_back();
    expect(net == NIF_OFF && !network_used(NET_FOR_SESSION), "sleep during a session ends it");

    begin(0, 0), busy = false, rom_at = ROM_READY, is_slow = true;
    join();
    expect(joined() && limit == OLD_ROLLBACK && asked.told_rollback == OLD_TOLD, "a slow console goes back less far, and tells the others even less");
    is_slow = false;

    begin(0, 0), busy = false, rom_at = ROM_READY, resumed = true;
    join();
    expect(joined(), "join after the keyboard");

    begin(5, 100), plan.home = 50, network = NET_FOR_LINK;
    join();
    expect(joined() && now == 100, "join, HOME while waiting for the ROM");
    expect(link_ending, "the debug link starts anew after HOME");
    resumed = true, came_back();
    expect(net == NIF_OFF, "sleep later ends that session too");

    begin(5, 100), plan.b = 40;
    join();
    expect(!sessions && now == 40 && menu.screen == SCR_ONLINE && rom_at == ROM_LOADING, "B ends the waiting");
    menu.screen = SCR_CONNECTING, plan.b = -1;
    join();
    expect(joined() && now == 100, "join again after B");

    begin(5, 100), plan.bad = true;
    join();
    expect(!sessions && menu.screen == SCR_ONLINE && rom_at == ROM_BAD, "no session with a wrong ROM");

    // Games nearby: the list begins with the whole ROM, and never beside a session that is still closing.
    begin(5, 100), menu.screen = SCR_NEAR, menu.nears = 3;
    near_step();
    expect(!scans && menu.nears == -1, "no search without the ROM's checksum");
    busy = false, rom_at = ROM_READY, net_closing = true, free_at = 6, network = NET_FOR_LINK;
    for (int i = 0; i < 10; i++) near_step(), wait_picture();
    expect(scans == 1 && scan_at == 6 && near_on && menu.nears == 1 && !network, "the search waits for the session before it");
    menu.screen = SCR_CONNECTING, menu.way = NIF_LOCAL_JOIN, menu.near_id = 7;
    near_step();
    join();
    expect(sessions == 1 && asked.way == NIF_LOCAL_JOIN && asked.near_id == 7 && !network && scan_stops == 1 && !near_on, "into a game nearby, without sockets");
    menu_game_over(&menu, true, NULL), net = NIF_OFF;
    near_step();
    expect(menu.screen == SCR_NEAR && scans == 2, "back to the list");
    resumed = true, came_back(), free_at = now + 5;
    near_step();
    expect(!near_on && net_closing && scan_stops == 2, "HOME ends the search");
    for (int i = 0; i < 10; i++) near_step(), wait_picture();
    expect(scans == 3 && near_on, "and it begins again");
    menu.screen = SCR_LOCAL, free_at = now + 5;
    near_step();
    expect(!near_on && net_closing && scan_stops == 3, "Back ends it");
    scan_fails = "Wireless is off.", free_at = 0, wait_picture(), menu.screen = SCR_NEAR;
    near_step();
    expect(!near_on && menu.screen == SCR_MESSAGE && menu.back_to == SCR_LOCAL && !strcmp(menu.message, scan_fails), "a search that cannot begin");
    begin(0, 0), busy = false, rom_at = ROM_READY, menu.way = NIF_LOCAL_HOST;
    join();
    expect(sessions == 1 && asked.way == NIF_LOCAL_HOST && !network && link_waits == 1, "a game of its own");

    begin(8, 100);
    expect(look_wait() && now == 8 && have_look && !simple && !art_from_rom, "the look comes with the first part");
    begin(8, 30), plan.skips_art = true;
    expect(look_wait() && now == 31 && have_look && !simple && art_from_rom == 1, "the look comes from the whole ROM");
    begin(8, 100), plan.start = 4;
    expect(!look_wait() && now == 4, "START in black quits");

    static const char *const error[] = {
        "ROM and save 0x08000000+0x1010000: svcControlMemory failed E0A01BF5 (12345 KB free).",
        "Palette 0x05000000: already in use (block 0x05000000+0x1000 state 5). A Luma plugin may be loaded. ",
        "Palette 0x05000000: mapped nothing (not supported here). ", "Save area: no heap left for 16384 KB. ",
        "Sprite memory 0x07000000: mapped, but does not read back what was written.",
        "Luma3DS was not found. The low GBA addresses need its system calls.", "Wrong contents in Sprite memory", ""};
    static uint16_t top[512 * 256], low[512 * 256], sprites[512 * 512], spare[UI_SPARE_BYTES / 2];
    uint16_t *const texels[UI_TEX_COUNT] = {top, low, sprites};
    extern char ui_misfit[];
    ui_init(texels, spare);
    ui_art(NULL);
    for (size_t i = 0; i < sizeof error / sizeof *error; i++) {
        char text[256];
        UiView v;
        memory_message(error[i], text, sizeof text);
        ui_page(&v, "Startup problem", text, NULL, "Quit");
        ui_misfit[0] = 0;
        ui_update(&v, &(MapInput){0});
        expect(!strcmp(v.text, text) && strlen(text) < sizeof text - 1 && !ui_misfit[0], text);
    }
    printf("start_test: %d checks, %d wrong\n", checks, wrong);
    return wrong != 0;
}

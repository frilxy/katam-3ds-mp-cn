// The console shell: start-up checks, the menus and the frame loop.
#include "../app.h"
#include "../combo.h"
#include "../config.h"
#include "../fade.h"
#include "../files.h"
#include "../keys.h"
#include "../link_if.h"
#include "../menu.h"
#include "../net_if.h"
#include "../pacing.h"
#include "../roms.h"
#include "../savetrack.h"
#include "../sha1.h"
#include "build_id.h"
#include "diag.h"
#include "gamemem.h"
#include "input.h"
#include "log_draw.h"
#include "map_draw.h"
#include "menu_music.h"
#include "old3ds.h"
#include "platform.h"
#include "romload.h"
#include "screens.h"
#include "sound.h"
#include "speedtest_ctr.h"
#include "ui_draw.h"
#include "video.h"
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

u32 __stacksize__ = 0x40000;

_Static_assert(KEY_A == 1 && KEY_B == 2 && KEY_SELECT == 4 && KEY_START == 8 && KEY_DRIGHT == 0x10 && KEY_DLEFT == 0x20 &&
                   KEY_DUP == 0x40 && KEY_DDOWN == 0x80 && KEY_R == 0x100 && KEY_L == 0x200 &&
                   (u32)KEY_CPAD_RIGHT == 1u << 28 && (u32)KEY_CPAD_LEFT == 1u << 29 && (u32)KEY_CPAD_UP == 1u << 30 &&
                   (u32)KEY_CPAD_DOWN == 1u << 31,
               "keys_to_gba() relies on this order");

#define DIR "sdmc:/3ds/katam"
#define ROM_PATH DIR "/katam.gba"
#define CONFIG_PATH DIR "/config.txt"
#define DIAG_DIR DIR "/diag"
#define SAVE_SINGLE DIR "/single.sav"
#define SAVE_ONLINE DIR "/online.sav" // progress in games this console started
#define SAVE_GUEST DIR "/online-guest.sav" // and in those somebody else started
static const SavePaths saves_at = {.own = SAVE_ONLINE, .group = SAVE_GUEST, .single = SAVE_SINGLE};

static Config cfg;
static Menu menu;
static bool old_model; // an Old 3DS: only for a test, see old_start(). Everything it changes asks for this
static uint8_t *rom;
static size_t rom_size;
static uint8_t rom_sha1[20];
static bool have_map; // else the bottom screen shows buttons in play
static const char *sound_notice, *last_run; // shown while in the menus
static char notice_text[160];
static u64 notice_until, link_retry_at;

static void notice(const char *s) {
    snprintf(notice_text, sizeof notice_text, "%s", s);
    notice_until = platform_ms() + 6000;
}

static const char save_trouble[] = "NOT SAVED: the SD card is full, locked or missing. Trying again.";
static bool save_lost; // since a save could not be written, until one was

static const char *current_notice(void) {
    if (platform_ms() < notice_until) return notice_text;
    if (menu.screen == SCR_GAME) return save_lost ? save_trouble : NULL;
    return last_run && menu.screen == SCR_MAIN ? last_run : sound_notice;
}

// Settings are written when the writer is free, so that changing one in play never waits.
static bool config_waiting;

static void save_config(void) { config_waiting = !old_model; } // there the settings are those of the test

static void config_step(void) {
    if (!config_waiting) return;
    char out[CONFIG_TEXT_MAX];
    size_t n = config_format(&cfg, out);
    if (writer_submit(CONFIG_PATH, out, n)) config_waiting = false;
}

// Work with files takes from 20 ms to more than a second, so the writer's thread does it and the picture goes on.
static struct {
    void (*run)(void);  // NULL: none
    void (*then)(void); // on the main thread afterwards, or NULL
    bool taken, done;   // done: atomic
} work;

static void work_thread(void *arg) {
    (void)arg;
    work.run();
    __atomic_store_n(&work.done, true, __ATOMIC_RELEASE);
}

static void work_begin(void (*run)(void), void (*then)(void)) {
    work.run = run, work.then = then, work.taken = false;
    __atomic_store_n(&work.done, false, __ATOMIC_RELEASE);
}

static bool look_due, copy_due; // waiting for their turn
static void saves_look(void), saves_shown(void), copy_run(void), copy_told(void);

static bool work_busy(void) { return work.run != NULL || look_due || copy_due; }

// For every picture, so that the work goes on wherever the main thread is waiting.
static void work_poll(void) {
    if (!work.run && copy_due) copy_due = false, work_begin(copy_run, copy_told);
    if (!work.run && look_due) look_due = false, work_begin(saves_look, saves_shown);
    if (!work.run) return;
    if (!work.taken) work.taken = writer_run(work_thread, NULL);
    if (!__atomic_load_n(&work.done, __ATOMIC_ACQUIRE)) return;
    work.run = NULL;
    if (work.then) work.then();
}

// The program is being closed: what was begun or promised is still done, nothing is shown.
static void work_finish(void) {
    look_due = false;
    while (work_busy()) {
        work_poll();
        writer_flush();
    }
}

static float ms_since(u64 tick) { return (float)(svcGetSystemTick() - tick) * 1000.0f / (float)SYSCLOCK_ARM11; }

// Whatever holds up the main thread for longer than this belongs into the log. Returns the time for the next one.
static u64 slow(const char *what, u64 from) {
    float ms = ms_since(from);
    if (ms > 5) diag_event(DIAG_E_NOTE, (s32)(ms * 1000), menu.screen, what);
    return svcGetSystemTick();
}

// How long each step of the start took. Told when the menu is there, because the log starts in the middle.
static struct { const char *what; u32 ms; } step[12];
static int steps;
static u64 step_from;

static void start_step(const char *what) {
    u64 now = platform_ms();
    if (old_model) old3ds_log("%s: %lu", what, (u32)(now - step_from));
    if (steps < 12) step[steps].what = what, step[steps++].ms = (u32)(now - step_from);
    step_from = now;
}

// --- Start-up ---------------------------------------------------------------

static bool went_well; // the message that comes next is no error

static MapInput finger(void) {
    touchPosition t = {0};
    bool down = input_held() & KEY_TOUCH;
    if (down) input_touch(&t);
    return (MapInput){down, (int16_t)t.px, (int16_t)t.py};
}

// A frame with nothing but this menu picture. Returns the buttons (MK_*) that were tapped on it.
static unsigned show_view(const UiView *v, const MapInput *touch, float black) {
    video_begin();
    int tapped = ui_draw(v, touch, black);
    video_end();
    return ui_keys(v, tapped, &menu);
}

static u32 page_answer(u32 keys) {
    menu_sound_play(keys & KEY_A ? MENU_OK : MENU_BACK);
    return keys;
}

// Shows a page until one of its buttons is pressed. 0 if the program must close.
// a: label of the A button. b: label of the other one, which is b_key. more: other keys that end it.
static u32 page(const char *title, const char *body, const char *a, const char *b, u32 b_key, const char *help, u32 more) {
    static UiView v;
    u32 keys = (a ? KEY_A : 0) | (b ? b_key : 0) | more;
    ui_page(&v, title, body, a, b);
    if (b && b_key == KEY_START) v.button[a ? 1 : 0].key = 'S';
    if (help) snprintf(v.help, sizeof v.help, "%s", help);
    while (aptMainLoop()) {
#ifdef AUTOTEST
        autotest_state(-1, false, 0, NULL);
#endif
        video_wait_refresh();
        input_scan();
        u32 k = input_down() & keys;
        if (k) return page_answer(k);
        MapInput t = finger();
        unsigned m = show_view(&v, &t, 0);
        k = ((m & MK_A ? KEY_A : 0) | (m & MK_B ? KEY_B : 0) | (m & MK_START ? KEY_START : 0)) & keys;
        if (k) return page_answer(k);
    }
    return 0;
}

// The ROM is read behind the start and the menus, its first part being what the menus are made of. Nothing is
// shown before they have it; the simple look is only for telling that there is no use going on.
static enum { ROM_LOADING, ROM_READY, ROM_BAD } rom_at;
static char rom_body[256];     // what to tell about ROM_BAD
static u64 started_at;         // the program, in ms
static u64 chosen_at, left_at; // a game, until its first picture; it, until the menu is back
static bool have_look;         // the menus can be drawn
static const char *no_memory;  // the memory map failed: why
static bool memory_there;      // and it is not made a second time
static bool music_due;         // the menu music begins as soon as the ROM has it

static bool memory_map(void) { // on the thread that reads the ROM
    no_memory = gamemem_init();
    return !no_memory;
}

static void simple_look(void) { ui_draw_simple(), have_look = true; }

static void rom_begin(void) {
    rom_at = ROM_LOADING;
    music_due = true;
    romload_start(ROM_PATH, memory_there ? NULL : memory_map);
}

static void map_begin(void) {
    if (app_is_stub) return;
    u64 since = platform_ms();
    have_map = map_draw_init(rom, rom_size);
    diag_event(DIAG_E_NOTE, have_map, (s32)(platform_ms() - since), "map: 1 = ready, ms");
}

static void rom_notes(const RomLoad *l) {
    const RomRead *r = &l->read;
    if (old_model)
        old3ds_log("ROM: result %d, %u KB; after ms: menu art %lu, menu sound %lu, all read %lu, checked %lu; ms reading %lu, checking %lu; tries again %lu", r->status,
                   (unsigned)(r->size >> 10), l->art_ms, l->sound_ms, l->all_ms, l->checked_ms, r->read_us / 1000, r->hash_us / 1000, r->retries);
    if (!memory_there) {
        diag_event(DIAG_E_NOTE, (s32)l->prepare_ms, no_memory != NULL, "memory map: ms, 1 = failed");
        diag_event(DIAG_E_NOTE, gamemem_has_mirrors(), gamemem_has_zero_page(), "memory map: mirrors, page at address 0");
        if (*gamemem_warning()) diag_event(DIAG_E_STUB, 0, 0, gamemem_warning());
        if (no_memory) diag_event(DIAG_E_STUB, 0, 0, gamemem_error());
    }
    diag_event(DIAG_E_NOTE, r->status, r->info ? (s32)(r->info - rom_table) : -1, "ROM check: status, table row");
    diag_event(DIAG_E_NOTE, (s32)l->open_ms, (s32)l->art_ms, "ROM: ms to open it; until the menu art was there");
    diag_event(DIAG_E_NOTE, (s32)l->sound_ms, (s32)l->all_ms, "ROM: ms until the menu sound was there, until all was read");
    diag_event(DIAG_E_NOTE, (s32)(r->read_us / 1000), (s32)(r->hash_us / 1000), "ROM: ms reading, ms hashing");
    diag_event(DIAG_E_NOTE, (s32)l->checked_ms, (s32)(platform_ms() - started_at), "ROM checked: ms after; ms from the start until now");
    diag_event(DIAG_E_NOTE, (s32)r->retries, 0, "ROM: repeated reads");
}

static void rom_finish(const RomLoad *l) {
    const RomRead *r = &l->read;
    char why[256];
    rom_notes(l);
    memory_there = !no_memory;
    if (r->status == ROM_OK) {
        rom = r->to, rom_size = r->size;
        memcpy(rom_sha1, r->sha1, sizeof rom_sha1);
        rom_at = ROM_READY;
        if (music_due) menu_music_start(rom, rom_size);
        music_due = false;
        map_begin();
        return;
    }
    menu_music_stop(); // it may have begun with the first part
    simple_look();
    rom_message(r->status, r->info, why, sizeof why);
    snprintf(rom_body, sizeof rom_body, "%.200s\n\n/3ds/katam/katam.gba", why);
    rom_at = ROM_BAD;
}

// Over is not the same as good.
static bool rom_has(RomStage s) { return rom_at == ROM_LOADING && romload_stage() >= s && !romload_other(); }

static void rom_poll(void) {
    if (rom_at != ROM_LOADING) return;
    if (!romload_busy()) rom_finish(romload_result());
    else if (music_due && rom_has(ROM_AT_SOUND)) music_due = false, menu_music_start(romload_data(), romload_size());
}

// False if the user or the system closes the program.
static bool rom_problem(void) {
    if (no_memory) {
        diag_event(DIAG_E_ASSERT, 0, 0, "memory map failed");
        page("The game cannot run", no_memory, NULL, "Quit", KEY_START, NULL, 0);
        return false;
    }
    u32 k = page("ROM problem", rom_body, "Try again", "Quit", KEY_START, app_is_stub ? "Y: go on without it" : NULL,
                 app_is_stub ? KEY_Y : 0);
    if (k & KEY_Y) rom_at = ROM_READY;
    else if (k & KEY_A) have_look = false, rom_begin();
    return k & (KEY_A | KEY_Y);
}

// --- Debug link ---------------------------------------------------------------

static bool link_ending; // it was told to stop

static void link_apply(void) {
    link_retry_at = platform_ms() + 5000;
    if (link_ending || cfg.mac_link == (link_state() != LINK_OFF)) return;
    u64 t = svcGetSystemTick();
    if (!cfg.mac_link) link_ending = true;
    else if (!network_up(NET_FOR_LINK)) link_start();
    slow("debug link: us to start it", t);
}

// Its thread may be in the middle of something, or in a call that needs long after sleep. Nobody waits for
// it: this is called every frame. Only then may the network go down.
static void link_step(void) {
    if (!link_ending || !link_stop_within(0)) return;
    link_ending = false;
    network_down(NET_FOR_LINK);
    link_retry_at = 0; // on again, if it was only for HOME or sleep
}

// --- Playing ----------------------------------------------------------------

typedef struct {
    bool again;      // the bottom screen showed something else
    bool ignore;     // this touch began on another view
    bool half, skip; // draw it only every second frame; not this one
    u64 hint_until;
    // this second
    uint32_t frames, slow_seconds;
    u64 since;
    float sum_us, worst_us;
} MapView;

static struct {
    bool online, asking; // asking: "really leave?" is shown
    u64 asked_at; // until the page is there
    int asked_pictures;
    bool log_view; // on the bottom screen: the log instead of the map. Every game begins with the map
    const char *save_path;
    SaveTrack track;
    uint8_t *saved, *copy, *past; // past: online only
    NifLobby lobby;
    NifStats net;
    Pacer pacer;
    LateStart late;
    uint32_t frames, work_us;
    bool worked; // the last refresh ran a frame, so work_us is new
    bool other_view; // the bottom screen showed something else than draw_play_bottom()
    int tapped;      // button of draw_play_bottom(), -1 = none
    u64 reported_until;
    uint32_t sound_gaps;
    Combo combo;
    LogScroll scroll;
    float drag_y; // -1 = no finger on the log
    int header_age;
    OverTrack over; // has the game come to its end?
    MapView map;
    Fade fade, lobby_fade; // the game appears; online, the lobby goes first
    bool memory_said;
    uint32_t sound_skips, sound_overflows, sound_dry; // as last logged
    u64 sound_said;
    u64 size_until; // the name of the picture size is shown
    bool lobby_gone, shaded; // shaded: the last picture was not at full brightness
    // for the numbers above the log
    float cpu_ms, late_ms, fps;
    uint32_t cpu_misses, gpu_misses, fps_frames;
    u64 fps_since;
} g;

// Changes whenever the save memory may have. Without help from the game it is looked at 4 times a second.
static uint32_t sram_version(void) { return app_sram_version ? app_sram_version() : (g.net.frame + g.frames) / 16; }

static uint32_t frame_now(void) { return g.online ? g.net.frame : g.frames; }
static uint32_t frame_confirmed(void) { return g.online ? g.net.confirmed : g.frames; }

// What the netcode calls. The timers here split an online frame into its parts
// without the netcode having to know about diagnostics.
static void run_timed(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags) {
    const uint32_t replay = APP_NO_VIDEO | APP_NO_AUDIO;
    enum diag_timer t = (flags & replay) == replay ? DIAG_T_REPLAY : DIAG_T_SIM;
#ifdef AUTOTEST
    autotest_frame();
#endif
    diag_timer_start(t);
    app_run_frame(keys, cpu_mask, flags);
    diag_timer_stop(t);
    over_ran(&g.over, app_session_over && app_session_over());
    savetrack_ran(&g.track, sram_version(), app_sram());
}

static void save_timed(void *dst) {
    diag_timer_start(DIAG_T_SNAPSHOT);
    app_state_save_again(dst); // the netcode clears its ring before the first
    diag_timer_stop(DIAG_T_SNAPSHOT);
}

static void load_timed(const void *src) {
    diag_timer_start(DIAG_T_RESTORE);
    app_state_load(src);
    diag_timer_stop(DIAG_T_RESTORE);
    over_rolled_back(&g.over);
    savetrack_loaded(&g.track, sram_version());
}

static const NifGame net_game = {run_timed, app_state_size, save_timed, load_timed, app_state_hash};

static bool net_closing; // the session is over, its goodbye may still be on its way
static u64 net_closing_since;

// The network may only go down when no socket is open any more.
static void net_close_step(void) {
    if (!net_closing || nif_state() != NIF_OFF) return;
    u64 since = platform_ms() - net_closing_since;
    if (nif_closing()) {
        if (since < 1200) return;
        nif_leave(); // far too long already: this call ends it within 640 ms
    }
    net_closing = false;
    network_down(NET_FOR_SESSION);
    diag_event(DIAG_E_NOTE, (s32)since, (s32)(platform_ms() - net_closing_since), "session closed: ms for the goodbye, in all");
}

static void net_close_now(void) {
    nif_leave();
    nif_leave(); // waits
    net_close_step();
}

// After HOME or sleep: its sockets no longer work, and nobody else would close them.
static void net_drop(void) {
    if (!network_used(NET_FOR_SESSION)) return;
    if (!net_closing) net_closing_since = platform_ms();
    net_closing = true;
    net_close_now();
}

static void restart_timing(void) {
    pacer_reset(&g.pacer);
    late_reset(&g.late);
    video_forget_refreshes();
    g.worked = false;
}

// After HOME, sleep or the keyboard. Also right before a session begins: what was earlier is no reason to end it.
static void came_back(void) {
    if (!platform_resumed()) return;
    net_drop();
    link_ending = network_used(NET_FOR_LINK); // sockets do not survive sleep
    if (menu.screen == SCR_GAME) restart_timing(), g.map.again = true;
    else video_forget_refreshes();
}

static void net_poll(void) {
    diag_timer_start(DIAG_T_NET);
    nif_poll(platform_ms());
    diag_timer_stop(DIAG_T_NET);
    net_close_step();
    const char *news = nif_notice();
    if (news) {
        notice(news);
        g.header_age = 0;
    }
}

// The save of the single player game, read while the menu fades out. ok = false: there is a file but it cannot
// be read or kept, so playing on would overwrite it. A damaged save is kept before the game's repair empties a file.
static struct { uint8_t *data; bool ok, found; char news[160]; } single;
static void single_load(void) {
    size_t size = app_sram_size();
    bool aside;
    if (!single.data) return;
    FileResult res = file_load_exact(SAVE_SINGLE, single.data, size, &aside);
    diag_event(DIAG_E_SAVE, res, (s32)size, "loaded: result, bytes");
    if (res == FILE_IO_ERROR || (res == FILE_BAD_SIZE && !file_set_aside(SAVE_SINGLE))) return;
    single.found = res == FILE_OK;
    if (aside || res == FILE_BAD_SIZE)
        snprintf(single.news, sizeof single.news, "The save file had the wrong size. It was kept with .bad added to its name, and %s.",
                 aside ? "the save before it is used" : "a new one will be made");
    single.ok = !single.found || size != KATAM_SAVE_SIZE || savegames_repair(SAVE_SINGLE, single.data, single.news, sizeof single.news);
}
static void single_begin(void) {
    memset(&single, 0, sizeof single);
    single.data = malloc(app_sram_size());
    work_begin(single_load, NULL);
}

// The map's cost comes every second and would push everything else out of the log view.
static const char map_cost[] = "map: microseconds per frame, average and worst";

static void show_event(enum diag_event e, int32_t a, int32_t b, const char *text) {
    if (text != map_cost) log_event(e, a, b, text);
}

// --- Fades ----------------------------------------------------------------------

static Fade menu_fade;
static UiView last_view; // the menu as it was last shown
static LinkQuestion pairing;
static const MapInput no_touch;

// Waits for the next picture. False if the program is being closed.
static bool wait_picture(void) {
    if (!aptMainLoop()) return false;
    video_wait_refresh();
    net_poll();
    work_poll();
    return true;
}

static void menu_fade_out(void) {
    Fade f;
    fade_out_from(&f, &menu_fade);
    while (wait_picture()) {
        float s = fade_shade(&f, platform_ms());
        show_view(&last_view, &no_touch, s);
        if (s >= 1) break;
    }
    fade_begin(&menu_fade, false);
}

static void show_black(int busy) { // 0: nothing but black, else three dots, a different one lit for each number
    static UiView v;
    ui_black(&v, busy);
    show_view(&v, &no_touch, 0);
}

// Three dots when black takes longer than a moment.
static int dots(u64 since) {
    u64 waited = platform_ms() - since;
    return waited > 1000 ? (int)(waited / 400) : 0;
}

// Black until the menu has its pictures. False: the program is to be closed.
static bool look_wait(void) {
    u64 since = platform_ms();
    while (!have_look) {
        bool all = rom_at == ROM_READY; // the first part was not told of on its own
        if (all || rom_has(ROM_AT_ART)) {
            start_step("start: ms of waiting for the first part of the ROM");
            if (!ui_draw_art(all ? rom : romload_data(), all ? rom_size : romload_size())) ui_draw_simple();
            have_look = true;
            fade_begin(&menu_fade, false);
            video_forget_refreshes(); // it was black and meant to be
            start_step("start: ms to draw the menu art");
            break;
        }
        rom_poll();
        if (have_look) break;
        if (!wait_picture()) return false;
#ifdef AUTOTEST
        autotest_state(AUTOTEST_BLACK, false, 0, NULL);
#endif
        input_scan(); // also so that a button which is held from the HOME menu does not count for ours
        if (input_down() & KEY_START) return false;
        show_black(dots(since));
    }
    return true;
}

// Whoever chose something was quicker than the SD card: black until the whole ROM is there and checked. False if
// it is no use, or if the player presses B. black: it is already.
static bool rom_wait(bool black) {
    if (rom_at != ROM_LOADING) return rom_at == ROM_READY;
    if (!black) menu_fade_out(); // and it stays black until the menu fades in again
    u64 since = platform_ms();
    while (rom_at == ROM_LOADING && wait_picture()) {
#ifdef AUTOTEST
        autotest_state(AUTOTEST_BLACK, false, 0, NULL);
#endif
        input_scan();
        if (input_down() & KEY_B) break;
        show_black(dots(since));
        rom_poll();
    }
#ifdef AUTOTEST
    if (!black) autotest_state(menu.screen, false, 0, NULL); // the speed test does not say so itself
#endif
    diag_event(DIAG_E_NOTE, (s32)(platform_ms() - since), rom_at, "waited for the ROM: ms, 1 = ready");
    return rom_at == ROM_READY;
}

// --- Diagnostics --------------------------------------------------------------

// The real game can also say which part of the state a hash belongs to.
#define HASH_PARTS 12
extern uint64_t KatamStateHash(uint32_t *regions) __attribute__((weak));
extern const char *const gKatamHashRegionNames[HASH_PARTS] __attribute__((weak));

static bool playing; // the game has memory that can be copied

static uint32_t diag_state(void *user, void *dst, uint32_t capacity, uint32_t *frame) {
    (void)user;
    if (!playing || app_state_size() > capacity) return 0;
    app_state_save(dst);
    *frame = frame_now();
    return (uint32_t)app_state_size();
}

static bool diag_wait; // for diag_ready()

static void diag_start(void) {
    static const uint8_t build[16] = BUILD_ID;
    char settings[128]; // the log itself adds the measured clock speed
    snprintf(settings, sizeof settings, "speedup=%s\nl2_test_ns=%.1f\nversion=%d\n", old_model ? "none, an Old 3DS" : "asked for 804 MHz and L2", platform_l2_test(), APP_VERSION);
    const struct diag_supplier supplier = {.state_capacity = (uint32_t)app_state_size(), .state = diag_state};
    const struct diag_config c = {.dir = DIAG_DIR, .build_hash = build,
                                  .supplier = &supplier, .dev_link = 1, .settings = settings, .on_event = show_event};
    diag_wait = !diag_init(&c);
    if (!diag_wait) notice("Problem reports are off: not enough memory.");
    diag_pause(1); // until a game runs
}

// The log looks through its folder on another thread, so its news comes later. For each menu frame.
static void diag_news(void) {
    int ready = diag_wait ? diag_ready() : 0;
    if (!ready) return;
    diag_wait = false;
    if (ready < 0) notice("Problem reports are off: the SD card is locked or full.");
    else if (diag_last_run_failed())
        last_run = "The last run did not end properly. A report about it was saved on the SD card, in /3ds/katam/diag.";
}

static void diag_play(const AppInit *in) {
    char settings[64];
    snprintf(settings, sizeof settings, "picture=%s\nlate_input=%d\n", picture_key[cfg.picture], cfg.late_input);
    const struct diag_session s = {.rom_sha1 = rom_sha1, .save = app_sram(), .save_size = (uint32_t)app_sram_size(), .seed = in->seed,
                                   .player_mask = in->player_mask, .local_slot = in->local_slot, .online = in->online,
                                   .regions = gKatamHashRegionNames, .region_count = KatamStateHash ? HASH_PARTS : 0, .settings = settings};
    diag_session_start(&s);
    diag_pause(0);
}

// The state before `frame`, so that a replay can be checked. Online the netcode does it.
static void hash_offline(uint32_t frame) {
    uint32_t parts[HASH_PARTS];
    if (g.online || frame % 600) return;
    if (KatamStateHash) {
        uint64_t total = KatamStateHash(parts);
        diag_hash(frame, total, parts, HASH_PARTS);
    } else {
        diag_hash(frame, app_state_hash(), NULL, 0);
    }
}

static void end_session(void) {
    nif_leave();
    if (!net_closing) net_closing_since = platform_ms();
    net_closing = true;
    platform_set_online(false, false);
}

// After a rollback the other Kirbys glide to their corrected place. Drawing only; the tags follow.
extern void PpuGlideSet(bool on) __attribute__((weak));
extern void PpuGlideOffset(int kirby, int *dx, int *dy) __attribute__((weak));

static SaveSession save_session; // online; the writer is idle whenever a game starts
static uint32_t host_refused; // for the next one that this console starts

static void name_session(const NifStart *st) {
    const char *tag[APP_PLAYERS];
    for (int i = 0; i < APP_PLAYERS; i++) tag[i] = g.lobby.player[i].present ? g.lobby.player[i].tag : NULL;
    save_session = (SaveSession){.base = saveinfo_crc(st->save, st->save_len), .game = nif_game_id ? nif_game_id() : 0};
    bool own = !strcmp(g.save_path, SAVE_ONLINE);
    save_session.other = own ? SAVE_GUEST : SAVE_ONLINE;
    save_session.refused = own ? host_refused : 0;
    saveinfo_names(save_session.names, sizeof save_session.names, tag, APP_PLAYERS);
}

static void play_start(bool online) {
    char err[160] = "Not enough memory.";
    size_t size = app_sram_size();
    u64 t = svcGetSystemTick();
    menu_music_stop(); // it uses the memory of the game
    memset(&g, 0, sizeof g);
    g.online = online;
    g.drag_y = -1;
    g.tapped = -1;
    scroll_reset(&g.scroll);
    log_draw_reset();
    g.saved = malloc(size);
    g.copy = online ? malloc(size) : single.data;
    AppInit in = {.rom = rom, .rom_size = rom_size, .online = online, .player_mask = 1};
    g.past = online ? malloc(SAVEPAST_COUNT * size) : NULL;
    bool ok = g.saved && g.copy && (g.past || !online);
    if (ok && online) {
        NifStart st;
        ok = nif_start_info(&st);
        if (!ok) snprintf(err, sizeof err, "%s", nif_last_error()[0] ? nif_last_error() : "The online game ended before it began.");
        nif_lobby(&g.lobby);
        if (ok && st.save_len != size) {
            snprintf(err, sizeof err, "The shared save has the wrong size.");
            ok = false;
        }
        if (ok) {
            in.sram = st.save, in.sram_size = size, in.seed = st.seed;
            in.player_mask = st.player_mask, in.local_slot = (uint8_t)st.local_slot;
            g.save_path = st.local_slot == g.lobby.leader_slot ? SAVE_ONLINE : SAVE_GUEST;
            name_session(&st);
        }
    } else if (ok) {
        g.save_path = SAVE_SINGLE;
        ok = single.ok;
        if (!ok) snprintf(err, sizeof err, "The save file could not be read. Nothing was changed. Check the SD card.");
        if (single.found) in.sram = g.copy, in.sram_size = size;
        if (single.news[0]) notice(single.news);
    }
    t = slow("start: us before the game", t);
    if (old_model) old3ds_step("the game starts");
    ok = ok && app_init(&in, err, sizeof err);
    t = slow("start: us for the game", t);
    diag_event(DIAG_E_NOTE, online ? in.player_mask : 0, (s32)in.seed, ok ? "game start: people, seed" : "game start failed");
    if (old_model) old3ds_done(), old3ds_log("%s", ok ? "the game runs" : err), old3ds_play_begin();
    if (!ok) {
        free(g.saved);
        free(g.copy);
        free(g.past);
        single.data = NULL;
        if (online) end_session();
        menu_game_over(&menu, online, err);
        fade_begin(&menu_fade, false);
        menu_music_start(rom, rom_size);
        return;
    }
    single.data = NULL; // it is g.copy now
    savetrack_init(&g.track, g.saved, g.copy, size, app_sram());
    if (online) savetrack_online(&g.track, g.past, sram_version(), app_sram());
    map_draw_reset();
    g.map = (MapView){.again = true, .ignore = true, .hint_until = platform_ms() + 4000, .since = svcGetSystemTick()};
    fade_out_from(&g.lobby_fade, &menu_fade);
    playing = true;
    last_run = NULL;
    diag_play(&in);
    platform_set_online(online, online);
    sound_start(app_audio_rate());
    g.fps_since = svcGetSystemTick();
    app_wide_set(cfg.picture == PICTURE_WIDE);
    if (PpuGlideSet) PpuGlideSet(online);
    video_forget_picture();
    slow("start: us after the game", t);
    restart_timing();
}

// Looks at what became of the last write.
static void check_writes(void) {
    bool idle = writer_idle();
    const char *path = writer_failed();
    if (!path) {
        if (save_lost && !g.track.lost && idle) save_lost = false, g.header_age = 0;
        return;
    }
    if (!strcmp(path, CONFIG_PATH)) {
        notice("The settings could not be saved. Check that the SD card is not full or locked.");
    } else if (playing) {
        savetrack_failed(&g.track, frame_now());
        save_lost = true;
    }
    g.header_age = 0;
}

static bool submit_save(void) {
    return writer_submit_save(g.save_path, g.copy, g.track.size, g.online ? &save_session : NULL, g.track.copy_frame);
}

// After a fade: black, with three dots if the SD card needs long.
static void black_until_written(void) {
    u64 since = platform_ms();
    while (!writer_idle() && aptMainLoop()) {
        u64 waited = platform_ms() - since;
        video_wait_refresh();
        net_poll();
        show_black(waited > 1000 ? (int)(waited / 400) : 0);
    }
    writer_flush(); // the program is being closed
}

// The last chance to write the save in g.copy: does not give up by itself.
static void write_or_ask(void) {
    for (;;) {
        bool taken = submit_save();
        black_until_written();
        if (!writer_failed() && taken) return;
        if (g.online) net_close_now(); // nobody polls while a page is up
        menu_sound_play(MENU_ERROR);
        if (!(page("Not saved", "Your progress could not be written to the SD card. It may be full or locked.\n\n"
                   "Take the card out only after closing the game.", "Try again", "Do not save", KEY_B, NULL, 0) & KEY_A)) return;
    }
}

static void draw_nametags(PicturePlace place);

// The last picture goes black. No frame runs any more, so the sound ends softly by itself.
static void play_fade_out(void) {
    Fade f;
    fade_out_from(&f, &g.fade);
    float was = g.fade.last;
    while (aptMainLoop()) {
        video_wait_refresh();
        net_poll();
        float s = fade_shade(&f, platform_ms());
        video_begin();
        video_top(C2D_Color32(0, 0, 0, 255));
        PicturePlace place = video_show_picture(cfg.picture);
        if (g.online) draw_nametags(place);
        draw_shade(400, s);
        video_bottom_keep(); // whatever it shows: over the last picture, which already has some of the shade
        draw_shade(320, was < 1 ? 1 - (1 - s) / (1 - was) : 1);
        was = s;
        video_end();
        if (s >= 1) break;
    }
}

static void play_stop(const char *why) {
#ifdef AUTOTEST
    SoundStats a = sound_stats();
    autotest_play_over(frame_now(), a.gaps, a.skips, a.overflows, g.cpu_misses, g.gpu_misses);
#endif
    diag_pause(1);
    left_at = platform_ms();
    if (g.online) end_session();
    play_fade_out();
    sound_stop();
    black_until_written();
    u64 t = svcGetSystemTick();
    check_writes();
    bool unwritten = savetrack_finish(&g.track, frame_now(), frame_confirmed(), app_sram());
    diag_session_end(why ? "ended" : "left the game");
    t = slow("end: us to close the log", t);
    playing = false;
    if (PpuGlideSet) PpuGlideSet(false);
    app_exit();
    map_draw_reset();
    slow("end: us for the game", t);
    if (unwritten) write_or_ask();
    save_lost = false;
    free(g.saved);
    free(g.copy);
    free(g.past);
    g.saved = g.copy = g.past = NULL;
    fade_begin(&menu_fade, false);
    menu_music_start(rom, rom_size);
    menu_game_over(&menu, g.online, why);
}

static bool touched(float x, float y, float w, float h) {
    touchPosition t;
    if (!(input_down() & KEY_TOUCH)) return false;
    input_touch(&t);
    return t.px >= x && t.px < x + w && t.py >= y && t.py < y + h;
}

// What came of the last report, for two seconds. NULL: nothing to tell.
static const char *report_label(void) {
    if (platform_ms() >= g.reported_until) return NULL;
    switch (diag_report_status()) {
    case DIAG_REPORT_SAVING: return "Saving...";
    case DIAG_REPORT_SAVED: return "Saved";
    case DIAG_REPORT_FAILED: return "Not saved";
    default: return "Not in this build";
    }
}

// Two lines of numbers above the log.
static uint32_t free_kb(void) { return (osGetMemRegionFree(MEMREGION_APPLICATION) + (u32)mallinfo().fordblks) / 1024; }

static const char *log_header(void) {
    static char s[200];
    SoundStats a = sound_stats();
    uint32_t kb = free_kb();
    int n = snprintf(s, sizeof s, "%.1f fps  cpu %.1f gpu %.1f late %.1f ms  missed %lu/%lu  free %lu.%lu MB\n", g.fps, g.cpu_ms, video_gpu_ms(),
                     g.late_ms, g.cpu_misses, g.gpu_misses, kb / 1024, kb % 1024 * 10 / 1024);
    if (g.online)
        n += snprintf(s + n, sizeof s - (size_t)n, "ping %d  rollback %d/%d  stalls %lu  behind %lu  %+d ppm  ", g.net.ping_ms, g.net.rollback_last,
                      g.net.rollback_max, g.net.stalls, g.net.frame - g.net.confirmed, g.net.speed_ppm);
    snprintf(s + n, sizeof s - (size_t)n, "sound %.0f ms, gaps %lu", a.level_ms, a.gaps);
    return s;
}

static void draw_nametags(PicturePlace place) {
    const char *tag[APP_PLAYERS] = {0};
    TagHead head[APP_PLAYERS] = {0};
    for (int i = 0; i < APP_PLAYERS; i++) {
        AppPlayerPos p;
        if (!g.lobby.player[i].present) continue;
        tag[i] = g.lobby.player[i].tag;
        if (!app_player_pos(i, &p)) continue;
        int dx = 0, dy = 0;
        if (PpuGlideOffset) PpuGlideOffset(i, &dx, &dy);
        head[i] = (TagHead){p.x + dx, p.y + dy, p.visible};
    }
    ui_draw_tags(tag, head, place);
}

// The players and two buttons, or "really leave?". black > 0: the picture is fading.
static void draw_play_bottom(const MapInput *touch, float black) {
    static UiView v;
    static bool faded;
    if (g.asking) {
        ui_leave(&v, g.online ? &g.lobby : NULL);
    } else {
        char hints[80];
        snprintf(hints, sizeof hints, "X: picture (%s)\n%s+START+SELECT: log", picture_name[cfg.picture], old_model ? "L+R" : "ZL+ZR");
        ui_players(&v, g.online ? &g.lobby : NULL, g.net.cpu_mask, g.net.ping_ms, report_label(), hints, current_notice());
    }
    int tapped = ui_draw_bottom(&v, touch, g.other_view || black > 0 || faded, black);
    faded = black > 0;
    if (!ui_draw_bottom_ready()) return; // drawn in parts, and what was there stays for these few pictures
    g.other_view = false;
    if (tapped >= UI_BUTTON && tapped < UI_BUTTON + UI_BUTTONS) g.tapped = tapped - UI_BUTTON;
}

// Once a second into the log file. Too slow for two seconds: every second frame must do.
static void map_measure(float us) {
    MapView *m = &g.map;
    m->frames++;
    m->sum_us += us;
    if (us > m->worst_us) m->worst_us = us;
    if (ms_since(m->since) < 1000) return;
    diag_event(DIAG_E_NOTE, (s32)(m->sum_us / (float)m->frames), (s32)m->worst_us, map_cost);
    m->slow_seconds = m->worst_us > 2000 ? m->slow_seconds + 1 : 0;
    if (m->slow_seconds == 2 && !m->half) {
        m->half = true;
        diag_event(DIAG_E_NOTE, (s32)m->worst_us, 0, "map: too slow, now every second frame");
    }
    m->frames = 0, m->sum_us = m->worst_us = 0, m->since = svcGetSystemTick();
}

// Runs after the frame is complete, so the map never sees a replayed one.
static void draw_map(void) {
    MapView *m = &g.map;
    m->skip = m->half && !m->skip && !m->again;
    if (m->skip) return;
    touchPosition t = {0};
    bool down = input_held() & KEY_TOUCH;
    if (down) input_touch(&t);
    else m->ignore = false;
    MapInput in = {down && !m->ignore, (int16_t)t.px, (int16_t)t.py};
    MapPlayers who = {.people = 1};
    if (g.online) {
        who.people = 0;
        who.local = (uint8_t)g.lobby.local_slot;
        for (int i = 0; i < APP_PLAYERS; i++) {
            if (!g.lobby.player[i].present || g.net.cpu_mask >> i & 1) continue;
            who.people |= (uint8_t)(1 << i);
            who.tag[i] = g.lobby.player[i].tag;
        }
    }
    const char *say = current_notice();
    bool hint = !say && platform_ms() < m->hint_until;
    u64 start = svcGetSystemTick();
    map_draw(&in, &who, m->again || say || hint);
    map_measure(ms_since(start) * 1000.0f);
    if (say) draw_notice(138, say);
    if (hint) {
        box(20, 88, 280, 64, C2D_Color32(0, 0, 0, 225));
        text_center(160, 96, 0.5f, WHITE, old_model ? "L + R + START + SELECT" : "ZL + ZR + START + SELECT");
        text_center(160, 116, 0.5f, WHITE, "shows the log, with Report problem");
        text_center(160, 131, 0.5f, WHITE, "and Leave game");
    }
    m->again = say || hint; // to take the text away again
}

static void report(void) {
    diag_report("button"); // returns at once; a bundle is written in the background
    g.reported_until = platform_ms() + 2000;
}

static bool log_touch(void) {
    touchPosition t;
    if (touched(LOG_REPORT_X, LOG_BOTTOM, LOG_REPORT_W, 32)) menu_sound_play(MENU_OK), report();
    if (touched(LOG_LEAVE_X, LOG_BOTTOM, LOG_LEAVE_W, 32)) menu_sound_play(MENU_OK), g.asking = g.map.ignore = true, g.asked_at = platform_ms(), g.asked_pictures = 0; // the finger is over the new buttons
    if (touched(LOG_LIVE_X, LOG_BOTTOM, LOG_LIVE_W, 32)) scroll_reset(&g.scroll);
    if (!(input_held() & KEY_TOUCH)) {
        g.drag_y = -1;
        return false;
    }
    input_touch(&t);
    if (g.drag_y >= 0) scroll_drag(&g.scroll, ((float)t.py - g.drag_y) / LOG_ROW_H, log_newest());
    if (g.drag_y >= 0 || touched(0, LOG_TOP, 320, LOG_BOTTOM - LOG_TOP)) g.drag_y = t.py;
    return false;
}

// Takes a new sample. Returns the buttons for the game.
static uint16_t read_buttons(void) {
    bool fired;
    input_scan();
    u32 seen = combo_step(&g.combo, input_held(), old_model ? KEY_L | KEY_R : KEY_ZL | KEY_ZR, KEY_START | KEY_SELECT, &fired);
    if (fired) {
        g.log_view = !g.log_view;
        log_draw_reset();
        g.map.ignore = true;
        g.header_age = 0;
    }
    return keys_to_gba(seen);
}

// Buttons for the shell itself. True if the player leaves.
static bool shell_buttons(void) {
    u32 down = input_down();
    if (down & KEY_X) {
        cfg.picture = picture_next(cfg.picture);
        app_wide_set(cfg.picture == PICTURE_WIDE); // from the next frame on
        g.size_until = platform_ms() + 1200;
        save_config();
    }
    if (g.log_view && !g.asking) return log_touch();
    return false;
}

// What was tapped on draw_play_bottom(). True if the player leaves.
static bool bottom_buttons(void) {
    int b = g.tapped;
    g.tapped = -1;
    if (b < 0) return false;
    if (!g.asking) {
        menu_sound_play(MENU_OK);
        if (b == 0) report();
        else g.asking = true;
    } else if (b == 0) {
        menu_sound_play(MENU_OK);
        return true;
    } else {
        menu_sound_play(MENU_BACK);
        g.asking = false;
        g.map.ignore = true;
        log_draw_reset();
        g.header_age = 0;
        if (!g.online) restart_timing();
    }
    return false;
}

// Runs one game frame with the newest buttons. False if online play has to wait.
static bool simulate(uint32_t flags) {
    if (g.online) net_poll(); // remote inputs first, own buttons last
#ifdef AUTOTEST
    autotest_next(frame_now());
#endif
    uint16_t own = read_buttons();
    if (g.online) {
        bool ran = nif_advance(own, flags, &net_game);
        nif_stats(&g.net);
        savetrack_look(&g.track, g.net.frame, g.net.confirmed);
        over_look(&g.over, g.net.frame);
        pacer_set_speed(&g.pacer, g.net.speed_ppm);
        sound_set_speed(g.pacer.ppm);
        diag_count(DIAG_C_RTT_MS, g.net.ping_ms); // the netcode logs the rest itself
        if (!ran) return g.net.redrawn;
    } else {
        const uint16_t keys[APP_PLAYERS] = {own};
        hash_offline(g.frames);
        diag_input(g.frames, keys, 0xE);
        run_timed(keys, 0xE, flags);
        g.frames++;
    }
    diag_timer_start(DIAG_T_MIX);
    const int16_t *pcm;
    size_t n = app_audio(&pcm);
    sound_write(pcm, n);
#ifdef AUTOTEST
    autotest_sound(pcm, n);
#endif
    diag_timer_stop(DIAG_T_MIX);
    return true;
}

static void draw_play(bool fresh) {
    diag_timer_start(DIAG_T_DRAW);
    if (fresh) {
        AppPicture p;
        app_picture(&p);
        video_upload_picture(&p);
        if (chosen_at) diag_event(DIAG_E_NOTE, (s32)(platform_ms() - chosen_at), 0, "from the choice to the first game picture: ms");
        chosen_at = 0;
    }
    if (g.online && !g.lobby_gone) { // nobody waits for this one: the game is already running
        float s = fade_shade(&g.lobby_fade, platform_ms());
        g.lobby_gone = s >= 1;
        ui_draw(&last_view, &no_touch, s);
        g.other_view = true;
        diag_timer_stop(DIAG_T_DRAW);
        return;
    }
    float black = fade_shade(&g.fade, platform_ms());
    if (black > 0 || g.shaded) g.header_age = 0, g.map.again = true;
    g.shaded = black > 0;
    video_top(C2D_Color32(0, 0, 0, 255));
    PicturePlace place = video_show_picture(cfg.picture);
    if (g.online) draw_nametags(place);
    if (platform_ms() < g.size_until) {
        const char *name = picture_name[cfg.picture];
        float w = text_width(0.45f, name) + 12;
        box(398 - w, 2, w, 17, C2D_Color32(0, 0, 0, 200));
        text(404 - w, 3, 0.45f, WHITE, name);
    }
    draw_shade(400, black);
    bool page = g.asking || (!g.log_view && !have_map);
    if (page) {
        MapInput t = finger();
        if (!t.down) g.map.ignore = false;
        t.down = t.down && !g.map.ignore; // this touch began on another view
        draw_play_bottom(&t, black);
        g.map.again = true;
        page = ui_draw_bottom_ready();
        if (!page) g.map.ignore = true;
        g.asked_pictures++;
        if (page && g.asked_at) {
            diag_event(DIAG_E_NOTE, (s32)(platform_ms() - g.asked_at), g.asked_pictures, "leave page: ms until it was there, pictures");
            diag_event(DIAG_E_NOTE, (s32)ui_draw_times().worst_play_us, 0, "bottom page in play: us of the longest part");
            g.asked_at = 0;
        }
    }
    if (page) { // on the screen already
    } else if (g.log_view && black > 0) { // the log is drawn in parts, so it only starts afterwards
        video_bottom(C2D_Color32(0, 0, 0, 255));
        log_draw_reset();
        g.other_view = true;
    } else if (g.log_view) {
        bool due = g.header_age-- <= 0;
        if (due) g.header_age = 30;
        log_draw(&g.scroll, due ? current_notice() ? current_notice() : log_header() : NULL, report_label());
        g.map.again = g.other_view = true;
        if (!g.asking) { // the next page, so that it is there at once
            static UiView v;
            ui_leave(&v, g.online ? &g.lobby : NULL);
            ui_draw_bottom_prepare(&v);
        }
    } else if (have_map) {
        draw_map();
        draw_shade(320, black);
        g.other_view = true;
    }
    diag_timer_stop(DIAG_T_DRAW);
}

// One refresh. False when the game has ended and the menu takes over.
static bool play_refresh(void) {
    diag_timer_start(DIAG_T_IDLE);
    u32 refreshes = video_wait_refresh();
    diag_timer_stop(DIAG_T_IDLE);

    if (g.online && nif_state() != NIF_PLAYING) {
        char why[160];
        snprintf(why, sizeof why, "%s",
                 platform_cut_off() ? "The console was suspended, so you left the online game." : nif_last_error());
        play_stop(why[0] ? why : "The online game has ended.");
        return false;
    }
    bool paused = g.asking && !g.online;
    int n = paused ? 0 : pacer_step(&g.pacer, refreshes);
    if (!n && !paused) { // the refresh the GBA does not have: keep the picture
        if (g.online) net_poll();
        g.worked = false;
        return true;
    }

    diag_timer_start(DIAG_T_PRESENT); // only long if the GPU is late
    bool gpu_in_time = video_begin();
    diag_timer_stop(DIAG_T_PRESENT);
    if (g.worked) {
        bool cpu_missed = refreshes > 1;
        g.cpu_misses += cpu_missed;
#ifdef AUTOTEST
        if (cpu_missed) autotest_missed(frame_now(), refreshes, g.cpu_ms);
#endif
        g.gpu_misses += !gpu_in_time;
        late_record(&g.late, g.work_us, cpu_missed || !gpu_in_time);
    }
    // Sleep now rather than after reading the buttons: this is what makes the
    // buttons fresh. A frame that has to catch up does not sleep.
    uint32_t wait = cfg.late_input && n == 1 ? late_delay_us(&g.late) : 0;
    if (wait) {
        diag_timer_start(DIAG_T_IDLE);
        svcSleepThread((s64)wait * 1000);
        diag_timer_stop(DIAG_T_IDLE);
    }

    u64 start = svcGetSystemTick();
    bool fresh = false, leave = false;
    for (int i = 0; i < n; i++) {
        if (simulate(i + 1 < n ? APP_NO_VIDEO : 0)) {
            g.fps_frames++;
            fresh = i + 1 == n;
        }
        leave = shell_buttons() || leave;
    }
    if (paused) {
        read_buttons();
        leave = shell_buttons();
    }
    draw_play(fresh);
    diag_timer_start(DIAG_T_PRESENT);
    video_end();
    diag_timer_stop(DIAG_T_PRESENT);
    g.cpu_ms = ms_since(start);
    g.late_ms = (float)wait / 1000.0f;
    g.work_us = (uint32_t)((g.cpu_ms + video_gpu_ms()) * 1000.0f);
    g.worked = !paused;

    SoundStats a = sound_stats();
#ifdef AUTOTEST
    static int load = -1; // a picture that takes longer than a refresh, as an Old 3DS will have
    if (load < 0) load = old_model && old3ds_pretend("load");
    for (u64 until = svcGetSystemTick() + SYSCLOCK_ARM11 / 1000 * 25; load && svcGetSystemTick() < until;) {}
#endif
    if (old_model && !paused) old3ds_play((unsigned)n, refreshes, fresh, g.cpu_ms, video_gpu_ms(), a.gaps, picture_name[cfg.picture]);
    diag_count(DIAG_C_AUDIO_FILL, (s32)a.level);
    diag_count(DIAG_C_AUDIO_UNDERRUN, (s32)(a.gaps - g.sound_gaps));
    g.sound_gaps = a.gaps;
    if ((a.skips != g.sound_skips || a.overflows != g.sound_overflows) && platform_ms() >= g.sound_said + 1000) { // not a line per frame
        diag_event(DIAG_E_NOTE, (s32)a.skips, (s32)a.overflows, "sound thrown away, so far: jumps ahead, no room");
        g.sound_skips = a.skips, g.sound_overflows = a.overflows;
        g.sound_said = platform_ms();
    }
    if (a.dry != g.sound_dry && platform_ms() >= g.sound_said + 1000) {
        diag_event(DIAG_E_NOTE, (s32)a.dry, 0, "sound queue ran dry, times so far");
        g.sound_dry = a.dry;
        g.sound_said = platform_ms();
    }
    float secs = ms_since(g.fps_since) / 1000.0f;
    if (secs >= 2 && !g.memory_said) { // by now everything for this game is allocated
        g.memory_said = true;
        diag_event(DIAG_E_NOTE, (s32)free_kb(), (s32)(linearSpaceFree() / 1024), "free memory in play: KB in all, KB for textures and sound");
    }
    if (secs >= 2) {
        g.fps = (float)g.fps_frames / secs;
        g.fps_frames = 0;
        g.fps_since = svcGetSystemTick();
    }
    if (savetrack_poll(&g.track, frame_now(), frame_confirmed(), sram_version(), app_sram()) &&
        submit_save())
        savetrack_written(&g.track);
    if (aptCheckHomePressRejected()) {
        notice("HOME is off during an online game. Use the Leave game button first.");
        g.header_age = 0;
    }
    leave = bottom_buttons() || leave;
    bool end = g.over.from && g.net.confirmed >= g.over.from; // the same on every console
    went_well = end;
    if (leave || end) play_stop(leave ? NULL : "The End! Thanks for playing together.");
    return !leave && !end;
}

// --- Menus ------------------------------------------------------------------

// The results also go into a report, so that they arrive like any other.
static void speed_test(void) {
    bool old = input_held() & KEY_L; // before anything waits: hold L when choosing it
    if (!rom_wait(false)) return;
    while (!writer_idle() && wait_picture()) show_view(&last_view, &no_touch, 0); // it measures without other work
    menu_music_stop();
    speedtest_page(&(SpeedGame){.rom = rom, .rom_size = rom_size, .online = nif_state() != NIF_OFF,
                             .wide = cfg.picture == PICTURE_WIDE, .old = old || old_model, .real = old_model});
    for (int i = 0; i < speedtest_line_count(); i++) {
        const char *line = strdup(speedtest_line(i)); // the log keeps the pointer, so this is never freed
        if (line) diag_event(DIAG_E_NOTE, i, 0, line);
    }
    if (speedtest_line_count()) diag_report(old ? "speed test, as an Old 3DS" : "speed test");
    menu_music_start(rom, rom_size);
    video_forget_refreshes();
}

static void connect_now(void) {
    NifConnect c = {.build_id = BUILD_ID};
    NetAddr a;
    const char *why = NULL;
    if (netaddr_parse(cfg.server, &a, &why)) why = network_up(NET_FOR_SESSION);
    if (why) {
        menu_message(&menu, SCR_ONLINE, why);
        return;
    }
    net_closing = false;
    memcpy(c.ip, a.ip, sizeof c.ip);
    c.port = a.port;
    snprintf(c.tag, sizeof c.tag, "%s", cfg.tag);
    memcpy(c.rom_sha1, rom_sha1, sizeof c.rom_sha1);
    platform_set_online(true, false);
    nif_connect(&c, platform_ms()); // a failure shows up as NIF_ERROR
}

static void join(void) {
    if (!rom_wait(false)) { // the server compares the ROM hash
        menu_game_over(&menu, true, NULL);
        return;
    }
    came_back();
    connect_now();
}

// What is in the saves, for the lobby and the settings.
static Saves looked;
static void saves_look(void) { savegames_look(&saves_at, &looked); }
static void saves_shown(void) {
    if (!look_due) menu_saves(&menu, &looked); // else they are looked at once more
    diag_event(DIAG_E_NOTE, looked.own.there | looked.group.there << 1 | looked.single.there << 2, looked.order,
               "saves: 1 = own, 2 = group, 4 = single player; order of the first two");
}

static struct { GameSource from; uint32_t crc; int file; CopyResult result; char kept[SAVEINFO_PATH]; } copying;
static void copy_run(void) { copying.result = savegames_copy(&saves_at, copying.from, copying.crc, copying.file, copying.kept); }
static void copy_told(void) {
    diag_event(DIAG_E_NOTE, copying.result, copying.file, "multiplayer save copied: result (0 = done), file");
    menu_copied(&menu, copying.result, copying.kept);
}
static void copy_begin(void) {
    const SaveLook *l = menu.saves.last == GAME_GROUP ? &menu.saves.group : &menu.saves.own;
    copying.from = (GameSource)menu.saves.last, copying.crc = l->crc, copying.file = menu.copy_file;
    copy_due = true;
}

// Starting an online game with the one chosen in the lobby.
static struct {
    GameSource from;
    int file;
    uint8_t *save;
    uint32_t refused;
    const char *trouble;
    bool stale; // the lobby it was for was left
} begin;

static void begin_files(void) {
    begin.trouble = begin.save ? savegames_host(&saves_at, begin.from, begin.file, begin.save, &begin.refused) : "Not enough memory.";
}

static void begin_done(void) {
    if (!begin.stale && menu.screen == SCR_LOBBY && nif_state() == NIF_LOBBY) { // else the lobby was left meanwhile
        host_refused = begin.refused;
        diag_event(DIAG_E_NOTE, begin.from, begin.file, "online game from: 0 = own, 1 = group, 2 = single player, 3 = new; file");
        if (!begin.trouble && !nif_request_start(begin.save, KATAM_SAVE_SIZE)) begin.trouble = "The game could not be started. Try again.";
        if (begin.trouble) notice(begin.trouble), menu_sound_play(MENU_ERROR), menu.game_failed = look_due = true; // the card may have changed
    }
    free(begin.save);
}

static void request_start(void) {
    if (menu.game_now < 0 || work_busy()) return;
    menu.game_failed = false;
    memset(&begin, 0, sizeof begin);
    begin.from = menu.game[menu.game_now].from, begin.file = menu.game[menu.game_now].file;
    begin.save = malloc(KATAM_SAVE_SIZE);
    work_begin(begin_files, begin_done);
}

// Until nobody works on the saves any more: a game never starts in the middle of it.
static void wait_for_work(void) {
    look_due = false;
    while (work_busy()) {
        if (wait_picture()) show_view(&last_view, &no_touch, 0);
        else work_finish(); // the program is being closed
    }
}

// Returns false to quit.
static bool act(unsigned a) {
    char typed[64];
    if (a & ACT_LEAVE) end_session();
    if (a & ACT_ASK_SERVER)
        a |= menu_text(&menu, &cfg, TEXT_SERVER, ask_server(typed, NETADDR_TEXT_MAX, cfg.server) ? typed : NULL);
    if (a & ACT_ASK_TAG) a |= menu_text(&menu, &cfg, TEXT_TAG, ask_nametag(typed, sizeof typed, cfg.tag) ? typed : NULL);
    if (a & (ACT_ASK_SERVER | ACT_ASK_TAG)) video_forget_refreshes(); // the keyboard had the screen
    if (a & ACT_SAVE_CONFIG) save_config();
    if (a & ACT_LINK) {
        link_apply();
        if (cfg.mac_link && !link_ending && link_state() == LINK_OFF) notice("The link needs Wi-Fi. It will start when the console is connected.");
    }
    if (a & ACT_FORGET) {
        if (link_state() == LINK_OFF) notice("Nothing was forgotten: that needs Wi-Fi.");
        else link_forget();
    }
    if (a & ACT_CONNECT) begin.stale = true, join();
    if (a & ACT_LOOK) look_due = true;
    if (a & ACT_REQUEST_START) request_start();
    if (a & ACT_COPY) copy_begin();
    if (a & ACT_SPEED_TEST) speed_test();
    if (a & ACT_PLAY_SINGLE) {
        chosen_at = platform_ms();
        wait_for_work(); // of a lobby that was just left
        single_begin();
        menu_music_fade();
        music_due = false; // the ROM may still be on its way
        menu_fade_out();
        bool ready = rom_wait(true);
        while (work_busy() || net_closing) {
            if (wait_picture()) show_black(0);
            else work_finish(), net_close_now();
        }
        if (ready) play_start(false);
        else free(single.data), chosen_at = 0, music_due = rom_at == ROM_LOADING, menu_game_over(&menu, false, NULL);
    }
    if (a & ACT_PLAY_ONLINE) wait_for_work(), play_start(true);
    if (!(a & ACT_EXIT)) return true;
    menu_music_fade();
    menu_fade_out();
    return false;
}

static char version[72]; // "Version 6, build 1a2b3c4d"

static bool menu_frame(void) {
    static Screen last_screen;
    static int people;
    static u64 late_said;
    NifLobby lobby;
    u32 passed = video_wait_refresh();
    if (passed > 1 && platform_ms() >= late_said + 1000) {
        diag_event(DIAG_E_NOTE, (s32)passed - 1, menu.screen, "menu: refreshes without a new picture; screen");
        late_said = platform_ms();
    }
    work_poll();
    net_poll();
    nif_lobby(&lobby);
    menu.host = lobby.leader_slot >= 0 && lobby.leader_slot == lobby.local_slot;
    input_scan();
    u32 d = input_down();
    unsigned k = (d & KEY_UP ? MK_UP : 0) | (d & KEY_DOWN ? MK_DOWN : 0) | (d & KEY_A ? MK_A : 0) | (d & KEY_B ? MK_B : 0) |
                 (d & KEY_START ? MK_START : 0);
    const char *closed = old_model ? "Online play is not open here yet.\nSingle Player and the speed test are." : nif_missing();
    platform_cut_off(); // the menu explains a closed session by itself
    diag_news();
    // Taps came with the last picture. They count for what it showed.
    static unsigned tapped;
    static Screen tapped_on;
    bool on_question = last_view.kind == UI_NUMBER;
    unsigned tap = tapped;
    tapped = 0;
    LinkAnswer answer = link_question(&pairing, link_number(), platform_ms(), k | (on_question ? tap : 0));
    if (answer == LINK_YES || answer == LINK_NO) link_answer(pairing.number, answer == LINK_YES), menu_sound_play(answer == LINK_YES ? MENU_OK : MENU_BACK);
    if (answer != LINK_NO_QUESTION) k = 0;
    else if (!on_question && tapped_on == menu.screen) k |= tap;
    unsigned a = 0;
    const Menu was = menu;
    if (menu.screen == SCR_ONLINE && closed) menu_message(&menu, SCR_MAIN, closed);
    else a = menu_update(&menu, &cfg, k, nif_state(), lobby.can_start && !work_busy(), nif_last_error());
    int heard = menu_sound(&was, &menu, &cfg, k, a), here = 0;
    for (int i = 0; menu.screen == SCR_LOBBY && i < APP_PLAYERS; i++) here += lobby.player[i].present;
    if (menu.screen == SCR_MESSAGE && last_screen != SCR_MESSAGE && !went_well) heard = menu.done ? MENU_OK : MENU_ERROR;
    else if (heard < 0 && here > people) heard = MENU_JOIN;
    if (heard >= 0) menu_sound_play((MenuSound)heard);
    people = here, last_screen = menu.screen, went_well = false;
    if (menu.screen != SCR_GAME) {
        static bool shown;
        bool asking = answer == LINK_ASKING;
        const UiState st = {.cfg = &cfg, .lobby = &lobby, .net = nif_state(), .number = asking ? pairing.number : -1,
                            .number_early = asking && platform_ms() - pairing.since < LINK_WAIT_MS, .link = link_status_text(),
                            .version = version, .alert = current_notice()};
        ui_from_menu(&last_view, &menu, &st);
        MapInput t = finger();
        video_begin();
        int hit = ui_draw(&last_view, &t, fade_shade(&menu_fade, platform_ms()));
        if (menu.screen == SCR_LOBBY) { // write the names into their texture now, not in a game frame
            const char *tag[APP_PLAYERS];
            const TagHead nowhere[APP_PLAYERS] = {0};
            for (int i = 0; i < APP_PLAYERS; i++) tag[i] = lobby.player[i].present ? lobby.player[i].tag : NULL;
            ui_draw_tags(tag, nowhere, (PicturePlace){0});
        }
        video_end();
        if (left_at) diag_event(DIAG_E_NOTE, (s32)(platform_ms() - left_at), 0, "from the game to the first menu picture: ms");
        left_at = 0;
        tapped = ui_keys(&last_view, hit, &menu);
        tapped_on = menu.screen;
        if (!shown) {
            start_step("start: ms for the first menu picture");
            for (int i = 0; i < steps; i++) diag_event(DIAG_E_NOTE, (s32)step[i].ms, 0, step[i].what);
            diag_event(DIAG_E_NOTE, (s32)(platform_ms() - started_at), 0, "menu can be used: ms since the start");
        }
        shown = true;
    }
    return act(a); // outside video_begin/end, because the keyboard takes over the screen
}

// Notes changes of state for the log. All of these are plain memory reads.
static void watch(void) {
    static int screen = -1, net = NIF_OFF, players, link = LINK_OFF, bars = -1;
    if (screen != (int)menu.screen) {
        diag_event(DIAG_E_APP_STATE, screen, menu.screen, "screen: from, to");
        screen = menu.screen;
    }
    if (nif_state() != NIF_OFF || net != NIF_OFF) {
        NifLobby l;
        int now = 0;
        nif_lobby(&l);
        for (int i = 0; i < APP_PLAYERS; i++) now |= l.player[i].present << i;
        if (net != (int)nif_state() || players != now) {
            net = nif_state(), players = now;
            diag_event(DIAG_E_LOBBY, net, players, "session: state, players");
        }
    }
    if (link != (int)link_state()) {
        diag_event(DIAG_E_NOTE, link, link_state(), "Debug link: from, to");
        link = link_state();
    }
    int b = osGetWifiStrength(); // 0 is also "not connected"
    if (b != bars) {
        diag_event(DIAG_E_WIFI, bars, b, b ? "Wi-Fi bars: from, to" : "Wi-Fi lost");
        bars = b;
    }
}

// --- Old 3DS ------------------------------------------------------------------

// The game is not made for it yet. This is an early test that measures how far away it is. Everything happens
// step by step on this thread, with a line in the log before each, and nothing goes on after a step that failed.

static bool old_play; // the game was chosen: it begins without the menu

// The menu's pictures, before anything that could fail for good: half a megabyte into ordinary memory, checked and given
// back. Without them the pages are plain.
static bool old_look(void) {
    const RomPart *art = &rom_plan.part[0];
    uint8_t *to = malloc(rom_plan.rom_size), is[20];
    int fd = to ? open(ROM_PATH, O_RDONLY) : -1;
    bool ok = fd >= 0;
    Sha1 sha;
    sha1_init(&sha);
    for (int i = 0; ok && i < art->count; i++) {
        const RomRange r = art->range[i];
        ok = lseek(fd, (off_t)r.at, SEEK_SET) == (off_t)r.at && read(fd, to + r.at, r.size) == (ssize_t)r.size;
        if (ok) sha1_update(&sha, to + r.at, r.size);
    }
    if (fd >= 0) close(fd);
    sha1_final(&sha, is);
    ok = ok && !memcmp(is, art->sha1, sizeof is) && ui_draw_art(to, rom_plan.rom_size);
    free(to); // everything was unpacked
    return ok;
}

static void old_failed(const char *code, const char *text) {
    char help[60];
    old3ds_log("PAGE %s: %s", code, text);
    snprintf(help, sizeof help, "Code %s. Please send old3ds.txt", code);
    page("The test cannot go on", text, "Back", NULL, KEY_A, help, KEY_B);
}

// The memory of the game, the speed of the card, then the ROM. False: a page has said why not.
static bool old_rom(void) {
    static bool measured;
    if (rom_at == ROM_READY) return true;
    if (!memory_there) {
        old3ds_step("memory map with Luma3DS");
        if (old3ds_pretend("E3")) {
            static char text[256];
            memory_message("svcMapProcessMemoryEx refused EWRAM at 02000000, result D8E007F6 (pretended)", text, sizeof text);
            no_memory = text;
        } else memory_there = memory_map();
        old3ds_done();
        if (!memory_there) {
            old3ds_log("%s", gamemem_error());
            old_failed("E3", no_memory);
            return false;
        }
        old3ds_log("copies of the memory areas: %s, page at address 0: %s. %s", gamemem_has_mirrors() ? "all" : "NOT ALL", gamemem_has_zero_page() ? "yes" : "NO",
                   gamemem_warning());
    }
    uint8_t *to = gamemem_rom(0x1000000);
    if (!measured && to) {
        UiView v;
        ui_page(&v, "Old 3DS test", "Measuring the SD card", NULL, NULL);
        show_view(&v, &no_touch, 0);
        old3ds_step("speed of the SD card");
        old3ds_card_speed(ROM_PATH, to);
        old3ds_done();
        measured = true;
    }
    old3ds_step("reading and checking the ROM");
    rom_begin();
    music_due = false; // with the menu
    video_forget_refreshes();
    while (rom_at == ROM_LOADING) {
        UiView v;
        if (!aptMainLoop()) return false;
        video_wait_refresh();
        input_scan();
        ui_page(&v, "Old 3DS test", "Loading the ROM", NULL, "Cancel");
        v.progress = romload_percent();
        MapInput t = finger();
        if (show_view(&v, &t, 0) & MK_B || input_down() & KEY_B) {
            romload_cancel();
            old3ds_log("cancelled");
            return false;
        }
        rom_poll();
    }
    old3ds_done();
    if (rom_at == ROM_READY) return true;
    old_failed("E4", rom_body);
    return false;
}

static void old_speed_test(void) {
    if (!old_rom()) return;
    old3ds_step("speed test");
    speedtest_page(&(SpeedGame){.rom = rom, .rom_size = rom_size, .old = true, .real = true});
    old3ds_done();
    for (int i = 0; i < speedtest_line_count(); i++) old3ds_log("  %s", speedtest_line(i));
    video_forget_refreshes();
}

// Returns when the game was chosen and everything for it is there. False: quit.
static bool old_start(void) {
    enum { SPEED, SINGLE, QUIT, ROWS };
    static const char *const label[ROWS] = {"SPEED TEST", "TRY SINGLE PLAYER", "QUIT"};
    static const char *const help[ROWS] = {"Two to three minutes. Please do this first", "The classic view. It will be slow", "Back to the HOME Menu"};
    int cursor = SPEED;
    show_black(0);
    old3ds_step("pictures of the menu");
    bool pictures = old_look();
    old3ds_done();
    if (!pictures) old3ds_log("none: the pages stay plain"), simple_look();
    have_look = true;
    old3ds_log("the first page");
    while (aptMainLoop()) {
        static UiView v;
        ui_page(&v, "Old 3DS test", "This is an early test. The game is made for the New 3DS and is not ready for this console.\n\n"
                "The speed test shows what is missing. Online play is not open here yet.", NULL, NULL);
        v.kind = UI_ROWS, v.rows = ROWS, v.cursor = cursor;
        for (int i = 0; i < ROWS; i++) snprintf(v.row[i].label, sizeof v.row[i].label, "%s", label[i]);
        snprintf(v.help, sizeof v.help, "%s", help[cursor]);
#ifdef AUTOTEST
        autotest_state(SCR_MESSAGE, false, 0, NULL);
#endif
        video_wait_refresh();
        input_scan();
        u32 d = input_down();
        MapInput t = finger();
        video_begin();
        int hit = ui_draw(&v, &t, 0);
        video_end();
        if (d & KEY_UP) cursor = (cursor + ROWS - 1) % ROWS;
        if (d & KEY_DOWN) cursor = (cursor + 1) % ROWS;
        bool chosen = d & KEY_A;
        if (hit >= UI_ROW && hit < UI_ROW + ROWS) cursor = hit - UI_ROW, chosen = true;
        if (d & KEY_START || (chosen && cursor == QUIT)) return false;
        if (!chosen) continue;
        old3ds_log("chosen: %s", label[cursor]);
        if (cursor == SPEED) old_speed_test();
        else if (old_rom()) return old_play = true;
        video_forget_refreshes();
    }
    return false;
}

static void run(void) {
    while (aptMainLoop()) {
        came_back();
        link_step();
        if (!link_ending && (menu.screen == SCR_GAME ? !g.online && !link_retry_at : platform_ms() >= link_retry_at)) link_apply(); // also when Wi-Fi came up later
        check_writes();
        config_step();
        log_clock((uint32_t)platform_ms(), menu.screen == SCR_GAME ? frame_now() : 0);
        watch();
#ifdef AUTOTEST
        if (menu.screen != SCR_GAME) autotest_state(menu.screen, false, 0, NULL);
#endif
        if (menu.screen == SCR_GAME) {
            diag_frame_begin(frame_now());
            play_refresh();
            diag_frame_end();
#ifdef AUTOTEST
            AppPicture seen;
            app_picture(&seen);
            if (menu.screen == SCR_GAME) autotest_state(SCR_GAME, g.asking && !g.online, frame_now(), seen.pixels);
#endif
        } else {
            if (!look_wait()) return;
            rom_poll();
            if (old_play) {
                old_play = false;
                ui_black(&last_view, 0);
                menu.screen = SCR_GAME;
                act(ACT_PLAY_SINGLE);
                continue;
            }
            if (rom_at == ROM_BAD ? !rom_problem() : !menu_frame()) return;
        }
    }
}

int main(void) {
    started_at = step_from = platform_ms();
    bool is_new = platform_is_new3ds();
    old_model = !is_new;
    if (old_model) old3ds_begin(), old3ds_step("screens");
    if (is_new) osSetSpeedupEnable(true); // 804 MHz and L2 cache
    if (is_new) rom_begin(); // first of all: everything up to run() goes on beside it
    if (!video_init() || !ui_draw_init() || (old_model && old3ds_pretend("E1"))) {
        if (old_model) old3ds_done(), old3ds_plain_page("E1", "There was no memory for the screens.", "old3ds.txt"), old3ds_end("E1");
        romload_cancel();
        ui_draw_exit();
        video_exit();
        return 1;
    }
    if (old_model) {
        old3ds_done();
        if (!old_start()) {
            romload_cancel();
            ui_draw_exit();
            video_exit();
            old3ds_end("left from the first page");
#ifdef AUTOTEST
            autotest_end();
#endif
            return 0;
        }
        have_look = false; // now with the pictures of the ROM
        old3ds_step("everything else for the game");
    }
    show_black(0);
    start_step("start: ms for the screens");
    mkdir("sdmc:/3ds", 0777);
    mkdir(DIR, 0777);
    char raw[CONFIG_TEXT_MAX];
    size_t len;
    config_defaults(&cfg);
    if (file_load(CONFIG_PATH, raw, sizeof raw, &len) == FILE_OK) config_parse(&cfg, raw, len);
    if (old_model) cfg.picture = PICTURE_BIG, cfg.late_input = false; // never written to the card, see save_config()

    static const uint8_t build[16] = BUILD_ID;
    int n = app_is_stub ? snprintf(version, sizeof version, "Test pattern") : snprintf(version, sizeof version, "Version %d", APP_VERSION);
    snprintf(version + n, sizeof version - (size_t)n, ", build %02x%02x%02x%02x", build[0], build[1], build[2], build[3]);
    menu_init(&menu);
    link_question_init(&pairing);
    start_step("start: ms for the settings");
    diag_start();
    start_step("start: ms for the diagnostics");
    sound_notice = sound_init();
    platform_hooks_init(); // after that: the newest one is called first, and the sound has to fade before it is stopped
    start_step("start: ms for sound");
    diag_event(DIAG_E_NOTE, sound_notice != NULL, 0, "sound: 1 = off");
    diag_event(DIAG_E_NOTE, !app_is_stub, CONFIG_PICTURE, "wide view: 1 = from the game library; default picture: 0 wide, 1 classic 1.5x, 2 classic 1x");
    if (!writer_init()) notice("Saving will not work: not enough memory.");
    if (old_model) {
        old3ds_done();
        if (sound_notice) old3ds_log("%s", sound_notice);
        menu_music_start(rom, rom_size);
    }

    run();
    if (old_model) old3ds_log("left the menu or closed");
#ifdef AUTOTEST
    autotest_note("quitting");
#endif

    // Reached by START in the menu, and when the system closes the program.
    if (menu.screen == SCR_GAME) play_stop(NULL);
    else end_session();
    net_close_now();
    link_stop();
    network_down(NET_FOR_LINK);
    platform_hooks_exit();
    work_finish();
    writer_flush();
    writer_failed();
    config_step();
    writer_exit();
    sound_exit();
    romload_cancel();
    diag_shutdown();
    ui_draw_exit();
    map_draw_exit();
    gamemem_rom_free(rom);
    video_exit();
    if (is_new) osSetSpeedupEnable(false);
    old3ds_end("closed as it should be");
#ifdef AUTOTEST
    autotest_end();
#endif
    return 0;
}

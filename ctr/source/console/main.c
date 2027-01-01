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
#include "../paints.h"
#include "../pacing.h"
#include "../roms.h"
#include "../savetrack.h"
#include "../ui/ui_pause.h"
#ifdef REAL_GAME
#include "../ui/collection_cn.h"
#include "../ui/game_select_cn.h"
#include "../ui/hud_cn.h"
#include "../ui/minigame_cn.h"
#include "../ui/pause_map_cn.h"
#include "../ui/story_cn.h"
extern int PortCollectionField(void);
#endif
#include "../dropped.h"
#include "../waiting.h"
#include "build_id.h"
#include "diag.h"
#include "gamemem.h"
#include "input.h"
#include "log_draw.h"
#include "map_draw.h"
#include "memlog.h"
#include "menu_music.h"
#include "old3ds.h"
#include "platform.h"
#include "romload.h"
#include "screens.h"
#include "sound.h"
#include "speedtest_ctr.h"
#include "uds_link.h"
#include "uds_test.h"
#include "ui_draw.h"
#include "update_ctr.h"
#include "video.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

u32 __stacksize__ = 0x40000;

_Static_assert(KEY_A == 1 && KEY_B == 2 && KEY_SELECT == 4 && KEY_START == 8 && KEY_DRIGHT == 0x10 && KEY_DLEFT == 0x20 &&
                   KEY_DUP == 0x40 && KEY_DDOWN == 0x80 && KEY_R == 0x100 && KEY_L == 0x200 &&
                   (u32)KEY_CPAD_RIGHT == 1u << 28 && (u32)KEY_CPAD_LEFT == 1u << 29 && (u32)KEY_CPAD_UP == 1u << 30 &&
                   (u32)KEY_CPAD_DOWN == 1u << 31,
               "keys_to_gba() relies on this order");
_Static_assert(BUTTONS_ALL == (0x3FF | KEY_X | KEY_Y | KEY_ZL | KEY_ZR) && KEY_X == 0x400 && KEY_Y == 0x800 && KEY_ZL == 0x4000 && KEY_ZR == 0x8000,
               "so do the names in buttons.c");

#define DIR "sdmc:/3ds/katam"
#define ROM_PATH DIR "/katam.gba"
#define CONFIG_PATH DIR "/config.txt"
#define DIAG_DIR DIR "/diag"
// Single player goes from the list straight to START GAME, and back from there to the list. 0: by way of the original's
// title screen and its page with three files.
#define SKIP_FILE_SELECT 1
#define SAVE_DIR DIR "/saves"
static const OldSaves old_saves = {.single = DIR "/single.sav", .hosted = DIR "/online.sav", .joined = DIR "/online-guest.sav"};

static Config cfg;
static Menu menu;
static bool old_model; // an Old 3DS
static bool as_old;    // this game runs on a New 3DS as slowly as on an Old one, see old_wanted()
#define OLD_ROLLBACK 8 // frames that an Old 3DS can roll back
#define OLD_TOLD 4 // what it tells the others: a console that can go back further then runs ahead of it, and it has less to correct
static bool slow(void) { return old_model || as_old; }
static uint8_t *rom;
static size_t rom_size;
static uint8_t rom_sha1[20];
static bool have_map; // else the bottom screen shows buttons in play
static const char *sound_notice, *last_run; // shown while in the menus
static u64 sound_notice_until;
static char notice_text[160];
static u64 notice_until, link_retry_at;

static bool notice_trouble;   // it is about a problem
static uint8_t notice_dropped; // it is about these players

static void tell(const char *s) {
    snprintf(notice_text, sizeof notice_text, "%s", s);
    notice_until = platform_ms() + 6000;
    notice_trouble = false, notice_dropped = 0;
}
static void notice(const char *s) { tell(s), notice_trouble = true; }

static const char save_trouble[] = "无法保存。\n请检查 SD 卡是否已插入、已满或锁定。";
static const char no_longer_same[] = "联机失步，无法保存。\n请退出后重试。";
static char unsaved[60]; // why nothing is saved, for the rest of this game. "": it is
static u64 unsaved_until; // it is told for a while, and again with the question whether to leave
static bool save_lost; // since a save could not be written, until one was

static const char *current_notice(void) {
    if (platform_ms() < notice_until) return notice_text;
    if (menu.screen == SCR_GAME) return save_lost ? save_trouble : unsaved[0] && platform_ms() < unsaved_until ? unsaved : NULL;
    if (menu.screen == SCR_MAIN && last_run) return last_run;
    // A missing DSP must not permanently cover save details or the lobby.
    if (menu.screen == SCR_MAIN && sound_notice && !sound_notice_until) sound_notice_until = platform_ms() + 10000;
    return menu.screen == SCR_SETTINGS || (menu.screen == SCR_MAIN && platform_ms() < sound_notice_until) ? sound_notice : NULL;
}

// Settings are written when the writer is free, so that changing one in play never waits.
static bool config_waiting;

static void save_config(void) { config_waiting = true; }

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

static bool look_due, change_due; // waiting for their turn
static void saves_look(void), saves_shown(void), change_run(void), change_told(void);

static bool work_busy(void) { return work.run != NULL || look_due || change_due; }

// For every picture, so that the work goes on wherever the main thread is waiting.
static void work_poll(void) {
    if (!work.run && change_due) change_due = false, work_begin(change_run, change_told);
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
static u64 took_long(const char *what, u64 from) {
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
    if (b && b_key != KEY_B) v.button[a ? 1 : 0].key = b_key == KEY_X ? 'X' : 'S';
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
        k = ((m & MK_A ? KEY_A : 0) | (m & MK_B ? KEY_B : 0) | (m & MK_START ? KEY_START : 0) | (m & MK_X ? KEY_X : 0)) & keys;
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
    old3ds_log("begin  memory map with Luma3DS");
    no_memory = gamemem_init();
    if (old3ds_pretend("E3")) {
        static char text[256];
        memory_message("svcMapProcessMemoryEx refused EWRAM at 02000000, result D8E007F6 (pretended)", text, sizeof text);
        no_memory = text;
    }
    old3ds_log("done   memory map: %s", no_memory ? gamemem_error() : *gamemem_warning() ? gamemem_warning() : "good");
    return !no_memory;
}

// For the pages of the few errors that an Old 3DS is most likely to have. NULL on a New one.
static const char *old_code(const char *code) {
    static char help[60];
    if (!old_model) return NULL;
    old3ds_log("PAGE %s", code);
    snprintf(help, sizeof help, "Code %s. Details in old3ds.txt", code);
    return help;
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
        page("启动错误", no_memory, NULL, "退出", KEY_START, old_code("E3"), 0);
        return false;
    }
    u32 k = page("ROM 错误", rom_body, "重试", "退出", KEY_START, app_is_stub ? "Y: go on without it" : old_code("E4"),
                 app_is_stub ? KEY_Y : 0);
    if (k & KEY_Y) rom_at = ROM_READY;
    else if (k & KEY_A) have_look = false, rom_begin();
    return k & (KEY_A | KEY_Y);
}

// --- Debug link ---------------------------------------------------------------

static bool link_ending; // it was told to stop

static bool local_wireless(void) { // it is on, or about to be
    if (uds_link_state() != UDS_OFF || menu.screen == SCR_NEAR) return true;
    return (menu.screen == SCR_CONNECTING || menu.screen == SCR_LOBBY || menu.screen == SCR_ROOM) && menu.way != NIF_INTERNET;
}

static void link_apply(void) {
    link_retry_at = platform_ms() + 5000;
    if (link_ending || local_wireless() || cfg.mac_link == (link_state() != LINK_OFF)) return; // local wireless has the hardware for itself
    u64 t = svcGetSystemTick();
    if (!cfg.mac_link) link_ending = true;
    else if (!network_up(NET_FOR_LINK)) link_start();
    took_long("debug link: us to start it", t);
}

// Its thread may be in the middle of something, or in a call that needs long after sleep. Nobody waits for
// it: this is called every frame. Only then may the network go down.
static void link_step(void) {
    if (!link_ending || !link_stop_within(0)) return;
    link_ending = false;
    network_down(NET_FOR_LINK);
    link_retry_at = 0; // on again, if it was only for HOME, sleep or local wireless
}

static bool link_out_of_the_way(uint32_t ms) { // for local wireless
    if (!network_used(NET_FOR_LINK)) return true;
    link_ending = true;
    if (!link_stop_within(ms)) return false;
    link_step();
    return true;
}

// --- Playing ----------------------------------------------------------------

typedef struct {
    bool again;      // the bottom screen showed something else
    bool ignore;     // this touch began on another view
    bool half, skip; // draw it only every second frame; not this one
    // this second
    uint32_t frames, slow_seconds;
    u64 since;
    float sum_us, worst_us;
} MapView;

// Of the last 10 seconds, for the log
typedef struct {
    uint64_t since, replay_ticks;
    int replays, rollbacks, deepest, still;
    LeftOut had;
} Judged;

static struct {
    bool room; // not a game but the collection room
    bool online, asking; // asking: "Leave the current game?" is shown
    int answer;    // the one with the star, 0 = Yes. Only a paused game has it
    u32 swallowed; // buttons that answered and are still down: not for the game
    bool log_view; // on the bottom screen: the log instead of the map. Every game begins with the map
    SaveEntry save; // the save that is played. id 0: it is on another console, and nothing is written here
    bool unborn;    // a new save that is not on the card yet, for a game alone
    bool new_save;  // the same, also as a host
    int leader;     // online: the slot of the player who has it
    SaveTrack track;
    uint8_t *saved, *copy, *past; // past: online only
    NifLobby lobby;
    Dropped dropped; // who was named to the player
    Waiting waiting;
    int waits; // as UiOver.waiting
    NifStats net;
    Pacer pacer;
    LateStart late;
    uint32_t frames, work_us;
    bool worked; // the last refresh ran a frame, so work_us is new
    LeftOut left_out; // the picture of a frame that came after a rollback
    u64 decided; // when it was decided about the picture of this refresh
    Judged judged;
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
// without the netcode having to know about diagnostics. A picture that is left out (pacing.h) is left out here:
// the frame itself, its sound and the player's buttons in it are the same.
static void run_timed(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags) {
    const uint32_t replay = APP_NO_VIDEO | APP_NO_AUDIO;
    enum diag_timer t = (flags & replay) == replay ? DIAG_T_REPLAY : DIAG_T_SIM;
#ifdef AUTOTEST
    autotest_frame();
#endif
    const u64 begun = svcGetSystemTick();
    if (t == DIAG_T_REPLAY) g.left_out.replays++;
    else if (!(flags & APP_NO_VIDEO)) {
        g.decided = begun;
        if (slow() && leave_out(&g.left_out, (uint32_t)(ms_since(video_refreshed_at()) * 1000.0f))) flags |= APP_NO_VIDEO;
    }
    diag_timer_start(t);
    app_run_frame(keys, cpu_mask, flags);
    diag_timer_stop(t);
    if (t == DIAG_T_REPLAY) g.judged.replays++, g.judged.replay_ticks += svcGetSystemTick() - begun;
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

// Local wireless and the internet cannot use the hardware together: the one ends before the other begins.
static bool near_on; // looking for games nearby

static void near_end(void) {
    near_on = false;
    nif_scan_stop();
    if (!net_closing) net_closing_since = platform_ms();
    net_closing = true;
}

// After HOME, sleep or the keyboard. Also right before a session begins: what was earlier is no reason to end it.
static void came_back(void) {
    if (!platform_resumed()) return;
    net_drop();
    if (near_on) near_end(); // begins again if it is still wanted
    link_ending = network_used(NET_FOR_LINK); // sockets do not survive sleep
    if (menu.screen == SCR_GAME || menu.screen == SCR_ROOM) restart_timing(), g.map.again = true;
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

// The saves. The writer's thread reads them into the list that the menu does not have.
static SaveList lists[2], *looked = &lists[0], *looking = &lists[1];
static bool saves_known; // looked is what the card has. Nobody else writes there
static u32 look_ms;
static void saves_look(void) {
    u64 since = platform_ms();
    savelist_look(SAVE_DIR, &old_saves, looking);
    look_ms = (u32)(platform_ms() - since);
}
static void saves_swap(void) {
    SaveList *l = looked;
    looked = looking, looking = l;
    diag_event(DIAG_E_NOTE, looked->count, looked->unreadable | looked->incomplete << 1, "saves: how many; 1 = card not readable, 2 = card full");
    diag_event(DIAG_E_NOTE, (s32)look_ms, 0, "saves: ms to read the list");
    saves_known = !looked->unreadable && !looked->incomplete;
}
static void saves_shown(void) {
    saves_swap();
    if (!look_due) menu_saves(&menu, looked); // else they are looked at once more
}
// The menu wants the list: at once if it is known, else as soon as it has been read.
static void saves_wanted(void) {
    if (saves_known && !work_busy()) menu_saves(&menu, looked);
    else if (work.run != saves_look) look_due = true;
}
// Read before anybody asks, right after the first picture of the menu, while the rest of the ROM is still being read.
static void saves_ahead(void) {
    static bool done;
    if (!done && !work_busy()) done = true, look_due = !saves_known;
}

static struct { SaveDo what; int id; char name[SAVE_NAME_MAX + 1]; SaveEntry made; SaveResult result; } change;
static void change_run(void) {
    if (change.what == SAVE_RENAME) change.result = savelist_rename(SAVE_DIR, change.id, change.name);
    else if (change.what == SAVE_COPY) change.result = savelist_copy(SAVE_DIR, looked, change.id, &change.made);
    else change.result = savelist_delete(SAVE_DIR, change.id) ? SAVE_DONE : SAVE_NOT_WRITTEN;
    saves_look();
}
static void change_told(void) {
    diag_event(DIAG_E_NOTE, change.what, change.result, "save changed: 0 = name, 1 = copy, 2 = deleted; result, 0 = done");
    saves_swap();
    if (!look_due) menu_save_done(&menu, looked, change.result, change.made.id);
}
static void change_begin(void) {
    memset(&change, 0, sizeof change);
    change.what = menu.save_do, change.id = menu.save_edit;
    snprintf(change.name, sizeof change.name, "%s", menu.save_name);
    change_due = true;
}

// The save that a game begins with, read while the picture fades out or the lobby waits.
static struct {
    uint8_t *data; // of KATAM_SAVE_SIZE
    int chosen;    // Menu.save_id
    bool online, stale; // stale: the lobby it was for was left
    SaveEntry save;
    const char *trouble;
} begin;

static void begin_read(void) {
    SaveResult r = SAVE_DONE;
    if (!begin.data) {
        begin.trouble = "内存不足，请重启主机。";
        return;
    }
    memset(begin.data, 0xFF, KATAM_SAVE_SIZE);
    if (begin.chosen != SAVE_NEW) r = savelist_load(SAVE_DIR, begin.chosen, begin.data);
    // Its number is only free if the whole list was read, and the first write replaces whatever has that number.
    else if (looked->unreadable || !begin.save.id) r = SAVE_NOT_READ;
    if (r == SAVE_DONE && begin.online && !save_for_session(begin.data)) r = SAVE_IS_DAMAGED;
    begin.trouble = r == SAVE_DONE ? NULL : r == SAVE_IS_DAMAGED ? "此存档已损坏。" : r == SAVE_NOT_READ
                  ? "无法读取存档，请检查 SD 卡。" : "无法写入 SD 卡，请检查剩余空间。";
}

static void begin_save(bool online, void (*then)(void)) {
    memset(&begin, 0, sizeof begin);
    begin.online = online, begin.chosen = menu.save_id;
    if (begin.chosen == SAVE_NEW) savelist_new(looked, &begin.save);
    else begin.save = menu.save;
    begin.save.order = looked->next_order;
    begin.data = malloc(KATAM_SAVE_SIZE);
    work_begin(begin_read, then);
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
#define HASH_PARTS APP_HASH_PARTS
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
    if (!diag_wait) notice("内存不足，无法生成问题报告。");
    diag_pause(1); // until a game runs
}

// The log looks through its folder on another thread, so its news comes later. For each menu frame.
static void diag_news(void) {
    int ready = diag_wait ? diag_ready() : 0;
    if (!ready) return;
    diag_wait = false;
    if (ready < 0) notice("无法写入问题报告，请检查 SD 卡是否已满或锁定。");
    else if (diag_last_run_failed())
        last_run = "上次游戏未正常退出。\n报告: /3ds/katam/diag";
}

static void diag_play(const AppInit *in) {
    char settings[120];
    int n = snprintf(settings, sizeof settings, "picture=%s\nlate_input=%d\none_file=%d\n", picture_key[cfg.picture], cfg.late_input, in->one_file);
    if (in->colour) snprintf(settings + n, sizeof settings - (size_t)n, "colours=%d,%d,%d,%d\n", in->colour[0], in->colour[1], in->colour[2], in->colour[3]);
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
    platform_set_online(false);
}

// After a rollback the other Kirbys glide to their corrected place. Drawing only; the tags follow.
extern void PpuGlideSet(bool on) __attribute__((weak));
extern void PpuGlideOffset(int kirby, int *dx, int *dy) __attribute__((weak));

static void name_players(void) {
    const char *tag[APP_PLAYERS];
    for (int i = 0; i < APP_PLAYERS; i++) tag[i] = g.lobby.player[i].present ? g.lobby.player[i].tag : NULL;
    save_names(g.save.who, sizeof g.save.who, tag, APP_PLAYERS);
}

static void game_over(bool online, const char *why) {
    if (menu_game_over(&menu, online, why) & ACT_LOOK) saves_wanted();
}

static void play_start(bool online) {
    char err[160] = "内存不足，请重启主机。";
    size_t size = app_sram_size();
    u64 t = svcGetSystemTick();
    update_out_of_the_way(500);
    menu_music_stop(); // it uses the memory of the game
    memset(&g, 0, sizeof g);
    last_view.ask = false; // it fades out, and nobody can answer any more
    g.online = online;
    g.drag_y = -1;
    g.tapped = -1;
    scroll_reset(&g.scroll);
    log_draw_reset();
    g.saved = malloc(size);
    g.copy = online ? malloc(size) : begin.data;
    unsaved[0] = 0;
    AppInit in = {.rom = rom, .rom_size = rom_size, .online = online, .player_mask = 1};
    g.past = online ? malloc(SAVEPAST_COUNT * size) : NULL;
    bool ok = g.saved && g.copy && (g.past || !online);
    NifStart st;
    if (ok && online) {
        ok = nif_start_info(&st);
        if (!ok) snprintf(err, sizeof err, "%s", nif_last_error()[0] ? nif_last_error() : "无法开始游戏。");
        nif_lobby(&g.lobby);
        dropped_begin(&g.dropped);
        g.waiting = (Waiting){0}, g.waits = 0;
        if (ok && st.save_len != size) {
            snprintf(err, sizeof err, "房主的存档已损坏。");
            ok = false;
        }
        if (ok) {
            in.sram = st.save, in.sram_size = size, in.seed = st.seed;
            in.player_mask = st.player_mask, in.local_slot = (uint8_t)st.local_slot, in.colour = st.colour;
            g.leader = g.lobby.leader_slot;
            ui_kirbys(st.colour, 0);
            if (g.leader == st.local_slot) g.save = begin.save, g.new_save = begin.chosen == SAVE_NEW, name_players();
        }
    } else if (ok) {
        ok = !begin.trouble;
        if (!ok) snprintf(err, sizeof err, "%s", begin.trouble), saves_known = false;
        g.save = begin.save, g.save.who[0] = 0;
        g.unborn = g.new_save = begin.chosen == SAVE_NEW;
        if (!g.unborn) in.sram = g.copy, in.sram_size = size;
        in.one_file = SKIP_FILE_SELECT;
#ifdef AUTOTEST
        if (autotest_title) in.one_file = false;
#endif
    }
    t = took_long("start: us before the game", t);
    if (old_model) old3ds_step("the game starts");
    ok = ok && app_init(&in, err, sizeof err);
    t = took_long("start: us for the game", t);
    diag_event(DIAG_E_NOTE, online ? in.player_mask : 0, (s32)in.seed, ok ? "game start: people, seed" : "game start failed");
    if (old_model) old3ds_done(), old3ds_log("%s", ok ? "the game runs" : err), old3ds_play_begin();
    if (!ok) {
        free(g.saved);
        free(g.copy);
        free(g.past);
        begin.data = NULL;
        if (online) end_session();
        game_over(online, err);
        fade_begin(&menu_fade, false);
        menu_music_start(rom, rom_size);
        return;
    }
    if (!online) begin.data = NULL; // it is g.copy now
    savetrack_init(&g.track, g.saved, g.copy, size, app_sram());
    if (online) savetrack_online(&g.track, g.past, sram_version(), app_sram());
    map_draw_reset();
    g.map = (MapView){.again = true, .ignore = true, .since = svcGetSystemTick()};
    fade_out_from(&g.lobby_fade, &menu_fade);
    playing = true;
    last_run = NULL;
    diag_play(&in);
    platform_set_online(online);
    sound_start(app_audio_rate());
    g.fps_since = svcGetSystemTick();
    app_wide_set(cfg.picture == PICTURE_WIDE);
    if (PpuGlideSet) PpuGlideSet(online);
    if (online) pause_init(), g.swallowed = input_held(); // START, which began the game, would open the help page in it
    video_forget_picture();
    took_long("start: us after the game", t);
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
        notice("无法保存设置。\n请检查 SD 卡是否已满或锁定。");
    } else if (playing) {
        savetrack_failed(&g.track, frame_now());
        save_lost = true;
    }
    g.header_age = 0;
}

static bool submit_save(void) {
    if (!g.save.id) return true;
    // The game prepares a blank cartridge as soon as it sees one. That alone is no save to put into the list.
    if (g.unborn && !save_has_game(g.copy)) return true;
    g.save.when = time(NULL);
    if (!writer_submit_save(SAVE_DIR, &g.save, g.copy)) return false;
    g.unborn = g.new_save = false;
    return true;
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
        if (!(page("未保存", "SD 卡已满或已锁定吗？", "重试", "仍要退出", KEY_X, NULL, 0) & KEY_A)) return;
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
    char left[120];
    snprintf(left, sizeof left, "pictures left out: %lu, most refreshes in a row %lu; drawn as there was room: %lu, too late %lu",
             g.left_out.all, g.left_out.most, g.left_out.fitted, g.left_out.late);
    autotest_note(left);
#endif
    if (g.online && slow()) diag_event(DIAG_E_NOTE, (s32)g.left_out.all, (s32)g.left_out.most, "pictures left out after rollbacks: in all, most refreshes in a row");
    diag_pause(1);
    left_at = platform_ms();
    if (g.online) end_session();
    play_fade_out();
    sound_stop();
    black_until_written();
    if (g.save.id) saves_known = false; // the game has changed one
    u64 t = svcGetSystemTick();
    check_writes();
    bool unwritten = savetrack_finish(&g.track, frame_now(), frame_confirmed(), app_sram());
    diag_session_end(why ? "ended" : "left the game");
    t = took_long("end: us to close the log", t);
    playing = false;
    if (PpuGlideSet) PpuGlideSet(false);
    app_exit();
    map_draw_reset();
    took_long("end: us for the game", t);
    if (unwritten && g.save.id) write_or_ask();
    save_lost = false;
    free(g.saved);
    free(g.copy);
    free(g.past);
    g.saved = g.copy = g.past = NULL;
    fade_begin(&menu_fade, false);
    menu_music_start(rom, rom_size);
    menu.unborn = g.new_save;
    game_over(g.online, why);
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
    case DIAG_REPORT_SAVING: return "保存中...";
    case DIAG_REPORT_SAVED: return "已保存";
    case DIAG_REPORT_FAILED: return "未保存";
    default: return "不可用";
    }
}

// Two lines of numbers above the log.
static uint32_t free_kb(void) { // of the heap: also what malloc() has not claimed yet
    return (envGetHeapSize() - (u32)mallinfo().uordblks) / 1024;
}

static const char *log_header(void) {
    static char s[200];
    SoundStats a = sound_stats();
    uint32_t kb = free_kb();
    int n = snprintf(s, sizeof s, "%.1f fps  cpu %.1f gpu %.1f late %.1f ms  missed %lu/%lu  free %lu.%lu MB\n", g.fps, g.cpu_ms, video_gpu_ms(),
                     g.late_ms, g.cpu_misses, g.gpu_misses, kb / 1024, kb % 1024 * 10 / 1024);
    if (g.online)
        n += snprintf(s + n, sizeof s - (size_t)n, "ping %d  rollback %d/%d  stalls %lu  left out %lu  behind %lu  %+d ppm  ", g.net.ping_ms, g.net.rollback_last,
                      g.net.rollback_max, g.net.stalls, g.left_out.all, g.net.frame - g.net.confirmed, g.net.speed_ppm);
    snprintf(s + n, sizeof s - (size_t)n, "sound %.0f ms, gaps %lu", a.level_ms, a.gaps);
    return s;
}

static void draw_nametags(PicturePlace place) {
    const char *tag[APP_PLAYERS] = {0};
    TagHead head[APP_PLAYERS] = {0};
    uint8_t colour[APP_PLAYERS];
    for (int i = 0; i < APP_PLAYERS; i++) {
        AppPlayerPos p;
        colour[i] = g.lobby.player[i].colour;
        tag[i] = name_here(&g.lobby, g.net.cpu_mask, i);
        if (!app_player_pos(i, &p)) continue;
        int dx = 0, dy = 0;
        if (PpuGlideOffset) PpuGlideOffset(i, &dx, &dy);
        head[i] = (TagHead){p.x + dx, p.y + dy, p.visible};
    }
    ui_draw_tags(tag, colour, head, place);
    // Not in the moment in which the CPU has taken over already.
    if (g.waits < 0 || (g.waits && people_here(&g.lobby, g.net.cpu_mask) >> (g.waits - 1) & 1))
        ui_draw_waiting(g.waits > 0 ? g.waits - 1 : -1, place); // the player looks here, not at the bottom screen
}

static UiOver over_now(void) {
    const char *say = current_notice();
    const bool own = say == notice_text; // else it is about a save that failed
    return (UiOver){.lobby = g.online ? &g.lobby : NULL, .cpu_mask = g.net.cpu_mask, .hosting = g.online && menu.way == NIF_LOCAL_HOST, .saving = g.save.id != 0 && !g.track.stopped,
                    .ask = g.asking, .cursor = g.asking && !g.online ? g.answer : -1, .notice = say,
                    .trouble = !own || notice_trouble, .dropped = own ? notice_dropped : 0, .waiting = g.online ? g.waits : 0};
}

static void ask_to_leave(void) {
    menu_sound_play(MENU_OK);
    g.asking = true, g.answer = 1;
    if (unsaved_until < platform_ms() + 8000) unsaved_until = platform_ms() + 8000;
}

// Without a map: the players and two buttons, or the question. black > 0: the picture is fading.
static void draw_play_bottom(const MapInput *touch, float black) {
    static UiView v;
    static bool faded;
    if (g.room) {
        ui_room(&v, &g.lobby, cfg.button[1], current_notice());
    } else if (g.asking) {
        const UiOver o = over_now();
        ui_leave(&v, &o);
    } else {
        ui_players(&v, g.online ? &g.lobby : NULL, g.net.cpu_mask, g.net.ping_ms, report_label(), NULL, current_notice());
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
    m->skip = m->half && !m->skip && !m->again && !g.asking;
    if (m->skip) return;
    touchPosition t = {0};
    bool down = input_held() & KEY_TOUCH;
    if (down) input_touch(&t);
    else m->ignore = false;
    const MapInput in = {down && !m->ignore, (int16_t)t.px, (int16_t)t.py}, none = {0};
    MapPlayers who = {.people = 1};
    uint8_t colour[APP_PLAYERS];
    if (g.online) {
        who.people = people_here(&g.lobby, g.net.cpu_mask);
        who.local = (uint8_t)g.lobby.local_slot;
        for (int i = 0; i < APP_PLAYERS; i++) who.tag[i] = name_here(&g.lobby, g.net.cpu_mask, i), colour[i] = g.lobby.player[i].colour;
        who.colour = colour;
    }
    static UiView v;
    const UiOver o = over_now();
    bool over;
    ui_over(&v, &o);
    u64 start = svcGetSystemTick();
    int tapped = ui_draw_over(&v, &in, &over);
    map_draw(g.asking ? &none : &in, &who, m->again || over);
    map_measure(ms_since(start) * 1000.0f);
    if (over) {
        if (g.asking) box(0, 0, 320, 240, C2D_Color32(0, 0, 0, 90));
        ui_draw_over_show();
    }
    m->again = over; // to take it away again
    if (g.asking && tapped != UI_NOTHING) g.tapped = tapped == UI_BUTTON ? 0 : 1; // beside the question means No
    if (map_leave_tapped() && !g.asking) ask_to_leave();
}

static void report(void) {
    diag_report("button"); // returns at once; a bundle is written in the background
    g.reported_until = platform_ms() + 2000;
}

static bool log_touch(void) {
    touchPosition t;
    if (touched(LOG_REPORT_X, LOG_BOTTOM, LOG_REPORT_W, 32)) menu_sound_play(MENU_OK), report();
    if (touched(LOG_LEAVE_X, LOG_BOTTOM, LOG_LEAVE_W, 32)) ask_to_leave(), g.map.ignore = true; // the finger is over the new buttons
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
    g.swallowed &= input_held();
    return keys_to_gba(keys_chosen(seen & ~g.swallowed, cfg.button));
}

// The question by buttons, while the game is paused. Online it goes on and they are the Kirby's.
static void answer_keys(void) {
    const u32 down = input_down();
    if (down & (KEY_LEFT | KEY_RIGHT) && g.answer != !(down & KEY_LEFT)) g.answer = !g.answer, menu_sound_play(MENU_CURSOR);
    if (down & (KEY_A | KEY_B)) g.tapped = down & KEY_B ? 1 : g.answer, g.swallowed = down & (KEY_A | KEY_B);
}

// Buttons for the shell itself. True if the player leaves.
static bool shell_buttons(void) {
#ifdef AUTOTEST
    if (autotest_picture >= 0) { // a script changes the picture during a game, a player only in the settings
        cfg.picture = (PictureSize)autotest_picture;
        autotest_picture = -1;
        app_wide_set(cfg.picture == PICTURE_WIDE); // from the next frame on
        // Rooms entered from now on go by the new picture (single play), so a replay has to change with it. The text is what tools/diag.py looks for.
        diag_event(DIAG_E_NOTE, (s32)frame_now(), cfg.picture == PICTURE_WIDE, "picture changed: before this frame, 1 = wide");
    }
#endif
    if (g.log_view && !g.asking) return log_touch();
    return false;
}

// What was tapped on draw_play_bottom(). True if the player leaves.
static bool bottom_buttons(void) {
    int b = g.tapped;
    g.tapped = -1;
    if (b < 0) return false;
    if (!g.asking) {
        if (b == 0) menu_sound_play(MENU_OK), report();
        else ask_to_leave(); // plays the sound itself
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

// The game cannot go on before the others' inputs are here. Rather than give the whole refresh away, look again every
// millisecond for a while: an Old 3DS starts its work right at the refresh and has most of it still ahead. A New one has
// slept past LOOK_AGAIN_US already (late start), so nothing changes for it. The netcode is not asked meanwhile and
// counts one wait as before. The buttons are read afterwards, so they only get fresher. Counts as waiting, not as work.
#define LOOK_AGAIN_US 6000
static u64 look_ticks; // ticks of this refresh spent here

static void look_again(void) {
    if (!nif_must_wait()) return;
    const u64 begun = svcGetSystemTick();
    while (nif_must_wait() && ms_since(video_refreshed_at()) * 1000.0f < LOOK_AGAIN_US) {
        diag_timer_start(DIAG_T_IDLE);
        svcSleepThread(1000 * 1000);
        diag_timer_stop(DIAG_T_IDLE);
        net_poll();
    }
    look_ticks += svcGetSystemTick() - begun;
}

// Runs one game frame with the newest buttons. False if online play has to wait.
static bool simulate(uint32_t flags) {
    if (g.online) net_poll(), look_again(); // remote inputs first, own buttons last
#ifdef AUTOTEST
    autotest_next(frame_now());
#endif
    uint16_t own = read_buttons();
    if (g.online) {
        bool ran = nif_advance(own, flags, &net_game);
        nif_stats(&g.net);
        savetrack_look(&g.track, g.net.frame, g.net.confirmed);
        if (g.net.desyncs && !g.track.stopped) { // the consoles play different games: none of them is the group's any more
            savetrack_stop(&g.track);
            snprintf(unsaved, sizeof unsaved, "%s", no_longer_same);
            unsaved_until = platform_ms() + 12000;
            menu_sound_play(MENU_ERROR);
            save_lost = false;
            g.header_age = 0;
        }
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

// Into the picture itself: the name is as large as the game's letters and fades with them.
static void draw_who_paused(const AppPicture *p) {
    AppPause who;
    if (app_pause && app_pause(&who) && people_here(&g.lobby, g.net.cpu_mask) >> who.who & 1) pause_draw(p, &who, g.lobby.player[who.who].tag);
}

static void draw_play(bool fresh) {
    diag_timer_start(DIAG_T_DRAW);
    if (fresh) {
        AppPicture p;
        app_picture(&p);
#ifdef REAL_GAME
        hud_cn_draw(&p);
        game_select_cn_draw(&p);
        minigame_cn_draw(&p);
        pause_map_cn_draw(&p);
        story_cn_draw(&p);
        pause_help_draw(&p);
        collection_cn_draw(&p, PortCollectionField());
#endif
        if (g.online) draw_who_paused(&p);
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
    draw_shade(400, black);
    const bool map = have_map && !g.room && (g.asking || !g.log_view);
    bool page = !map && (g.asking || !g.log_view);
    if (page) {
        MapInput t = finger();
        if (!t.down) g.map.ignore = false;
        t.down = t.down && !g.map.ignore; // this touch began on another view
        draw_play_bottom(&t, black);
        g.map.again = true;
        page = ui_draw_bottom_ready();
        if (!page) g.map.ignore = true;
    }
    if (page) { // on the screen already
    } else if (map) {
        draw_map();
        draw_shade(320, black);
        g.other_view = true;
    } else if (g.log_view && black > 0) { // the log is drawn in parts, so it only starts afterwards
        video_bottom(C2D_Color32(0, 0, 0, 255));
        log_draw_reset();
        g.other_view = true;
    } else if (g.log_view) {
        bool due = g.header_age-- <= 0;
        if (due) g.header_age = 30;
        log_draw(&g.scroll, due ? current_notice() ? current_notice() : log_header() : NULL, report_label());
        g.map.again = g.other_view = true;
    }
    diag_timer_stop(DIAG_T_DRAW);
}

// Who still plays, and how far away they are. Only for what is shown.
static void people_step(void) {
    NifLobby l;
    char said[160];
    nif_lobby(&l);
    if (l.local_slot < 0) return; // the session has just ended: the names are still needed
    g.lobby = l;
    const int waits = waiting_step(&g.waiting, platform_ms(), g.net.frame, g.net.waits_for, g.net.silent_ms);
    g.waits = waits == WAITING_OWN ? -1 : waits + 1;
    if (!unsaved[0] && g.leader >= 0 && g.leader != l.local_slot && !(people_here(&l, g.net.cpu_mask) >> g.leader & 1)) {
        snprintf(unsaved, sizeof unsaved, "%s 不在，无法保存。", l.player[g.leader].tag);
        unsaved_until = platform_ms() + 14000; // the news that the player is gone comes first and takes 6 s of it
        g.header_age = 0;
    }
    if (!dropped_news(&g.dropped, &g.lobby, g.net.cpu_mask, said, sizeof said)) return;
    tell(said), notice_dropped = g.dropped.last;
    menu_sound_play(MENU_BACK); // the notice is on the bottom screen, and the player looks at the top one
    g.header_age = 0; // the log says it at once, too
    diag_event(DIAG_E_NOTE, people_here(&g.lobby, g.net.cpu_mask), (s32)g.net.frame, "a player dropped out: who still plays, frame");
#ifdef AUTOTEST
    autotest_note(said);
#endif
}

// For the log, every 10 seconds and only if there was a rollback: how deep they went, what a replayed frame took, and what became
// of the pictures after them (pacing.h).
static void judge_rollbacks(void) {
    Judged *j = &g.judged;
    const LeftOut *l = &g.left_out;
    if (l->replays > 0) j->rollbacks++;
    if (l->replays > j->deepest) j->deepest = l->replays;
    if (l->in_row > j->still) j->still = l->in_row;
    if (!j->since) j->since = platform_ms();
    if (platform_ms() - j->since < 10000) return;
    if (j->rollbacks) {
        diag_event(DIAG_E_NOTE, j->rollbacks, j->deepest, "rollbacks in 10 s: how many, most frames replayed in one refresh");
        if (j->replays)
            diag_event(DIAG_E_NOTE, (s32)((double)j->replay_ticks * 1000000.0 / SYSCLOCK_ARM11 / j->replays), j->replays, "replayed frames in 10 s: us each, how many");
    }
    if (j->rollbacks && slow()) {
        diag_event(DIAG_E_NOTE, (s32)(l->all - j->had.all), (s32)(l->unknown - j->had.unknown), "pictures left out in 10 s: no room, of these for lack of measurements");
        diag_event(DIAG_E_NOTE, (s32)(l->fitted - j->had.fitted), (s32)(l->late - j->had.late), "pictures after rollbacks in 10 s: drawn as there was room, of these too late");
        diag_event(DIAG_E_NOTE, (s32)(l->forced - j->had.forced), j->still, "pictures after rollbacks in 10 s: drawn without room, most refreshes left out in a row");
    }
    *j = (Judged){.since = platform_ms(), .had = *l};
}

static void home_refused(void) { // for each refresh with a session
    if (!aptCheckHomePressRejected()) return;
    tell("联机时无法打开 HOME 菜单。");
    g.header_age = 0;
}

// One refresh. False when the game has ended and the menu takes over.
static bool play_refresh(void) {
    diag_timer_start(DIAG_T_IDLE);
    u32 refreshes = video_wait_refresh();
    diag_free_memory(linearSpaceFree() / 1024);
    diag_timer_stop(DIAG_T_IDLE);

    if (g.online && nif_state() != NIF_PLAYING) {
        char why[160];
        snprintf(why, sizeof why, "%s",
                 platform_cut_off() ? "连接已断开。" : nif_last_error());
        play_stop(why[0] ? why : "游戏已结束。");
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
    look_ticks = 0;
    leave_out_begin(&g.left_out, refreshes - 1 + !gpu_in_time);
    for (int i = 0; i < n; i++) {
        if (simulate(i + 1 < n ? APP_NO_VIDEO : 0)) {
            g.fps_frames++;
            fresh = i + 1 == n;
        }
        leave = shell_buttons() || leave;
    }
    if (g.online) people_step();
    if (paused) {
        read_buttons();
        answer_keys();
        leave = shell_buttons();
    }
    const bool shown = !fresh || !g.left_out.now;
    if (shown) draw_play(fresh); // else nothing is drawn at all, and both screens keep what they show
    diag_timer_start(DIAG_T_PRESENT);
    video_end();
    diag_timer_stop(DIAG_T_PRESENT);
    g.cpu_ms = ms_since(start + look_ticks);
    g.late_ms = (float)wait / 1000.0f;
    const float gpu_ms = shown ? video_gpu_ms() : 0;
    g.work_us = (uint32_t)((g.cpu_ms + gpu_ms) * 1000.0f);
    if (fresh && shown) leave_out_drew(&g.left_out, (uint32_t)((ms_since(g.decided) + gpu_ms) * 1000.0f));
    if (g.online) judge_rollbacks();
    g.worked = !paused;

    SoundStats a = sound_stats();
#ifdef AUTOTEST
    static int load = -1; // a picture that takes longer than a refresh, as an Old 3DS will have
    if (load < 0) load = old_model && old3ds_pretend("load");
    for (u64 until = svcGetSystemTick() + SYSCLOCK_ARM11 / 1000 * 25; load && svcGetSystemTick() < until;) {}
#endif
    if (old_model && !paused) old3ds_play((unsigned)n, refreshes, fresh && shown, g.cpu_ms, gpu_ms, a.gaps, picture_name[cfg.picture]);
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
    home_refused();
    leave = bottom_buttons() || leave;
    bool end = g.over.from && g.net.confirmed >= g.over.from; // the same on every console
    if (!g.online && app_session_over && app_session_over()) leave = true; // back to the list of saves
    went_well = end;
    if (leave || end) play_stop(leave ? NULL : "感谢游玩！");
    return !leave && !end;
}

// --- The collection room ------------------------------------------------------
// The game's own, opened from the lobby, with what the host's save has unlocked. The session goes on meanwhile, and what
// is chosen there is the colour of this player's Kirby. Nothing of it is written anywhere.

#define ROOM_LOADS 8 // frames in which it builds its page, without a picture and without sound
static uint8_t my_colour = NIF_OWN_COLOUR; // the last choice, until the program ends
static struct {
    uint8_t treasures[NIF_TREASURES], colour;
} room;

static void room_paint(void) { // tells the others if there is a new one
    if (app_room_colour() == room.colour) return;
    room.colour = my_colour = app_room_colour();
    nif_set_colour(my_colour);
}

static void room_close(const char *why) {
    room_paint();
    play_fade_out();
    sound_stop();
    app_exit();
    input_scan(); // B once more during the fade is not meant for the lobby
    menu_room_over(&menu);
    fade_begin(&menu_fade, false);
    menu_music_start(rom, rom_size);
    diag_event(DIAG_E_NOTE, my_colour, nif_state(), why);
}

static void room_open(void) {
    const u64 since = platform_ms();
    char err[160];
    uint8_t colour[APP_PLAYERS];
    NifLobby l;
    nif_lobby(&l);
    menu_music_fade();
    menu_fade_out();
    menu_music_stop(); // it uses the memory of the game
    memset(&g, 0, sizeof g);
    g.room = true;
    g.tapped = -1;
    g.drag_y = -1;
    scroll_reset(&g.scroll);
    log_draw_reset();
    g.lobby = l;
    memcpy(room.treasures, l.treasures, sizeof room.treasures);
    for (int i = 0; i < APP_PLAYERS; i++) colour[i] = l.player[i].colour;
    const AppInit in = {.rom = rom, .rom_size = rom_size, .player_mask = 1, .local_slot = (uint8_t)(l.local_slot > 0 ? l.local_slot : 0),
                        .colour = colour, .treasures = room.treasures};
    if (!app_init(&in, err, sizeof err)) {
        menu_room_over(&menu);
        notice(err);
        fade_begin(&menu_fade, false);
        menu_music_start(rom, rom_size);
        return;
    }
    room.colour = app_room_colour();
    sound_start(app_audio_rate());
    app_wide_set(cfg.picture == PICTURE_WIDE);
    video_forget_picture();
    g.map.ignore = true;
    const uint16_t none[APP_PLAYERS] = {0};
    for (int i = 0; i < ROOM_LOADS; i++) app_run_frame(none, 0xE, APP_NO_VIDEO | APP_NO_AUDIO);
    restart_timing();
    diag_event(DIAG_E_NOTE, (s32)(platform_ms() - since), room.colour, "collection room opened: ms, colour");
}

// One refresh.
static void room_refresh(void) {
    const u32 refreshes = video_wait_refresh();
    net_poll();
    nif_lobby(&g.lobby);
    // The game begins, the connection is gone, or the host has changed the save.
    const bool shut = nif_state() != NIF_LOBBY || !g.lobby.has_treasures || memcmp(g.lobby.treasures, room.treasures, sizeof room.treasures);
    const int n = shut ? 0 : pacer_step(&g.pacer, refreshes);
    if (n) video_begin();
    for (int i = 0; i < n; i++) {
        const uint16_t keys[APP_PLAYERS] = {read_buttons()};
        const int16_t *pcm;
        app_run_frame(keys, 0xE, i + 1 < n ? APP_NO_VIDEO : 0);
        const size_t samples = app_audio(&pcm);
        sound_write(pcm, samples);
        g.frames++;
    }
    if (n) {
        if (g.log_view) log_touch();
        draw_play(true);
        video_end();
    }
    home_refused();
    room_paint();
    if (shut) room_close("collection room closed by the session: colour, state of the session");
    else if (app_session_over() || g.tapped >= 0 || g.asking) room_close("collection room left: colour, state of the session");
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

static void wireless_test(void) {
    static const uint8_t build[16] = BUILD_ID;
    while (!writer_idle() && wait_picture()) show_view(&last_view, &no_touch, 0);
    if (net_closing) net_close_now();
    menu_music_stop();
    uds_test_page(build);
    for (int i = 0; i < uds_test_line_count(); i++) {
        const char *line = strdup(uds_test_line(i)); // as above
        if (line) diag_event(DIAG_E_NOTE, i, 0, line);
    }
    if (uds_test_line_count()) diag_report("wireless test");
    menu_music_start(rom, rom_size);
    video_forget_refreshes();
}

// A test without an Old 3DS: with the debug link on, hold L while choosing the game, as for the speed test. It has the
// clock, no L2 cache, the rollback limit and the pictures left out, but the memory and the free cores of a New one.
static void old_wanted(void) { as_old = !old_model && cfg.mac_link && input_held() & KEY_L; }

static void speed_step(void) { // for each round of run()
    static bool now;
    if (menu.screen != SCR_GAME && menu.screen != SCR_CONNECTING && menu.screen != SCR_LOBBY && menu.screen != SCR_ROOM) as_old = false;
    if (now == as_old) return;
    now = as_old;
    osSetSpeedupEnable(!now); // stays so after HOME and sleep
    diag_event(DIAG_E_NOTE, now, 0, "as slow as an Old 3DS: 1 = from now on");
    if (now) tell("正在以旧款 3DS 的速度运行。");
}

// For each picture of the menus. True: the list has changed under the star.
static bool near_step(void) {
    static const uint8_t build[16] = BUILD_ID;
    if (near_on && menu.screen != SCR_NEAR && menu.screen != SCR_CONNECTING) near_end();
    if (menu.screen != SCR_NEAR) return false;
    NifNear games[NIF_NEAR_MAX];
    if (!near_on && !net_closing && rom_at == ROM_READY && link_out_of_the_way(0)) {
        const char *why = nif_scan_start(rom_sha1, build);
        near_on = !why;
        if (why) menu_message(&menu, SCR_LOCAL, why), menu.back_row = 1;
    }
    return menu_near(&menu, games, near_on ? nif_scan_list(games) : -1);
}

static void connect_now(void) {
    static NifWay last;
    NifConnect c = {.build_id = BUILD_ID, .way = menu.way};
    if (near_on) near_on = false, nif_scan_stop();
    if (net_closing && (last != NIF_INTERNET || c.way != NIF_INTERNET)) net_close_now();
    last = c.way;
    if (c.way != NIF_INTERNET) {
        link_out_of_the_way(3000);
    } else {
        NetAddr a;
        const char *why = NULL;
        update_out_of_the_way(500);
        if (netaddr_parse(cfg.server, &a, &why)) why = network_up(NET_FOR_SESSION);
        if (why) {
            menu_message(&menu, SCR_ONLINE, why);
            return;
        }
        memcpy(c.ip, a.ip, sizeof c.ip);
        c.port = a.port;
    }
    net_closing = false;
    c.near_id = menu.near_id;
    snprintf(c.tag, sizeof c.tag, "%s", cfg.tag);
    memcpy(c.rom_sha1, rom_sha1, sizeof c.rom_sha1);
    c.max_rollback = slow() ? OLD_ROLLBACK : 0;
    c.told_rollback = slow() ? OLD_TOLD : 0;
    platform_set_online(true);
    nif_connect(&c, platform_ms()); // a failure shows up as NIF_ERROR
    nif_set_colour(my_colour);
}

static void join(void) {
    if (!rom_wait(false)) { // the server compares the ROM hash
        game_over(true, NULL);
        return;
    }
    came_back();
    connect_now();
}

static void start_ready(void) {
    // Else the lobby was left meanwhile, or another save was chosen
    if (!begin.stale && menu.screen == SCR_LOBBY && nif_state() == NIF_LOBBY && menu.save_id == begin.chosen) {
        diag_event(DIAG_E_NOTE, begin.save.id, begin.trouble != NULL, "online game from save: number; 1 = trouble");
        if (!begin.trouble && !nif_request_start(begin.data, KATAM_SAVE_SIZE)) begin.trouble = "无法开始游戏。";
        if (begin.trouble) notice(begin.trouble), menu_sound_play(MENU_ERROR), saves_known = false;
    }
    free(begin.data);
    begin.data = NULL;
}

static void request_start(void) {
    if (menu.save_id && !work_busy()) begin_save(true, start_ready);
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
    if (a & ACT_ASK_NAME) {
        const SaveEntry *e = menu_save_by(&menu, menu.save_edit);
        a |= menu_text(&menu, &cfg, TEXT_NAME, ask_save_name(typed, SAVE_NAME_MAX + 1, e ? e->name : "") ? typed : NULL);
    }
    if (a & (ACT_ASK_SERVER | ACT_ASK_TAG | ACT_ASK_NAME)) video_forget_refreshes(); // the keyboard had the screen
    if (a & ACT_SAVE_CONFIG) save_config();
    if (a & ACT_LINK) {
        link_apply();
        if (cfg.mac_link && !link_ending && link_state() == LINK_OFF) notice("调试连接需要 Wi-Fi。");
    }
    if (a & ACT_FORGET) {
        if (link_state() == LINK_OFF) notice("请先开启 Wi-Fi。");
        else link_forget();
    }
    if (a & (ACT_CONNECT | ACT_PLAY_SINGLE)) old_wanted();
    if (a & ACT_CONNECT) begin.stale = true, join();
    if (a & ACT_LOOK) saves_wanted();
    if (a & ACT_REQUEST_START) request_start();
    if (a & ACT_SAVE) change_begin();
    if (a & ACT_SPEED_TEST) speed_test();
    if (a & ACT_WIRELESS_TEST) wireless_test();
    if (a & ACT_PLAY_SINGLE) {
        chosen_at = platform_ms();
        wait_for_work(); // of a lobby that was just left
        begin_save(false, NULL);
        menu_music_fade();
        music_due = false; // the ROM may still be on its way
        menu_fade_out();
        bool ready = rom_wait(true);
        while (work_busy() || net_closing) {
            if (wait_picture()) show_black(0);
            else work_finish(), net_close_now();
        }
        if (ready) play_start(false);
        else free(begin.data), begin.data = NULL, chosen_at = 0, music_due = rom_at == ROM_LOADING, game_over(false, NULL);
    }
    if (a & ACT_ROOM) room_open();
    if (a & ACT_PLAY_ONLINE) wait_for_work(), play_start(true);
    if (!(a & ACT_EXIT)) return true;
    menu_music_fade();
    menu_fade_out();
    return false;
}

static char version[72]; // "Version 0.12.0, build 1a2b3c4d"

static bool menu_frame(void) {
    static Screen last_screen;
    static int people;
    static u64 late_said;
    NifLobby lobby;
    u32 passed = video_wait_refresh();
    diag_free_memory(linearSpaceFree() / 1024);
    if (passed > 1 && platform_ms() >= late_said + 1000) {
        diag_event(DIAG_E_NOTE, (s32)passed - 1, menu.screen, "menu: refreshes without a new picture; screen");
        late_said = platform_ms();
    }
    work_poll();
    net_poll();
    nif_lobby(&lobby);
    menu.host = lobby.leader_slot >= 0 && lobby.leader_slot == lobby.local_slot;
    static Paints paints;
    static u64 sprayed_at;
    uint8_t colour[APP_PLAYERS];
    const unsigned sprayed = paints_look(&paints, &lobby, menu.screen == SCR_LOBBY && last_view.kind == UI_LOBBY && menu_fade.last <= 0);
    for (int i = 0; i < APP_PLAYERS; i++) colour[i] = lobby.player[i].colour;
    ui_kirbys(colour, sprayed);
    if (sprayed && platform_ms() >= sprayed_at + 200) menu_sound_play(MENU_SPRAY), sprayed_at = platform_ms(); // one for all who are sprayed at once
    static const uint8_t nothing[NIF_TREASURES];
    if (menu_in_lobby(&menu)) nif_set_treasures(menu.save_id > 0 ? menu.save.treasures : menu.save_id == SAVE_NEW ? nothing : NULL);
    menu.guests = false;
    for (int i = 0; i < APP_PLAYERS; i++) menu.guests |= lobby.player[i].present && i != lobby.local_slot;
    menu.room = lobby.has_treasures && app_room_colour && !begin.data; // begin: the game is about to start
    input_scan();
    static Combo combo; // held on the way into the menu or by habit, it neither begins the game nor opens anything
    bool fired;
    u32 d = input_down() & combo_step(&combo, input_held(), old_model ? KEY_L | KEY_R : KEY_ZL | KEY_ZR, KEY_START | KEY_SELECT, &fired);
    if (input_held() & (KEY_START | KEY_L | KEY_R | KEY_ZL | KEY_ZR)) d &= ~KEY_SELECT; // on the way to one of the combinations
    unsigned k = (d & KEY_UP ? MK_UP : 0) | (d & KEY_DOWN ? MK_DOWN : 0) | (d & KEY_A ? MK_A : 0) | (d & KEY_B ? MK_B : 0) |
                 (d & KEY_START ? MK_START : 0) | (d & KEY_SELECT ? MK_SELECT : 0) | (d & KEY_X ? MK_X : 0) | (d & KEY_LEFT ? MK_LEFT : 0) | (d & KEY_RIGHT ? MK_RIGHT : 0);
    const char *closed = nif_missing();
    platform_cut_off(); // the menu explains a closed session by itself
    home_refused();
    diag_news();
    // Taps came with the last picture. They count for what it showed.
    static unsigned tapped;
    static Screen tapped_on;
    bool on_question = last_view.kind == UI_NUMBER;
    unsigned tap = tapped;
    tapped = 0;
    LinkAnswer answer = link_question(&pairing, link_number(), platform_ms(), k | (on_question ? tap : 0));
    if (answer == LINK_YES || answer == LINK_NO) link_answer(pairing.number, answer == LINK_YES), menu_sound_play(answer == LINK_YES ? MENU_OK : MENU_BACK);
    menu.pressed = answer != LINK_NO_QUESTION ? 0 : d & BUTTONS_ALL;
    if (answer != LINK_NO_QUESTION) k = 0;
    else if (!on_question && tapped_on == menu.screen) k |= tap;
    unsigned a = 0;
    const Menu was = menu;
    if (near_step()) k &= ~MK_A; // it was meant for what stood there before
    if (last_view.kind != UI_BLACK) saves_ahead();
    if (menu.screen == SCR_ONLINE && closed) menu_message(&menu, SCR_MULTI, closed);
    else if (menu.screen == SCR_LOCAL && nif_local_missing()) menu_message(&menu, SCR_MULTI, nif_local_missing()), menu.back_row = 1;
    else a = menu_update(&menu, &cfg, k, nif_state(), lobby.can_start && !work_busy(), nif_last_error());
    int heard = menu_sound(&was, &menu, &cfg, k, a), here = 0;
    for (int i = 0; menu.screen == SCR_LOBBY && i < APP_PLAYERS; i++) here += lobby.player[i].present;
    if (menu.screen == SCR_MESSAGE && last_screen != SCR_MESSAGE && !went_well) heard = MENU_ERROR;
    else if (heard < 0 && here > people) heard = MENU_JOIN;
    if (heard >= 0) menu_sound_play((MenuSound)heard);
    people = here, last_screen = menu.screen, went_well = false;
    if (menu.screen != SCR_GAME && menu.screen != SCR_ROOM) {
        static bool shown;
        bool asking = answer == LINK_ASKING;
        const UiState st = {.cfg = &cfg, .lobby = &lobby, .net = nif_state(), .number = asking ? pairing.number : -1,
                            .number_early = asking && platform_ms() - pairing.since < LINK_WAIT_MS, .link = link_status_text(),
                            .version = version, .alert = current_notice(), .update = update_notice()};
        ui_from_menu(&last_view, &menu, &st);
        MapInput t = finger();
        video_begin();
        int hit = ui_draw(&last_view, &t, fade_shade(&menu_fade, platform_ms()));
        if (menu.screen == SCR_LOBBY) { // write the names into their texture now, not in a game frame
            const char *tag[APP_PLAYERS];
            const TagHead nowhere[APP_PLAYERS] = {0};
            for (int i = 0; i < APP_PLAYERS; i++) tag[i] = lobby.player[i].present ? lobby.player[i].tag : NULL;
            ui_draw_tags(tag, colour, nowhere, (PicturePlace){0});
        }
        video_end();
        if (left_at) diag_event(DIAG_E_NOTE, (s32)(platform_ms() - left_at), 0, "from the game to the first menu picture: ms");
        left_at = 0;
        menu_scroll(&menu, ui_dragged());
        tapped = ui_keys(&last_view, hit, &menu);
        tapped_on = menu.screen;
        if (!shown) {
            start_step("start: ms for the first menu picture");
            for (int i = 0; i < steps; i++) diag_event(DIAG_E_NOTE, (s32)step[i].ms, 0, step[i].what);
            diag_event(DIAG_E_NOTE, (s32)(platform_ms() - started_at), 0, "menu can be used: ms since the start");
            old3ds_log("menu can be used: %lu ms since the start", (u32)(platform_ms() - started_at));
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

static void run(void) {
    while (aptMainLoop()) {
        came_back();
        speed_step();
        link_step();
        update_step(APP_VERSION && menu.screen == SCR_MAIN && !work_busy(), APP_VERSION_TEXT);
        if (!link_ending && (menu.screen == SCR_GAME ? !g.online && !link_retry_at : platform_ms() >= link_retry_at)) link_apply(); // also when Wi-Fi came up later
        check_writes();
        config_step();
        log_clock((uint32_t)platform_ms(), menu.screen == SCR_GAME ? frame_now() : 0);
        watch();
#ifdef AUTOTEST
        if (menu.screen != SCR_GAME && menu.screen != SCR_ROOM) autotest_state(menu.screen == SCR_SAVES && !menu.list ? -1 : (int)menu.screen, false, 0, NULL); // the list is still read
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
        } else if (menu.screen == SCR_ROOM) {
            room_refresh();
#ifdef AUTOTEST
            AppPicture seen;
            app_picture(&seen);
            if (menu.screen == SCR_ROOM) autotest_state(SCR_ROOM, false, g.frames, seen.pixels);
#endif
        } else {
            if (!look_wait()) return;
            rom_poll();
            if (rom_at == ROM_BAD ? !rom_problem() : !menu_frame()) return;
        }
    }
}

int main(void) {
    memlog_begin();
    started_at = step_from = platform_ms();
    bool is_new = platform_is_new3ds();
    old_model = !is_new;
    if (old_model) old3ds_begin(), old3ds_step("screens");
    if (is_new) osSetSpeedupEnable(true); // 804 MHz and L2 cache
    rom_begin(); // first of all: everything up to run() goes on beside it
    if (!video_init() || !ui_draw_init() || (old_model && old3ds_pretend("E1"))) {
        if (old_model) old3ds_done(), old3ds_plain_page("E1", "Not enough memory for the screens.", "old3ds.txt"), old3ds_end("E1");
        romload_cancel();
        ui_draw_exit();
        video_exit();
        return 1;
    }
    if (old_model) old3ds_done(), old3ds_step("everything else before the menu");
    show_black(0);
    start_step("start: ms for the screens");
    mkdir("sdmc:/3ds", 0777);
    mkdir(DIR, 0777);
    char raw[CONFIG_TEXT_MAX];
    size_t len;
    config_defaults(&cfg);
    if (file_load(CONFIG_PATH, raw, sizeof raw, &len) == FILE_OK) config_parse(&cfg, raw, len);

    static const uint8_t build[16] = BUILD_ID;
#ifdef CN_TEST
    int n = snprintf(version, sizeof version, "0.14.1 CN RC1");
#else
    int n = app_is_stub ? snprintf(version, sizeof version, "Test pattern") : snprintf(version, sizeof version, "%s", APP_VERSION ? "版本 " APP_VERSION_TEXT : "Test version");
#endif
    snprintf(version + n, sizeof version - (size_t)n, ", build %02x%02x%02x%02x", build[0], build[1], build[2], build[3]);
    menu_init(&menu);
    link_question_init(&pairing);
    start_step("start: ms for the settings");
    diag_start();
    memlog_start(version);
    start_step("start: ms for the diagnostics");
    sound_notice = sound_init();
    platform_hooks_init(); // after that: the newest one is called first, and the sound has to fade before it is stopped
    start_step("start: ms for sound");
    diag_event(DIAG_E_NOTE, sound_notice != NULL, 0, "sound: 1 = off");
    diag_event(DIAG_E_NOTE, !app_is_stub, CONFIG_PICTURE, "wide view: 1 = from the game library; default picture: 0 wide, 1 classic 1.5x, 2 classic 1x");
    if (!writer_init()) notice("内存不足，无法保存。请重启主机。");
    if (old_model) {
        old3ds_done();
        if (sound_notice) old3ds_log("%s", sound_notice);
    }

    run();
    if (old_model) old3ds_log("left the menu or closed");
#ifdef AUTOTEST
    autotest_note("quitting");
#endif

    // Reached by START in the menu, and when the system closes the program.
    if (menu.screen == SCR_ROOM) room_close("collection room closed with the program: colour, state of the session");
    if (menu.screen == SCR_GAME) play_stop(NULL);
    else end_session();
    net_close_now();
    link_stop();
    network_down(NET_FOR_LINK);
    update_out_of_the_way(3000);
    uds_link_cut(true);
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
    memlog_end();
    return 0;
}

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
#include "platform.h"
#include "romload.h"
#include "screens.h"
#include "sound.h"
#include "speedtest_ctr.h"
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
#define SAVE_ONLINE DIR "/online.sav" // the save this console shares when it starts a game
#define SAVE_GUEST DIR "/online-guest.sav" // progress in games someone else started; never loaded by itself

static Config cfg;
static Menu menu;
static uint8_t *rom;
static size_t rom_size;
static uint8_t rom_sha1[20];
static bool have_map; // else the bottom screen shows buttons in play
static const char *sound_notice, *last_run; // shown while in the menus
static char about[256], notice_text[160];
static u64 notice_until, link_retry_at;

static void notice(const char *s) {
    snprintf(notice_text, sizeof notice_text, "%s", s);
    notice_until = platform_ms() + 6000;
}

static const char save_trouble[] = "THE GAME IS NOT SAVED: the SD card is full, locked or missing. Trying again every few seconds.";
static bool save_lost; // since a save could not be written, until one was

static const char *current_notice(void) {
    if (platform_ms() < notice_until) return notice_text;
    if (menu.screen == SCR_GAME) return save_lost ? save_trouble : NULL;
    return last_run && menu.screen == SCR_MAIN ? last_run : sound_notice;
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

// Shows a page until one of `keys` is pressed. 0 if the program must close.
static u32 page(const char *heading, const char *body, const char *help, u32 keys) {
    screens_shade(0);
    while (aptMainLoop()) {
#ifdef AUTOTEST
        autotest_state(-1, false, 0, NULL);
#endif
        video_wait_refresh();
        input_scan();
        u32 k = input_down() & keys;
        if (k) return k;
        draw_plain(heading, body, help);
    }
    return 0;
}

static enum { ROM_LOADING, ROM_READY, ROM_BAD } rom_at;
static char rom_body[400]; // what to tell about ROM_BAD
static u64 started_at;     // the program, in ms

static void rom_finish(RomStatus st, const RomRead *r) {
    char why[256];
    const RomInfo *info = r ? r->info : NULL;
    diag_event(DIAG_E_NOTE, st, info ? (s32)(info - rom_table) : -1, "ROM check: status, table row");
    if (r) {
        diag_event(DIAG_E_NOTE, (s32)(r->read_us / 1000), (s32)(r->hash_us / 1000), "ROM: ms reading, ms hashing");
        diag_event(DIAG_E_NOTE, (s32)(platform_ms() - started_at), (s32)r->retries, "ROM checked: ms since the start, repeated reads");
    }
    if (st == ROM_OK) {
        rom = r->to, rom_size = r->size;
        memcpy(rom_sha1, r->sha1, sizeof rom_sha1);
        have_map = !app_is_stub && map_draw_init(rom, rom_size);
        if (!app_is_stub) diag_event(DIAG_E_NOTE, have_map, 0, "map: 1 = ready");
        rom_at = ROM_READY;
        return;
    }
    rom_message(st, info, why, sizeof why);
    snprintf(rom_body, sizeof rom_body, "%s\n\nThe file must be on the SD card as:\n/3ds/katam/katam.gba", why);
    rom_at = ROM_BAD;
}

static void rom_begin(void) {
    rom_at = ROM_LOADING;
    RomStatus st = romload_start(ROM_PATH);
    if (st != ROM_OK) rom_finish(st, NULL);
}

static void rom_poll(void) {
    if (rom_at != ROM_LOADING || romload_busy()) return;
    const RomRead *r = romload_result();
    rom_finish(r->status, r);
}

// False if the user or the system closes the program.
static bool rom_problem(void) {
    u32 k = page("ROM problem", rom_body, app_is_stub ? "A: try again\nY: go on without it (test pattern)\nSTART: quit" : "A: try again\nSTART: quit",
                 KEY_A | KEY_START | (app_is_stub ? KEY_Y : 0));
    if (k & KEY_Y) rom_at = ROM_READY;
    else if (k & KEY_A) rom_begin();
    return k & (KEY_A | KEY_Y);
}

static void load_about(void) {
    FILE *f = fopen("romfs:/about.txt", "rb");
    if (!f) return;
    about[fread(about, 1, sizeof about - 1, f)] = 0;
    fclose(f);
}

// --- Debug link ---------------------------------------------------------------

static void link_apply(void) {
    link_retry_at = platform_ms() + 5000;
    if (cfg.mac_link == (link_state() != LINK_OFF)) return;
    if (!cfg.mac_link) {
        link_stop();
        network_down(NET_FOR_LINK);
    } else if (!network_up(NET_FOR_LINK)) {
        link_start();
    }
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
    const char *save_path;
    SaveTrack track;
    uint8_t *saved, *copy;
    NifLobby lobby;
    NifStats net;
    Pacer pacer;
    LateStart late;
    uint32_t frames, work_us;
    bool worked; // the last refresh ran a frame, so work_us is new
    int bottom_age;
    u64 reported_until;
    uint32_t sound_gaps;
    Combo combo;
    LogScroll scroll;
    float drag_y; // -1 = no finger on the log
    int header_age;
    MapView map;
    Fade fade, lobby_fade; // the game appears; online, the lobby goes first
    bool memory_said;
    uint32_t sound_skips, sound_overflows; // as last logged
    u64 sound_said;
    u64 size_until; // the name of the picture size is shown
    bool lobby_gone, shaded; // shaded: the last picture was not at full brightness
    // for the numbers above the log
    float cpu_ms, late_ms, fps;
    uint32_t cpu_misses, gpu_misses, fps_frames;
    u64 fps_since;
} g;

static uint32_t frame_now(void) { return g.online ? g.net.frame : g.frames; }
static uint32_t frame_confirmed(void) { return g.online ? g.net.confirmed : g.frames; }

// What the netcode calls. The timers here split an online frame into its parts
// without the netcode having to know about diagnostics.
static void run_timed(const uint16_t keys[APP_PLAYERS], uint8_t cpu_mask, uint32_t flags) {
    const uint32_t replay = APP_NO_VIDEO | APP_NO_AUDIO;
    enum diag_timer t = (flags & replay) == replay ? DIAG_T_REPLAY : DIAG_T_SIM;
    diag_timer_start(t);
    app_run_frame(keys, cpu_mask, flags);
    diag_timer_stop(t);
}

static void save_timed(void *dst) {
    diag_timer_start(DIAG_T_SNAPSHOT);
    app_state_save(dst);
    diag_timer_stop(DIAG_T_SNAPSHOT);
}

static void load_timed(const void *src) {
    diag_timer_start(DIAG_T_RESTORE);
    app_state_load(src);
    diag_timer_stop(DIAG_T_RESTORE);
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

static void net_poll(void) {
    diag_timer_start(DIAG_T_NET);
    nif_poll(platform_ms());
    diag_timer_stop(DIAG_T_NET);
    net_close_step();
    const char *news = nif_notice();
    if (news) {
        notice(news);
        g.bottom_age = g.header_age = 0;
    }
}

static float ms_since(u64 tick) { return (float)(svcGetSystemTick() - tick) * 1000.0f / (float)SYSCLOCK_ARM11; }

// Loads a save into buf (app_sram_size() bytes). False: there is a file but it
// cannot be read, so playing on would overwrite it. *found says if there is one.
static bool load_save(const char *path, uint8_t *buf, bool *found) {
    size_t len, size = app_sram_size();
    FileResult r = file_load(path, buf, size, &len);
    diag_event(DIAG_E_SAVE, r, (s32)len, "loaded: result, bytes");
    *found = r == FILE_OK && len == size;
    if (*found || r == FILE_MISSING) return true;
    if (r == FILE_IO_ERROR || !file_set_aside(path)) return false;
    notice("The save file had the wrong size. It was kept with .bad added to its name, and a new one will be made.");
    return true;
}

// The map's cost comes every second and would push everything else out of the log view.
static const char map_cost[] = "map: microseconds per frame, average and worst";

static void show_event(enum diag_event e, int32_t a, int32_t b, const char *text) {
    if (text != map_cost) log_event(e, a, b, text);
}

// --- Fades ----------------------------------------------------------------------

static Fade menu_fade;
static struct { // the menu as it was last shown
    Menu menu;
    NifLobby lobby;
    NifState net;
    const char *notice;
} last_menu;

static void draw_last_menu(float shade) {
    screens_shade(shade);
    draw_menu(&last_menu.menu, &cfg, &last_menu.lobby, last_menu.net, link_state(), about, last_menu.notice);
}

static void menu_fade_out(void) {
    Fade f;
    fade_out_from(&f, &menu_fade);
    while (aptMainLoop()) {
        video_wait_refresh();
        net_poll();
        float s = fade_shade(&f, platform_ms());
        video_begin();
        draw_last_menu(s);
        video_end();
        if (s >= 1) break;
    }
    fade_begin(&menu_fade, false);
}

// The menu was quicker than the SD card. Black until the ROM is there; false if it is no use.
static bool rom_wait(void) {
    u64 since = platform_ms();
    if (rom_at == ROM_LOADING) menu_fade_out();
    while (rom_at == ROM_LOADING && aptMainLoop()) {
        u64 waited = platform_ms() - since;
        video_wait_refresh();
        net_poll();
        draw_black(waited > 4000 ? (int)(waited / 400) : 0);
        rom_poll();
    }
    if (platform_ms() - since > 100) diag_event(DIAG_E_NOTE, (s32)(platform_ms() - since), rom_at, "waited for the ROM: ms, 1 = ready");
    return rom_at == ROM_READY;
}

static void restart_timing(void) {
    pacer_reset(&g.pacer);
    late_reset(&g.late);
    video_forget_refreshes();
    g.worked = false;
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

static void diag_start(const char *program) {
    static const uint8_t build[16] = BUILD_ID;
    char settings[128]; // the log itself adds the measured clock speed
    snprintf(settings, sizeof settings, "speedup=asked for 804 MHz and L2\nl2_test_ns=%.1f\nversion=%d\n", platform_l2_test(), APP_VERSION);
    const struct diag_supplier supplier = {.state_capacity = (uint32_t)app_state_size(), .state = diag_state};
    const struct diag_config c = {.dir = DIAG_DIR, .build_hash = build, .app_path = envIsHomebrew() ? program : NULL,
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

static void play_start(bool online) {
    char err[160] = "Not enough memory.";
    size_t size = app_sram_size();
    if (!online) net_close_now();
    memset(&g, 0, sizeof g);
    g.online = online;
    g.drag_y = -1;
    scroll_reset(&g.scroll);
    log_draw_reset();
    g.saved = malloc(size);
    g.copy = malloc(size);
    AppInit in = {.rom = rom, .rom_size = rom_size, .online = online, .player_mask = 1};
    bool ok = g.saved && g.copy;
    if (ok && online) {
        NifStart st;
        ok = nif_start_info(&st);
        nif_lobby(&g.lobby);
        if (ok && st.save_len != size) {
            snprintf(err, sizeof err, "The shared save has the wrong size.");
            ok = false;
        }
        if (ok) {
            in.sram = st.save, in.sram_size = size, in.seed = st.seed;
            in.player_mask = st.player_mask, in.local_slot = (uint8_t)st.local_slot;
            g.save_path = st.local_slot == g.lobby.leader_slot ? SAVE_ONLINE : SAVE_GUEST;
        }
    } else if (ok) {
        bool found = false;
        g.save_path = SAVE_SINGLE;
        writer_flush();
        ok = load_save(SAVE_SINGLE, g.copy, &found);
        if (!ok) snprintf(err, sizeof err, "The save file could not be read. Nothing was changed. Check the SD card.");
        if (found) in.sram = g.copy, in.sram_size = size;
    }
    ok = ok && app_init(&in, err, sizeof err);
    diag_event(DIAG_E_NOTE, online ? in.player_mask : 0, (s32)in.seed, ok ? "game start: people, seed" : "game start failed");
    if (!ok) {
        free(g.saved);
        free(g.copy);
        if (online) end_session();
        menu_game_over(&menu, online, err);
        fade_begin(&menu_fade, false);
        return;
    }
    savetrack_init(&g.track, g.saved, g.copy, size, app_sram());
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
    video_forget_picture();
    restart_timing();
}

// Looks at what became of the last write.
static void check_writes(void) {
    bool idle = writer_idle();
    const char *path = writer_failed();
    if (!path) {
        if (save_lost && !g.track.lost && idle) save_lost = false, g.bottom_age = g.header_age = 0;
        return;
    }
    if (!strcmp(path, CONFIG_PATH)) {
        notice("The settings could not be saved. Check that the SD card is not full or locked.");
    } else if (playing) {
        savetrack_failed(&g.track, frame_now());
        save_lost = true;
    }
    g.bottom_age = g.header_age = 0;
}

// The last chance to write the save in g.copy: does not give up by itself.
static void write_or_ask(void) {
    for (;;) {
        bool taken = writer_submit(g.save_path, g.copy, g.track.size);
        writer_flush();
        if (!writer_failed() && taken) return;
        if (!(page("Not saved", "Your progress could not be written to the SD card. It may be full or locked.\n\n"
                   "Take the card out only after closing the game.", "A: try again\nB: go on without saving", KEY_A | KEY_B) & KEY_A)) return;
    }
}

static void draw_play_bottom(void);

// The last picture goes black. The game has already ended.
static void play_fade_out(void) {
    Fade f;
    fade_out_from(&f, &g.fade);
    while (aptMainLoop()) {
        video_wait_refresh();
        net_poll();
        float s = fade_shade(&f, platform_ms());
        video_begin();
        video_top(C2D_Color32(0, 0, 0, 255));
        video_show_picture(cfg.picture);
        draw_shade(400, s);
        if (g.asking) draw_play_bottom();
        else video_bottom(C2D_Color32(0, 0, 0, 255));
        draw_shade(320, s);
        video_end();
        if (s >= 1) break;
    }
    fade_begin(&menu_fade, false);
}

static void play_stop(const char *why) {
#ifdef AUTOTEST
    SoundStats a = sound_stats();
    autotest_play_over(frame_now(), a.gaps, a.skips, a.overflows, g.cpu_misses, g.gpu_misses);
#endif
    sound_stop();
    diag_pause(1);
    writer_flush();
    check_writes();
    bool unwritten = savetrack_finish(&g.track, frame_now(), frame_confirmed(), app_sram());
    diag_session_end(why ? "ended" : "left the game");
    playing = false;
    app_exit();
    map_draw_reset();
    if (g.online) end_session();
    play_fade_out();
    if (unwritten) {
        if (g.online) net_close_now(); // nobody polls while a page is up
        write_or_ask();
    }
    save_lost = false;
    free(g.saved);
    free(g.copy);
    g.saved = g.copy = NULL;
    menu_game_over(&menu, g.online, why);
}

static bool touched(float x, float y, float w, float h) {
    touchPosition t;
    if (!(input_down() & KEY_TOUCH)) return false;
    input_touch(&t);
    return t.px >= x && t.px < x + w && t.py >= y && t.py < y + h;
}

static void button(float x, float y, float w, float h, u32 colour, const char *label) {
    box(x, y, w, h, colour);
    text_center(x + w / 2, y + h / 2 - 9, 0.55f, WHITE, label);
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
    if (!place.drawn.w) return; // no picture yet
    for (int i = 0; i < APP_PLAYERS; i++) {
        AppPlayerPos p;
        if (!g.lobby.player[i].present || !app_player_pos(i, &p) || !p.visible) continue;
        const char *tag = g.lobby.player[i].tag;
        Rect r = nametag_put(p.x, p.y, text_width(0.4f, tag) + 6, 13, place.view, place.seen);
        box(r.x, r.y, r.w, r.h, SHADE);
        text(r.x + 3, r.y + 0.5f, 0.4f, player_rgba(i), tag);
    }
}

static void draw_play_bottom(void) {
    video_bottom(NAVY);
    if (g.asking) {
        text_center(160, 40, 0.65f, WHITE, g.online ? "Leave the online game?" : "Leave the game?");
        text_center(160, 70, 0.5f, GREY, g.online ? "The computer will play your Kirby." : "The game is paused.");
        button(20, 120, 130, 50, PANEL, "Leave");
        button(170, 120, 130, 50, PANEL, "Stay");
    } else {
        const char *report = report_label();
        if (g.online) draw_players(&g.lobby, 6, g.net.cpu_mask, g.net.ping_ms);
        else text_center(160, 60, 0.55f, GREY, app_name);
        char keys[80];
        snprintf(keys, sizeof keys, "X: picture (%s)    ZL+ZR+START+SELECT: log", picture_name[cfg.picture]);
        text_center(160, 150, 0.42f, GREY, keys);
        button(10, 188, 170, 46, report ? C2D_Color32(40, 120, 60, 255) : PANEL, report ? report : "Report problem");
        button(190, 188, 120, 46, PANEL, "Leave game");
    }
    draw_notice(138, current_notice());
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
        text_center(160, 96, 0.5f, WHITE, "ZL + ZR + START + SELECT");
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
    if (touched(LOG_REPORT_X, LOG_BOTTOM, LOG_REPORT_W, 32)) report();
    if (touched(LOG_LEAVE_X, LOG_BOTTOM, LOG_LEAVE_W, 32)) g.asking = true, g.bottom_age = 0;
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
    u32 seen = combo_step(&g.combo, input_held(), KEY_ZL | KEY_ZR, KEY_START | KEY_SELECT, &fired);
    if (fired) {
        cfg.log_view = !cfg.log_view;
        log_draw_reset();
        g.map.ignore = true;
        g.bottom_age = g.header_age = 0;
        save_config();
    }
    return keys_to_gba(seen);
}

// Buttons for the shell itself. True if the player leaves.
static bool shell_buttons(void) {
    u32 down = input_down();
    if (down & KEY_X) {
        cfg.picture = picture_next(cfg.picture);
        app_wide_set(cfg.picture == PICTURE_WIDE); // from the next frame on
        g.bottom_age = 0;
        g.size_until = platform_ms() + 1200;
        save_config();
    }
    if (cfg.log_view && !g.asking) return log_touch();
    if (!(down & KEY_TOUCH) || (have_map && !g.asking)) return false;
    if (g.asking) {
        if (touched(20, 120, 130, 50)) return true;
        if (touched(170, 120, 130, 50)) {
            g.asking = false;
            g.map.ignore = true;
            log_draw_reset();
            g.header_age = 0;
            if (!g.online) restart_timing();
        }
    } else if (touched(190, 188, 120, 46)) {
        g.asking = true;
    } else if (touched(10, 188, 170, 46)) {
        report();
    }
    g.bottom_age = 0;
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
        NifStats was = g.net;
        bool ran = nif_advance(own, flags, &net_game);
        nif_stats(&g.net);
        if (g.net.rollbacks != was.rollbacks) savetrack_rolled_back(&g.track, was.frame - (uint32_t)g.net.rollback_last);
        pacer_set_speed(&g.pacer, g.net.speed_ppm);
        sound_set_speed(g.pacer.ppm);
        diag_count(DIAG_C_RTT_MS, g.net.ping_ms); // the netcode logs the rest itself
        if (g.net.cpu_mask != was.cpu_mask) g.bottom_age = 0;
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
    }
    if (g.online && !g.lobby_gone) { // nobody waits for this one: the game is already running
        float s = fade_shade(&g.lobby_fade, platform_ms());
        g.lobby_gone = s >= 1;
        draw_last_menu(s);
        diag_timer_stop(DIAG_T_DRAW);
        return;
    }
    float black = fade_shade(&g.fade, platform_ms());
    if (black > 0 || g.shaded) g.bottom_age = g.header_age = 0, g.map.again = true;
    g.shaded = black > 0;
    video_top(C2D_Color32(0, 0, 0, 255));
    PicturePlace place = video_show_picture(cfg.picture);
    if (g.online) draw_nametags(place);
    if (platform_ms() < g.size_until) {
        const char *name = video_picture_label(cfg.picture);
        float w = text_width(0.45f, name) + 12;
        box(398 - w, 2, w, 17, C2D_Color32(0, 0, 0, 200));
        text(404 - w, 3, 0.45f, WHITE, name);
    }
    draw_shade(400, black);
    if (cfg.log_view && !g.asking && black > 0) { // the log is drawn in parts, so it only starts afterwards
        video_bottom(C2D_Color32(0, 0, 0, 255));
        log_draw_reset();
    } else if (cfg.log_view && !g.asking) {
        bool due = g.header_age-- <= 0;
        if (due) g.header_age = 30;
        log_draw(&g.scroll, due ? current_notice() ? current_notice() : log_header() : NULL, report_label());
        g.map.again = true;
    } else if (have_map && !g.asking) {
        draw_map();
    } else if (g.bottom_age-- <= 0) { // twice a second is enough
        draw_play_bottom();
        g.bottom_age = 30;
        g.map.again = true;
    }
    draw_shade(320, black);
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
    diag_count(DIAG_C_AUDIO_FILL, (s32)a.level);
    diag_count(DIAG_C_AUDIO_UNDERRUN, (s32)(a.gaps - g.sound_gaps));
    g.sound_gaps = a.gaps;
    if ((a.skips != g.sound_skips || a.overflows != g.sound_overflows) && platform_ms() >= g.sound_said + 1000) { // not a line per frame
        diag_event(DIAG_E_NOTE, (s32)a.skips, (s32)a.overflows, "sound thrown away, so far: jumps ahead, no room");
        g.sound_skips = a.skips, g.sound_overflows = a.overflows;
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
    if (savetrack_poll(&g.track, frame_now(), frame_confirmed(), app_sram()) &&
        writer_submit(g.save_path, g.copy, g.track.size))
        savetrack_written(&g.track);
    if (aptCheckHomePressRejected()) {
        notice("HOME is off during an online game. Use the Leave game button first.");
        g.bottom_age = g.header_age = 0;
    }
    if (leave) play_stop(NULL);
    return !leave;
}

// --- Menus ------------------------------------------------------------------

// The results also go into a report, so that they arrive like any other.
static void speed_test(void) {
    if (!rom_wait()) return;
    writer_flush();
    speedtest_page(&(SpeedGame){.rom = rom, .rom_size = rom_size, .online = nif_state() != NIF_OFF,
                             .wide = cfg.picture == PICTURE_WIDE});
    for (int i = 0; i < speedtest_line_count(); i++) {
        const char *line = strdup(speedtest_line(i)); // the log keeps the pointer, so this is never freed
        if (line) diag_event(DIAG_E_NOTE, i, 0, line);
    }
    if (speedtest_line_count()) diag_report("speed test");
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

static void request_start(void) {
    size_t size = app_sram_size();
    uint8_t *save = malloc(size);
    bool found = false;
    writer_flush();
    if (!save || !load_save(SAVE_ONLINE, save, &found)) {
        notice("The online save could not be read. Check the SD card.");
    } else {
        if (!found) memset(save, 0xFF, size); // a blank cartridge
        if (!nif_request_start(save, size)) notice("The game could not be started. Try again.");
    }
    free(save);
}

// Returns false to quit.
static bool act(unsigned a) {
    char typed[64];
    if (a & ACT_LEAVE) end_session();
    if (a & ACT_ASK_SERVER)
        a |= menu_text(&menu, &cfg, TEXT_SERVER, ask_server(typed, NETADDR_TEXT_MAX, cfg.server) ? typed : NULL);
    if (a & ACT_ASK_TAG) a |= menu_text(&menu, &cfg, TEXT_TAG, ask_nametag(typed, sizeof typed, cfg.tag) ? typed : NULL);
    if (a & ACT_ASK_CODE) a |= menu_text(&menu, &cfg, TEXT_CODE, ask_code(typed, sizeof typed) ? typed : NULL);
    if (a & ACT_SAVE_CONFIG) save_config();
    if (a & ACT_LINK) {
        link_apply();
        if (cfg.mac_link && link_state() == LINK_OFF) notice("The link needs Wi-Fi. It will start when the console is connected.");
    }
    if (a & ACT_PAIR) link_pair(typed);
    if (a & ACT_CONNECT) {
        if (rom_wait()) connect_now(); // the server compares the ROM hash
        else menu_game_over(&menu, true, NULL);
    }
    if (a & ACT_REQUEST_START) request_start();
    if (a & ACT_SPEED_TEST) speed_test();
    if (a & ACT_PLAY_SINGLE) {
        if (rom_at == ROM_READY) menu_fade_out();
        if (rom_wait()) play_start(false);
        else menu_game_over(&menu, false, NULL);
    }
    if (a & ACT_PLAY_ONLINE) play_start(true);
    return !(a & ACT_EXIT);
}

static bool menu_frame(void) {
    NifLobby lobby;
    video_wait_refresh();
    if (platform_ms() >= link_retry_at) link_apply(); // e.g. Wi-Fi came up later
    net_poll();
    nif_lobby(&lobby);
    input_scan();
    u32 d = input_down();
    unsigned k = (d & KEY_UP ? MK_UP : 0) | (d & KEY_DOWN ? MK_DOWN : 0) | (d & KEY_A ? MK_A : 0) | (d & KEY_B ? MK_B : 0) |
                 (d & KEY_START ? MK_START : 0);
    platform_cut_off(); // the menu explains a closed session by itself
    diag_news();
    unsigned a = 0;
    if (menu.screen == SCR_ONLINE && nif_missing()) menu_message(&menu, SCR_MAIN, nif_missing());
    else a = menu_update(&menu, &cfg, k, nif_state(), lobby.can_start, nif_last_error());
    if (menu.screen != SCR_GAME) {
        static bool shown;
        last_menu.menu = menu, last_menu.lobby = lobby, last_menu.net = nif_state(), last_menu.notice = current_notice();
        video_begin();
        draw_last_menu(fade_shade(&menu_fade, platform_ms()));
        video_end();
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

static void run(void) {
    while (aptMainLoop()) {
        if (platform_resumed()) {
            network_down(NET_FOR_LINK); // sockets do not survive sleep; menu_frame() starts the link again
            if (menu.screen == SCR_GAME) restart_timing(), g.map.again = true;
            else video_forget_refreshes();
            if (!g.online) link_apply();
        }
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
            rom_poll();
            if (rom_at == ROM_BAD ? !rom_problem() : !menu_frame()) return;
        }
    }
}

int main(int argc, char **argv) {
    started_at = step_from = platform_ms();
    bool is_new = platform_is_new3ds();
    if (is_new) osSetSpeedupEnable(true); // 804 MHz and L2 cache
    if (!video_init()) {
        video_exit();
        return 1;
    }
    if (!is_new) {
        page("New Nintendo 3DS needed",
             "This game needs the faster processor of the New Nintendo 3DS, New 3DS XL or New 2DS XL. It cannot run on this "
             "console. Sorry!",
             "START: quit", KEY_START);
        video_exit();
        return 0;
    }
    draw_black(0);
    start_step("start: ms for the screens");
    bool have_romfs = R_SUCCEEDED(romfsInit());
    load_about();
    mkdir("sdmc:/3ds", 0777);
    mkdir(DIR, 0777);
    char raw[CONFIG_TEXT_MAX];
    size_t len;
    config_defaults(&cfg);
    if (file_load(CONFIG_PATH, raw, sizeof raw, &len) == FILE_OK) config_parse(&cfg, raw, len);
    if (!menu_shows_link) cfg.mac_link = false; // it could not be switched off

    menu_init(&menu);
    platform_hooks_init();
    start_step("start: ms for romfs and settings");
    diag_start(argc ? argv[0] : NULL);
    start_step("start: ms for the diagnostics");
    sound_notice = sound_init();
    start_step("start: ms for sound");
    diag_event(DIAG_E_NOTE, sound_notice != NULL, 0, "sound: 1 = off");
    diag_event(DIAG_E_NOTE, !app_is_stub, CONFIG_PICTURE, "wide view: 1 = from the game library; default picture: 0 wide, 1 classic 1.5x, 2 classic 1x");
    if (!writer_init()) notice("Saving will not work: not enough memory.");

    u64 map_start = svcGetSystemTick();
    const char *no_memory = gamemem_init();
    diag_event(DIAG_E_NOTE, (s32)ms_since(map_start), no_memory != NULL, "memory map: ms, 1 = failed");
    diag_event(DIAG_E_NOTE, gamemem_has_mirrors(), gamemem_has_zero_page(), "memory map: mirrors, page at address 0");
    if (*gamemem_warning()) diag_event(DIAG_E_STUB, 0, 0, gamemem_warning());
    start_step("start: ms for the memory map and its check");
    if (no_memory) {
        diag_event(DIAG_E_ASSERT, 0, 0, "memory map failed");
        page("The game cannot run", no_memory, "START: quit", KEY_START);
    } else {
        rom_begin();
        start_step("start: ms to open the ROM");
        run();
    }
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
    writer_flush();
    writer_failed();
    config_step();
    writer_exit();
    sound_exit();
    diag_shutdown();
    romload_cancel();
    map_draw_exit();
    gamemem_rom_free(rom);
    if (have_romfs) romfsExit();
    video_exit();
    osSetSpeedupEnable(false);
#ifdef AUTOTEST
    autotest_end();
#endif
    return 0;
}

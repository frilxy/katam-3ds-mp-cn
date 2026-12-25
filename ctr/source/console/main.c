// The console shell: start-up checks, the menus and the frame loop.
#include "../app.h"
#include "../combo.h"
#include "../config.h"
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
#include "platform.h"
#include "screens.h"
#include "sound.h"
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
#define SAVE_SINGLE DIR "/single.sav"
#define SAVE_ONLINE DIR "/online.sav" // the save this console shares when it starts a game
#define SAVE_GUEST DIR "/online-guest.sav" // progress in games someone else started; never loaded by itself

static Config cfg;
static Menu menu;
static uint8_t *rom;
static size_t rom_size;
static uint8_t rom_sha1[20];
static const char *sound_notice;
static char about[256], notice_text[160];
static u64 notice_until, link_retry_at;

static void notice(const char *s) {
    snprintf(notice_text, sizeof notice_text, "%s", s);
    notice_until = platform_ms() + 6000;
}

static const char *current_notice(void) {
    if (platform_ms() < notice_until) return notice_text;
    return menu.screen == SCR_GAME ? NULL : sound_notice;
}

static void save_config(void) {
    char out[CONFIG_TEXT_MAX];
    size_t n = config_format(&cfg, out);
    writer_flush();
    if (!writer_submit(CONFIG_PATH, out, n)) notice("The settings could not be saved.");
}

// --- Start-up ---------------------------------------------------------------

// Shows a page until one of `keys` is pressed. 0 if the program must close.
static u32 page(const char *heading, const char *body, const char *help, u32 keys) {
    while (aptMainLoop()) {
        video_wait_refresh();
        input_scan();
        u32 k = input_down() & keys;
        if (k) return k;
        draw_plain(heading, body, help);
    }
    return 0;
}

static RomStatus load_rom(const RomInfo **info) {
    struct stat st;
    Sha1 sha;
    *info = NULL;
    memset(rom_sha1, 0, sizeof rom_sha1);
    int fd = open(ROM_PATH, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? ROM_MISSING : ROM_UNREADABLE;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return ROM_UNREADABLE;
    }
    size_t at = 0;
    if (st.st_size < 0x100 || st.st_size > (off_t)ROM_SIZE_MAX) {
        close(fd);
        return ROM_UNKNOWN;
    }
    rom_size = (size_t)st.st_size;
    rom = gamemem_rom(rom_size);
    sha1_init(&sha);
    while (rom && at < rom_size && aptMainLoop()) {
        ssize_t got = read(fd, rom + at, rom_size - at < 0x80000 ? rom_size - at : 0x80000);
        if (got <= 0) break;
        sha1_update(&sha, rom + at, (size_t)got);
        at += (size_t)got;
        draw_progress("Checking the ROM", (float)at / (float)rom_size);
    }
    close(fd);
    RomStatus r = ROM_UNREADABLE;
    if (rom && at == rom_size) {
        sha1_final(&sha, rom_sha1);
        r = rom_identify((uint32_t)rom_size, rom_sha1, rom + 0xAC, info);
    }
    if (r != ROM_OK) {
        gamemem_rom_free(rom);
        rom = NULL;
        rom_size = 0;
    }
    return r;
}

// False if the user or the system closes the program.
static bool rom_ready(void) {
    for (;;) {
        const RomInfo *info;
        char why[256], body[400];
        RomStatus st = load_rom(&info);
        diag_event(DIAG_E_NOTE, st, info ? (s32)(info - rom_table) : -1, "ROM check: status, table row");
        if (st == ROM_OK) return true;
        rom_message(st, info, why, sizeof why);
        snprintf(body, sizeof body, "%s\n\nThe file is %s", why, ROM_PATH);
        u32 k = page("ROM problem", body,
                     app_is_stub ? "A: try again\nY: go on without it (test pattern)\nSTART: quit" : "A: try again\nSTART: quit",
                     KEY_A | KEY_START | (app_is_stub ? KEY_Y : 0));
        if (k & KEY_Y) return true;
        if (!(k & KEY_A)) return false;
    }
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

static void net_poll(void) {
    diag_timer_start(DIAG_T_NET);
    nif_poll(platform_ms());
    diag_timer_stop(DIAG_T_NET);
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

static void restart_timing(void) {
    pacer_reset(&g.pacer);
    late_reset(&g.late);
    video_forget_refreshes();
    g.worked = false;
}

static void end_session(void) {
    nif_leave();
    network_down(NET_FOR_SESSION);
    platform_set_online(false, false);
}

static void play_start(bool online) {
    char err[160] = "Not enough memory.";
    size_t size = app_sram_size();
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
        return;
    }
    savetrack_init(&g.track, g.saved, g.copy, size, app_sram());
    platform_set_online(online, online);
    sound_start(app_audio_rate());
    g.fps_since = svcGetSystemTick();
    restart_timing();
}

static void play_stop(const char *why) {
#ifdef AUTOTEST
    SoundStats a = sound_stats();
    autotest_play_over(frame_now(), a.gaps, a.skips, g.cpu_misses, g.gpu_misses);
#endif
    sound_stop();
    writer_flush();
    if (savetrack_finish(&g.track, frame_now(), frame_confirmed(), app_sram()) &&
        !writer_submit(g.save_path, g.copy, g.track.size))
        why = "The save could not be written.";
    writer_flush();
    app_exit();
    free(g.saved);
    free(g.copy);
    if (g.online) end_session();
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
static const char *log_header(void) {
    static char s[200];
    SoundStats a = sound_stats();
    uint32_t free_kb = (osGetMemRegionFree(MEMREGION_APPLICATION) + (u32)mallinfo().fordblks) / 1024;
    int n = snprintf(s, sizeof s, "%.1f fps  cpu %.1f gpu %.1f late %.1f ms  missed %lu/%lu  free %lu.%lu MB\n", g.fps, g.cpu_ms, video_gpu_ms(),
                     g.late_ms, g.cpu_misses, g.gpu_misses, free_kb / 1024, free_kb % 1024 * 10 / 1024);
    if (g.online)
        n += snprintf(s + n, sizeof s - (size_t)n, "ping %d  rollback %d/%d  stalls %lu  behind %lu  %+d ppm  ", g.net.ping_ms, g.net.rollback_last,
                      g.net.rollback_max, g.net.stalls, g.net.frame - g.net.confirmed, g.net.speed_ppm);
    snprintf(s + n, sizeof s - (size_t)n, "sound %.0f ms, gaps %lu", a.level_ms, a.gaps);
    return s;
}

static void draw_nametags(void) {
    Rect pic = video_picture(cfg.big_picture);
    for (int i = 0; i < APP_PLAYERS; i++) {
        AppPlayerPos p;
        if (!g.lobby.player[i].present || !app_player_pos(i, &p) || !p.visible) continue;
        const char *tag = g.lobby.player[i].tag;
        Rect r = nametag_place(p.x, p.y, text_width(0.4f, tag) + 6, 13, pic);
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
        text_center(160, 150, 0.45f, GREY, "X: picture size     ZL + ZR + START + SELECT: log");
        button(10, 188, 170, 46, report ? C2D_Color32(40, 120, 60, 255) : PANEL, report ? report : "Report problem");
        button(190, 188, 120, 46, PANEL, "Leave game");
    }
    draw_notice(138, current_notice());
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
        g.bottom_age = g.header_age = 0;
        save_config();
    }
    return keys_to_gba(seen);
}

// Buttons for the shell itself. True if the player leaves.
static bool shell_buttons(void) {
    u32 down = input_down();
    if (down & KEY_X) {
        cfg.big_picture = !cfg.big_picture;
        save_config();
    }
    if (cfg.log_view && !g.asking) return log_touch();
    if (!(down & KEY_TOUCH)) return false;
    if (g.asking) {
        if (touched(20, 120, 130, 50)) return true;
        if (touched(170, 120, 130, 50)) {
            g.asking = false;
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
        pacer_set_speed(&g.pacer, g.net.speed_ppm);
        sound_set_speed(g.pacer.ppm);
        diag_count(DIAG_C_RTT_MS, g.net.ping_ms); // the netcode logs the rest itself
        if (g.net.cpu_mask != was.cpu_mask) g.bottom_age = 0;
        if (!ran) return g.net.redrawn;
    } else {
        const uint16_t keys[APP_PLAYERS] = {own};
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
    if (fresh) video_upload(app_framebuffer());
    video_top(C2D_Color32(0, 0, 0, 255));
    video_draw_picture(cfg.big_picture);
    if (g.online) draw_nametags();
    if (cfg.log_view && !g.asking) {
        bool due = g.header_age-- <= 0;
        if (due) g.header_age = 30;
        log_draw(&g.scroll, due ? current_notice() ? current_notice() : log_header() : NULL, report_label());
    } else if (g.bottom_age-- <= 0) { // twice a second is enough
        draw_play_bottom();
        g.bottom_age = 30;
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
    diag_count(DIAG_C_AUDIO_FILL, (s32)a.level);
    diag_count(DIAG_C_AUDIO_UNDERRUN, (s32)(a.gaps - g.sound_gaps));
    g.sound_gaps = a.gaps;
    float secs = ms_since(g.fps_since) / 1000.0f;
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

static void connect_now(void) {
    NifConnect c = {.build_id = BUILD_ID};
    NetAddr a;
    const char *why = network_up(NET_FOR_SESSION);
    if (!why && !netaddr_parse(cfg.server, &a, &why)) network_down(NET_FOR_SESSION);
    if (why && *why) {
        menu_message(&menu, SCR_ONLINE, why);
        return;
    }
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
    if (a & ACT_CONNECT) connect_now();
    if (a & ACT_REQUEST_START) request_start();
    if (a & ACT_PLAY_SINGLE) play_start(false);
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
    unsigned a = 0;
    if (menu.screen == SCR_ONLINE && nif_missing()) menu_message(&menu, SCR_MAIN, nif_missing());
    else a = menu_update(&menu, &cfg, k, nif_state(), lobby.can_start, nif_last_error());
    if (menu.screen != SCR_GAME) {
        video_begin();
        draw_menu(&menu, &cfg, &lobby, nif_state(), link_state(), about, current_notice());
        video_end();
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
            if (menu.screen == SCR_GAME) restart_timing();
            else video_forget_refreshes();
            if (!g.online) link_apply();
        }
        if (writer_failed()) notice("A file could not be written. Check that the SD card is not full or locked.");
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
            if (menu.screen == SCR_GAME) autotest_state(SCR_GAME, g.asking && !g.online, frame_now(), app_framebuffer());
#endif
        } else if (!menu_frame()) {
            return;
        }
    }
}

int main(void) {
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
    bool have_romfs = R_SUCCEEDED(romfsInit());
    load_about();
    mkdir("sdmc:/3ds", 0777);
    mkdir(DIR, 0777);
    char raw[CONFIG_TEXT_MAX];
    size_t len;
    config_defaults(&cfg);
    if (file_load(CONFIG_PATH, raw, sizeof raw, &len) == FILE_OK) config_parse(&cfg, raw, len);

    menu_init(&menu);
    platform_hooks_init();
    sound_notice = sound_init();
    diag_event(DIAG_E_NOTE, sound_notice != NULL, 0, "sound: 1 = off");
    if (!writer_init()) notice("Saving will not work: not enough memory.");

    const char *no_memory = gamemem_init();
    if (no_memory) {
        diag_event(DIAG_E_ASSERT, 0, 0, "memory map failed");
        page("The game cannot run", no_memory, "START: quit", KEY_START);
    } else if (rom_ready()) {
        run();
    }

    // Reached by START in the menu, and when the system closes the program.
    if (menu.screen == SCR_GAME) play_stop(NULL);
    else end_session();
    link_stop();
    network_down(NET_FOR_LINK);
    platform_hooks_exit();
    writer_exit();
    sound_exit();
    gamemem_rom_free(rom);
    if (have_romfs) romfsExit();
    video_exit();
    osSetSpeedupEnable(false);
#ifdef AUTOTEST
    autotest_end();
#endif
    return 0;
}

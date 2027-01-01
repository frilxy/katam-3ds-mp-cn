// Scripted input and screenshots, for running the shell in an emulator without
// hands. Only in the build made by `make autotest`. The script is
// sdmc:/3ds/katam/input.txt; frames count input_scan() calls.
//
//   60 A          press A at frame 60 for 4 frames (names joined with +)
//   90 hold A     keep it down until "90 hold -"
//   92 mash A 900   press it over and over until frame 900
//   95 touch 30 200
//   95 touch door         the button with the door, wherever it stands now
//   99 type 1.2.3.4       answer to the next keyboard; without one it is cancelled
//   120 drag 100 60 6      a finger from there, 6 pixels down per frame, for 20 frames
//   0 trace 900           first line only: brightness of the first 900 frames, in brightness.txt: top mean, most, bottom mean, most, top sides
//   110 warp 144 4 4      real game: everybody to that room and place. The game refuses for somebody who is going through a door
//                       or lost a life, so it is tried again for 3 seconds. FAILED if player 1 is not in that room 2 seconds later
//   150 shot still NAME    like shot game, for a picture that may stand still, such as a white flash; the caller checks what is on it
//   160 shot stopped NAME an online game that waits for somebody: FAILED if it has moved within the last second
//   120 wait lobby         the script stops there until that screen is on. A press must be over by then
//   110 ability 24         real game: everybody has that ability at once (24 is Crash)
//   120 foes edge          real game: remembers the enemies between the original view and the edge of the wide picture
//   300 foes hit           ... FAILED if there were none, or if one of them is still there with all its health
//   0 ending 919 6 3      real game: everybody to the last fight in that room, which is won in frame 1801
//   0 fight 918 7 3       real game: everybody to the fight in that room; nobody is hurt
//   0 apart 919 6 3       with fight: player 2 goes to that room instead
//   500 glide 8          pictures of 8 frames in a row, from the next one in which somebody glides at least 6 pixels
//   100 picture classic_1x   another picture during the game, by its name in config.txt. No button does that
//   100 card slow 1300     every write and every load takes that many ms longer
//   500 chip deaf          the graphics chip does not answer from now on: the processor has to make the pictures
//   0 clean              removes the saves and pictures of earlier runs, then a file put-X becomes X. Here and not in the script
//                       that starts the emulator, because only here nobody else is using the card
//   0 black              the frames in which the program waits behind black count too. Else the time stands still then,
//                       so that frame 1 is the first of the menu, however long the start took
//   0 title                single player goes by way of the title screen and the page with three files, as the recorded routes do
//   60 lose saves/save-0001.sav     deletes that file
//   110 event home         calls the handler for HOME; also back, lid, open. The program itself runs on
//   120 wait players 2     ... until that many are in the lobby
//   120 wait left 1        real game: ... until that many are still playing
//   120 wait frame 900     ... until the game has come to that frame of its own
//   120 wait stopped        ... until an online game has stood still for 100 refreshes
//   200 wait measured      ... until the speed test has its results and only the graphics chip is left
//   200 wait tested        ... until all of the speed test is over
//   120 shot lobby name   both screens to sdmc:/3ds/katam/shots/name_{top,bottom}.bmp
//   80 film on            for a video: both screens of every refresh from now on, as they lie in memory, in film-N.raw, and the
//                         game's sound in film.pcm. "film off" ends it. About 0.5 MB a refresh: delete the files when they are cut
//   0 film game 4500 5400  the same while the game is in these frames of its own; up to 16 of these
//
// The first word after "shot" is the screen that must be on. On "game" the game
// must also have run, and its picture changed, since the picture before; "paused"
// is the game without that. If not,
// the program writes FAILED to autotest.txt and stops there.
//
// sdmc:/3ds/katam/autotest.txt gets a line per picture and "end" after a clean exit.
#include "../source/console/input.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../source/app.h"
#include "../source/app_wide.h"
#include "../source/menu.h"
#include "../source/dropped.h"
#include "../source/map/map.h"
#include "../source/net_if.h"
#include "../source/picture.h"
#include "../source/console/speedtest_ctr.h"
#include "../source/console/sound.h"
#include "../source/console/video.h"

#define DIR "sdmc:/3ds/katam/"

extern u8 sub_080551FC(void *kirby, u16 room, u8 x, u8 y); // the game's own warp
#pragma weak sub_080551FC
extern u32 PortFrameNumber(void); // counted by the game, so it is the same in a replay
extern void ObjectMain(void);
extern void PpuGlideOffset(int kirby, int *dx, int *dy);
#pragma weak PortFrameNumber
#pragma weak ObjectMain
#pragma weak PpuGlideOffset
#define KIRBY(i) (0x02020EE0 + (i) * 0x1A8u)
#define LINES 1200

static struct { u32 frame; char what[60]; } script[LINES];
static int count = -1, at;
static u32 frame, held, down, pulse, pulse_end, latched, mash, mash_end;
bool autotest_card_full, autotest_title;
int autotest_card_slow, autotest_picture = -1;
static int loudest;
static const char *on = "black"; // before the menu
static const char *const screens[] = {
    [SCR_MAIN] = "main", [SCR_MULTI] = "multi", [SCR_ONLINE] = "online", [SCR_LOCAL] = "local", [SCR_NEAR] = "near", [SCR_CONNECTING] = "connecting", [SCR_LOBBY] = "lobby",
    [SCR_SETTINGS] = "settings", [SCR_LINK] = "link", [SCR_FORGET] = "forget", [SCR_SAVES] = "saves", [SCR_SAVE_EDIT] = "edit", [SCR_MESSAGE] = "message", [SCR_GAME] = "game", [SCR_ROOM] = "room", [SCR_CREDITS] = "credits", [SCR_BUTTONS] = "buttons"};
static u32 next_game_frame, route_left, route_keys;
static FILE *route;
static bool in_game;
static u32 hashed; // the last frame whose state is in the log
static u32 gaps_seen;
static u32 stood; // refreshes since the last new game frame
static u32 play_frames, shot_frames, picture_hash, changes;
static touchPosition touch;
static int drag; // pixels down per frame, while a drag lasts
static char typed[64], shot[40];
static struct { int room, x, y; bool stay; } ending, apart;
static int glides_wanted, glide_shot;
static FILE *film, *film_pcm;
static bool film_on;
static struct { u32 from, to; } film_range[16];
static int film_ranges;
static u32 film_refresh, film_written;

// Kept in memory during play: writing to the card would disturb what is measured.
static char waiting[8000];
static size_t waiting_len;

static char path_lost[100];

static void flush(void) {
    FILE *f = waiting_len ? fopen(DIR "autotest.txt", "a") : NULL;
    if (!f) return;
    fwrite(waiting, 1, waiting_len, f);
    fclose(f);
    waiting_len = 0;
}

// The brightness of both screens for every frame shown: mean times ten, and the brightest.
static u32 trace_left, traced;
static char *trace;
static size_t trace_len;
#define TRACE_MAX 60000

static unsigned look(gfxScreen_t screen, unsigned *mean, unsigned *brightest) { // returns the mean of the outer 18 columns on each side
    u16 h, w;
    gfxScreenSwapBuffers(screen, false); // see save_screen()
    const u8 *fb = gfxGetFramebuffer(screen, GFX_LEFT, &h, &w);
    gfxScreenSwapBuffers(screen, false);
    u32 size = (u32)w * h * 3, sum = 0, n = 0, sides = 0, sides_n = 0, edge = (u32)w * 3 * 18;
    GSPGPU_InvalidateDataCache(fb, size);
    *brightest = 0;
    for (u32 i = 0; i < size; i += 31, n++) {
        sum += fb[i];
        if (fb[i] > *brightest) *brightest = fb[i];
        if (i < edge || i >= size - edge) sides += fb[i], sides_n++;
    }
    *mean = sum * 10 / n;
    return sides * 10 / sides_n;
}

static void trace_frame(void) {
    unsigned a, b, c, d;
    if (!trace_left) return;
    if (!trace) trace = malloc(TRACE_MAX);
    if (!trace) return;
    unsigned sides = look(GFX_TOP, &a, &b);
    look(GFX_BOTTOM, &c, &d);
    int n = snprintf(trace + trace_len, TRACE_MAX - trace_len, "%lu %s %u %u %u %u %u\n", ++traced, on, a, b, c, d, sides);
    if (n > 0 && trace_len + (size_t)n < TRACE_MAX) trace_len += (size_t)n;
    trace_left--;
}

static void trace_write(void) {
    FILE *f = trace ? fopen(DIR "brightness.txt", "w") : NULL;
    if (f) fwrite(trace, 1, trace_len, f), fclose(f);
}

static void log_line(const char *s) {
    int n = snprintf(waiting + waiting_len, sizeof waiting - waiting_len, "%lu %s\n", frame, s);
    if (n > 0 && waiting_len + (size_t)n < sizeof waiting) waiting_len += (size_t)n;
    if (strcmp(on, "game") && strcmp(on, "paused")) flush();
}

static void clean(void) {
    static const char *const dirs[] = {DIR, DIR "shots/", DIR "saves/", DIR "saves/deleted/"};
    char path[300], to[300];
    for (int put = 0; put < 2; put++)
        for (int i = 0; i < 4; i++) {
            __typeof__(opendir("")) d = opendir(dirs[i]);
            for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
                const char *n = e->d_name;
                bool old = i > 1 ? n[0] != '.' && strncmp(n, "put-", 4) : i ? strstr(n, ".bmp") != NULL : !strncmp(n, "online.", 7) || !strncmp(n, "online-", 7) || !strncmp(n, "single", 6);
                snprintf(path, sizeof path, "%s%s", dirs[i], n);
                if (!put && old) remove(path);
                if (put && i != 1 && !strncmp(n, "put-", 4)) snprintf(to, sizeof to, "%s%s", dirs[i], n + 4), rename(path, to);
            }
            if (d) closedir(d);
        }
}

static void load(void) {
    char line[100];
    count = 0;
    FILE *f = fopen(DIR "input.txt", "r");
    if (!f) return;
    while (count < LINES && fgets(line, sizeof line, f))
        if (sscanf(line, "%lu %59[^\r\n]", &script[count].frame, script[count].what) == 2) count++;
    fclose(f);
    if (count && !strcmp(script[0].what, "clean")) clean();
    if (count && sscanf(script[0].what, "trace %lu", &trace_left) != 1) trace_left = 0;
}

static u32 keys(const char *s) {
    static const struct { const char *name; u32 key; } names[] = {
        {"A", KEY_A}, {"B", KEY_B}, {"X", KEY_X}, {"Y", KEY_Y}, {"L", KEY_L}, {"R", KEY_R}, {"ZL", KEY_ZL}, {"ZR", KEY_ZR},
        {"START", KEY_START}, {"SELECT", KEY_SELECT}, {"UP", KEY_DUP}, {"DOWN", KEY_DDOWN}, {"LEFT", KEY_DLEFT}, {"RIGHT", KEY_DRIGHT}};
    char copy[60];
    u32 k = 0;
    snprintf(copy, sizeof copy, "%s", s);
    for (char *p = strtok(copy, "+"); p; p = strtok(NULL, "+"))
        for (size_t i = 0; i < sizeof names / sizeof *names; i++)
            if (!strcmp(p, names[i].name)) k |= names[i].key;
    return k;
}

static void stats(void) {
    char s[160];
    SoundStats a = sound_stats();
    snprintf(s, sizeof s, "stats: game frame %lu, sound gaps %lu, dry %lu, skips %lu, overflows %lu, %.0f ms held", play_frames, a.gaps, a.dry, a.skips, a.overflows, a.level_ms);
    log_line(s);
    if (nif_state() != NIF_PLAYING) return;
    NifStats n;
    nif_stats(&n);
    snprintf(s, sizeof s, "net: frame %lu, confirmed %lu, rollbacks %lu, deepest %d, stalls %lu, ping %d ms, %+d ppm", n.frame, n.confirmed,
             n.rollbacks, n.rollback_max, n.stalls, n.ping_ms, n.speed_ppm);
    log_line(s);
}

static void check_screen(const char *want) {
    char s[160];
    bool stopped = !strcmp(want, "stopped"), still = !strcmp(want, "still"), game = still || !strcmp(want, "game");
    if (still || stopped) want = "game";
    snprintf(s, sizeof s, "%s: on %s, wanted %s; %lu game frames and %lu new pictures since the last one", shot, on, want,
             play_frames - shot_frames, changes);
    if (strcmp(on, want) || (stopped && stood < 60) || (game && (play_frames - shot_frames < 10 || (changes < 2 && !still)))) {
        char f[180];
        snprintf(f, sizeof f, "FAILED %s. The end", s);
        log_line(f);
        flush();
        exit(1);
    }
    log_line(s);
    if (game) stats();
    shot_frames = play_frames;
    changes = 0;
}

void autotest_state(int screen, bool paused, uint32_t frames, const uint16_t *picture) {
    stood = screen == SCR_GAME && frames == play_frames ? stood + 1 : 0;
    on = screen == AUTOTEST_BLACK ? "black" : screen < 0 ? "page" : paused ? "paused" : screens[screen];
    if (!picture) return;
    if (frames < shot_frames) shot_frames = 0;
    play_frames = frames;
    SoundStats a = sound_stats();
    if (a.gaps != gaps_seen) {
        char s[60];
        snprintf(s, sizeof s, "sound gap at game frame %lu", frames);
        if (a.gaps > gaps_seen) log_line(s);
        gaps_seen = a.gaps;
    }
    if (route && frames % 500 == 0) {
        char s[60];
        snprintf(s, sizeof s, "hash %lu %016llx", frames, app_state_hash());
        log_line(s);
        hashed = frames;
    }
    AppPicture p;
    app_picture(&p);
    u32 h = 0;
    for (int y = 0; y < p.height; y++)
        for (int x = y % 7; x < p.width; x += 7) h = h * 31 + p.pixels[y * p.stride + x];
    changes += h != picture_hash;
    picture_hash = h;
}

static char waited_for[20];
static bool count_black;

static bool reached(void) {
    int players, here = 0;
    unsigned long game_frame;
    if (!waited_for[0]) return true;
    if (sscanf(waited_for, "frame %lu", &game_frame) == 1) return in_game && next_game_frame >= game_frame;
    if (!strcmp(waited_for, "stopped")) return stood > 100;
    if (!strcmp(waited_for, "tested")) return !speedtest_page_busy();
    if (!strcmp(waited_for, "measured")) return !speedtest_running();
    if (sscanf(waited_for, "left %d", &players) == 1) {
        NifLobby l;
        NifStats st;
        nif_lobby(&l);
        nif_stats(&st);
        return !strcmp(on, "game") && __builtin_popcount(people_here(&l, st.cpu_mask)) <= players;
    }
    NifLobby l;
    nif_lobby(&l);
    int slot, colour;
    if (sscanf(waited_for, "colour %d %d", &slot, &colour) == 2) return slot >= 0 && slot < APP_PLAYERS && l.player[slot].colour == colour;
    if (sscanf(waited_for, "players %d", &players) != 1) return !strcmp(on, waited_for);
    for (int i = 0; i < APP_PLAYERS; i++) here += l.player[i].present;
    return here >= players;
}

// "route NAME": from the next start of the game on, the buttons come from
// sdmc:/3ds/katam/NAME, by game frame: "frames mask" per line, mask in hex.
static u32 route_step(void) {
    static u32 done;
    if (!route) return 0;
    if (next_game_frame == 0) done = 0;
    if (next_game_frame + 1 == done && nif_state() == NIF_PLAYING) return route_keys; // a stall: that frame is still to come
    if (next_game_frame != done) return 0; // paused, or not in the game
    if (!route_left && fscanf(route, "%lu %lx", &route_left, &route_keys) != 2) {
        fclose(route);
        route = NULL;
        if (done != hashed) {
            char s[60];
            snprintf(s, sizeof s, "hash %lu %016llx", done, app_state_hash());
            log_line(s);
        }
        log_line("route finished");
        return 0;
    }
    route_left--;
    done++;
    return route_keys;
}

#include "../../port/core/wide_rect.h"
static struct { u32 object, id; int health; } foe[16];
static int foes;
static int foe_list(bool edge) { // edge: fills foe[]. Otherwise: how many of foe[] were not hit
    u32 level = 0x02023530, list = 0;
    int cx = *(volatile s32 *)(level + 0x0C) >> 8, cy = *(volatile s32 *)(level + 0x10) >> 8, wx, wy, left = 0;
    u16 room = *(volatile u16 *)(KIRBY(0) + 0x60);
    PortWideCorner(room, *(volatile u16 *)(level + 0xBC), *(volatile u16 *)(level + 0xBE), cx, cy, &wx, &wy);
    if (edge) foes = 0;
    for (u32 p = 0; p < 4; p++, level += 0x668) {
        if (*(volatile u16 *)(level + 0x5F8) != room) continue;
        list = *(volatile u32 *)(level + 0x1F0);
        for (int i = 0; list && i < 64; i++, list = *(volatile u32 *)list) {
            u32 o = *(volatile u32 *)(list + 8) - 0x56, id = *(volatile u32 *)(o + 0xB0);
            int x = *(volatile s32 *)(o + 0x40) >> 8, y = *(volatile s32 *)(o + 0x44) >> 8, health = *(volatile s16 *)(o + 0x80);
            if (*(volatile u8 *)(o + 0x82) >= 0x38 || health <= 0) continue; // no enemy, or defeated
            if (!edge) {
                for (int k = 0; k < foes; k++) left += foe[k].object == o && foe[k].id == id && health >= foe[k].health;
            } else if (foes < 16 && x >= wx && x < wx + PORT_VIEW_W && y >= wy && y < wy + PORT_VIEW_H
                       && !(x >= cx && x < cx + 240 && y >= cy && y < cy + 160)) {
                foe[foes].object = o, foe[foes].id = id, foe[foes++].health = health;
            }
        }
    }
    return left;
}

static struct { int room, x, y, tries, check; bool done[4]; } warp;
static void warp_step(void) {
    if (warp.tries && sub_080551FC) {
        warp.tries--;
        for (u32 s = 0; s < 4; s++)
            if (!warp.done[s]) warp.done[s] = sub_080551FC((void *)KIRBY(s), (u16)warp.room, (u8)warp.x, (u8)warp.y);
        if (warp.done[0] && !warp.check) warp.check = 120;
        if (warp.done[0] && warp.done[1] && warp.done[2] && warp.done[3]) warp.tries = 0;
        if (warp.tries || warp.done[0]) return;
    }
    if (!warp.room || (warp.check && --warp.check)) return;
    char s[80];
    int in = *(volatile u16 *)(KIRBY(0) + 0x60);
    snprintf(s, sizeof s, in == warp.room ? "in room %d" : "FAILED: in room %d, not in %d", in, warp.room);
    log_line(s);
    warp.room = 0;
}

void autotest_next(uint32_t game_frame) { next_game_frame = game_frame, in_game = true; }

void input_scan(void) {
    if (count < 0) load();
    hidScanInput(); // keep the real path running too
    if ((count_black || strcmp(on, "black")) && reached()) frame++, waited_for[0] = 0;
    for (; at < count && script[at].frame <= frame; at++) {
        const char *w = script[at].what;
        int x, y, room;
        char name[8], want[12];
        if (sscanf(w, "drag %d %d %d", &x, &y, &drag) == 3) {
            touch = (touchPosition){(u16)x, (u16)y};
            pulse = KEY_TOUCH, pulse_end = frame + 20;
        } else if (!strncmp(w, "touch door", 10)) {
            touch = (touchPosition){(u16)(map_door_x() + 24), 225};
            pulse = KEY_TOUCH, pulse_end = frame + 4;
        } else if (sscanf(w, "touch %d %d", &x, &y) == 2) {
            touch = (touchPosition){(u16)x, (u16)y};
            pulse = KEY_TOUCH, pulse_end = frame + 4;
        } else if (sscanf(w, "mash %7s %lu", name, &mash_end) == 2) mash = keys(name);
        else if (sscanf(w, "warp %d %d %d", &room, &x, &y) == 3) {
            warp.room = room, warp.x = x, warp.y = y, warp.tries = 180, warp.check = 0;
            memset(warp.done, 0, sizeof warp.done);
        } else if (sscanf(w, "ability %d", &x) == 1) {
            for (int s = 0; s < 4; s++) *(volatile u8 *)(KIRBY(s) + 0x103) = (u8)x;
        } else if (!strcmp(w, "foes edge")) {
            foe_list(true);
            char s[60];
            snprintf(s, sizeof s, "enemies at the edge: %d", foes);
            log_line(s);
        } else if (!strcmp(w, "foes hit")) {
            int left = foe_list(false);
            char s[80];
            snprintf(s, sizeof s, "%senemies at the edge: %d of %d hit", !foes || left ? "FAILED: " : "", foes - left, foes);
            log_line(s);
        } else if (!strncmp(w, "route ", 6)) {
            char path[80];
            snprintf(path, sizeof path, DIR "%s", w + 6);
            route = fopen(path, "r"), route_left = 0;
            if (!route) {
                log_line("FAILED: the route is not on the card. The end");
                flush();
                exit(1);
            }
        }
        else if (sscanf(w, "ending %d %d %d", &ending.room, &ending.x, &ending.y) == 3) {}
        else if (sscanf(w, "fight %d %d %d", &ending.room, &ending.x, &ending.y) == 3) ending.stay = true;
        else if (sscanf(w, "apart %d %d %d", &apart.room, &apart.x, &apart.y) == 3) {}
        else if (sscanf(w, "glide %d", &glides_wanted) == 1) glide_shot = 0;
        else if (!strcmp(w, "black")) count_black = true;
        else if (!strcmp(w, "film on")) film_on = true;
        else if (!strcmp(w, "film off")) film_on = false;
        else if (film_ranges < 16 && sscanf(w, "film game %lu %lu", &film_range[film_ranges].from, &film_range[film_ranges].to) == 2) film_ranges++;
        else if (!strcmp(w, "title")) autotest_title = true;
        else if (!strcmp(w, "stats")) stats();
        else if (!strncmp(w, "picture ", 8)) {
            PictureSize to = PICTURE_WIDE;
            picture_parse(&to, w + 8), autotest_picture = (int)to;
        }
        else if (sscanf(w, "card slow %d", &autotest_card_slow) == 1) {}
        else if (!strcmp(w, "chip deaf")) video_chip_deaf();
        else if (!strcmp(w, "event home")) platform_test_event(APTHOOK_ONSUSPEND);
        else if (!strcmp(w, "event back")) platform_test_event(APTHOOK_ONRESTORE);
        else if (!strcmp(w, "event lid")) platform_test_event(APTHOOK_ONSLEEP);
        else if (!strcmp(w, "event open")) platform_test_event(APTHOOK_ONWAKEUP);
        else if (!strncmp(w, "lose ", 5)) snprintf(path_lost, sizeof path_lost, DIR "%s", w + 5), remove(path_lost);
        else if (!strncmp(w, "wait ", 5)) {
            snprintf(waited_for, sizeof waited_for, "%s", w + 5);
            at++;
            break;
        }
        else if (!strncmp(w, "cardfull ", 9)) autotest_card_full = w[9] == '1';
        else if (!strcmp(w, "hang")) {
            log_line("hanging on purpose");
            flush();
            for (;;) __asm__ volatile("");
        }
        else if (!strncmp(w, "hold ", 5)) latched = keys(w + 5);
        else if (!strncmp(w, "type ", 5)) snprintf(typed, sizeof typed, "%s", w + 5);
        else if (sscanf(w, "shot %11s %39s", want, shot) == 2) check_screen(want);
        else pulse = keys(w), pulse_end = frame + 4;
    }
    warp_step();
    if (frame >= pulse_end) pulse = 0, drag = 0;
    touch.py = (u16)(touch.py + drag);
    u32 now = pulse | latched | (frame < mash_end && frame % 12 < 6 ? mash : 0) | (in_game ? route_step() : 0);
    in_game = false;
    down = now & ~held;
    held = now;
}

u32 input_down(void) { return down; }
u32 input_held(void) { return held; }
void input_touch(touchPosition *t) { *t = touch; }

bool autotest_typed(char *out, size_t size) {
    bool any = typed[0] != 0;
    if (any) snprintf(out, size, "%s", typed);
    log_line(any ? "keyboard answered" : "keyboard cancelled");
    typed[0] = 0;
    return any;
}

// Film. A record is 'FILM', the refresh, the game frame, 1 in a game, the ms since the console started, then the top and the
// bottom screen, 3 bytes a dot, columns from the left, each from the bottom up. Sound: 'SND ', the game frame, the number of stereo samples, the samples.

static bool filming(void) {
    if (film_on) return true;
    if (strcmp(on, "game")) return false;
    for (int i = 0; i < film_ranges; i++)
        if (play_frames >= film_range[i].from && play_frames < film_range[i].to) return true;
    return false;
}

// Copied first: written straight from the screen's memory, an emulator stores pages of something else.
static u32 film_screen(gfxScreen_t screen, u8 *to) {
    u16 h, w;
    gfxScreenSwapBuffers(screen, false); // see save_screen()
    const u8 *fb = gfxGetFramebuffer(screen, GFX_LEFT, &h, &w);
    gfxScreenSwapBuffers(screen, false);
    GSPGPU_InvalidateDataCache(fb, (u32)w * h * 3);
    memcpy(to, fb, (u32)w * h * 3);
    return (u32)w * h * 3;
}

static void film_frame(void) {
    film_refresh++;
    if (!filming()) return;
    if (film && film_written % 1000 == 0) fclose(film), film = NULL; // no file over 2 GB
    if (!film) {
        char path[60];
        snprintf(path, sizeof path, DIR "film-%lu.raw", film_written / 1000);
        film = fopen(path, "wb");
        if (!film) return;
        setvbuf(film, NULL, _IOFBF, 32768); // a record goes to the card in one piece
    }
    static u8 *record;
    if (!record) record = malloc(20 + (400 + 320) * 240 * 3);
    if (!record) return;
    const u32 head[5] = {0x4D4C4946, film_refresh, play_frames, !strcmp(on, "game"), (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000))};
    memcpy(record, head, 20);
    u32 n = 20 + film_screen(GFX_TOP, record + 20);
    n += film_screen(GFX_BOTTOM, record + n);
    fwrite(record, 1, n, film);
    film_written++;
}

static void save_screen(gfxScreen_t screen, const char *suffix) {
    u16 h, w; // the framebuffer lies on its side
    char path[120];
    // gfxGetFramebuffer() gives the hidden buffer. Two swaps in a row show us
    // the one the player sees and leave the screen as it was.
    gfxScreenSwapBuffers(screen, false);
    const u8 *fb = gfxGetFramebuffer(screen, GFX_LEFT, &h, &w);
    gfxScreenSwapBuffers(screen, false);
    GSPGPU_InvalidateDataCache(fb, (u32)w * h * 3);
    u32 size = (u32)w * h * 3;
    u8 *out = malloc(size + 54), *p = out ? out + 54 : NULL;
    if (!out) return;
    memset(out, 0, 54);
    memcpy(out, "BM", 2);
    u32 head[] = {size + 54, 0, 54, 40, w, h, 1 | 24 << 16, 0, size};
    memcpy(out + 2, head, sizeof head);
    for (u32 y = 0; y < h; y++) // bottom row first, as in the framebuffer
        for (u32 x = 0; x < w; x++, p += 3) memcpy(p, fb + (x * h + y) * 3, 3);
    snprintf(path, sizeof path, DIR "shots/%s_%s.bmp", shot, suffix);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(out, 1, size + 54, f);
        fclose(f);
    }
    free(out);
}

// Changes the game's memory, but only by its state and frame number: every console and every replay does the same.
void autotest_frame(void) {
    if (!ending.room || !PortFrameNumber || !sub_080551FC || !ObjectMain) return;
    u32 f = PortFrameNumber();
    for (int i = 0; i < 4 && f > 60 && f < 1700 && f % 200 == 1; i++) {
        bool other = apart.room && i == 1;
        int room = other ? apart.room : ending.room;
        if (*(u16 *)(KIRBY(other ? 1 : 0) + 0x60) != room)
            sub_080551FC((void *)KIRBY(i), (u16)room, (u8)(other ? apart.x : ending.x), (u8)(other ? apart.y : ending.y));
    }
    for (int i = 0; i < 4 && (f < 1800 || ending.stay); i++) *(u8 *)(KIRBY(i) + 0x100) = 6;
    if (f != 1801 || ending.stay) return;
    for (u32 t = *(u32 *)0x03002560, n = 0; t != 0x03000000 && n < 200; t = 0x03000000 + *(u16 *)(t + 4), n++) {
        u32 off = *(u16 *)(t + 6), p = *(u16 *)(t + 18) & 0x10 ? 0x02000000 + off * 4 : 0x03000000 + off;
        if (*(u32 *)(t + 8) == (u32)ObjectMain && *(u8 *)(p + 0x82) == 0x51) *(u16 *)(p + 0x80) = 0, log_line("the last fight is won");
    }
}

// A picture of each frame shown, from the first with a long glide on.
static void look_for_glide(void) {
    char line[90];
    if (!glides_wanted || !PpuGlideOffset || !PortFrameNumber || shot[0]) return;
    for (int i = 0; i < 4; i++) {
        AppPlayerPos p = {0};
        int dx, dy;
        PpuGlideOffset(i, &dx, &dy);
        if (!app_player_pos(i, &p) || !p.visible) continue;
        if (!glide_shot && (abs(dx) + abs(dy) < 6 || p.x < 20 || p.x > 220 || p.y < 20 || p.y > 140)) continue;
        snprintf(line, sizeof line, "glide%d frame %lu kirby %d at %d %d drawn %+d %+d", glide_shot, PortFrameNumber(), i, p.x, p.y, dx, dy);
        log_line(line);
        snprintf(shot, sizeof shot, "glide%d", glide_shot);
    }
    if (!shot[0]) return;
    glide_shot++, glides_wanted--;
}

void autotest_after_frame(void) {
    if (count < 0) load();
    trace_frame();
    film_frame();
    look_for_glide();
    if (!shot[0]) return;
    mkdir(DIR "shots", 0777);
    flush();
    gspWaitForVBlank(); // GPU done, swapped and on display
    gspWaitForVBlank();
    save_screen(GFX_TOP, "top");
    save_screen(GFX_BOTTOM, "bottom");
    shot[0] = 0;
}

void autotest_note(const char *s) { log_line(s); } // not written during play: that takes 40 ms
void autotest_end(void) {
    trace_write();
    if (film) fclose(film);
    if (film_pcm) fclose(film_pcm);
    log_line("end"), flush(); }

void autotest_sound(const int16_t *stereo, size_t n) {
    if (film_ranges || film_on) { // all of the game's sound: what is cut from it is decided later
        if (!film_pcm) film_pcm = fopen(DIR "film.pcm", "wb");
        const u32 head[3] = {0x20444E53, next_game_frame, (u32)n};
        if (film_pcm) fwrite(head, 1, sizeof head, film_pcm), fwrite(stereo, 4, n, film_pcm);
    }
    for (size_t i = 0; i < n * 2; i++)
        if (abs(stereo[i]) > loudest) loudest = abs(stereo[i]);
}

void autotest_play_over(uint32_t frames, uint32_t gaps, uint32_t skips, uint32_t overflows, uint32_t cpu_misses, uint32_t gpu_misses) {
    char s[160];
    snprintf(s, sizeof s, "played: %lu frames, loudest sample %d, sound gaps %lu, skips %lu, overflows %lu, missed refreshes cpu %lu gpu %lu", frames, loudest,
             gaps, skips, overflows, cpu_misses, gpu_misses);
    log_line(s);
    loudest = 0;
    flush();
}

void autotest_missed(uint32_t frames, uint32_t refreshes, float ms) {
    char s[90];
    snprintf(s, sizeof s, "late at game frame %lu: %lu refreshes, %.1f ms of work", frames, refreshes, ms);
    log_line(s);
}

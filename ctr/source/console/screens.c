#include "screens.h"
#include "build_id.h"
#include "video.h"
#include <stdio.h>

static void title(const char *s) {
    box(0, 0, 400, 44, PANEL);
    text_center(200, 8, 0.85f, WHITE, s);
}

static float shade;

void screens_shade(float black) { shade = black; }

void draw_shade(float width, float black) {
    if (black > 0) box(0, 0, width, 240, C2D_Color32f(0, 0, 0, black));
}

void draw_black(int busy) {
    video_begin();
    video_top(C2D_Color32(0, 0, 0, 255));
    for (int i = 0; busy && i < 3; i++) box((float)(188 + i * 10), 118, 4, 4, i == busy % 3 ? GREY : C2D_Color32(60, 60, 60, 255));
    video_bottom(C2D_Color32(0, 0, 0, 255));
    video_end();
}

void draw_notice(float y, const char *notice) {
    if (!notice || !*notice) return;
    box(0, y, 320, 48, C2D_Color32(110, 50, 40, 255));
    text_wrap(8, y + 3, 0.42f, WHITE, 304, notice);
}

static void player_row(const NifLobby *l, int i, float x, float y, float width, const char *right, const char *nobody) {
    const NifPlayer *p = &l->player[i];
    char name[40];
    box(x, y, width, 28, p->present ? PANEL : C2D_Color32(38, 33, 72, 255));
    box(x, y, 8, 28, player_rgba(i));
    snprintf(name, sizeof name, "%d  %s%s", i + 1, p->present ? p->tag : nobody, p->present && i == l->local_slot ? " (you)" : "");
    text(x + 18, y + 5, 0.6f, p->present ? player_rgba(i) : GREY, name);
    if (p->present) text(x + width - 8 - text_width(0.5f, right), y + 7, 0.5f, GREY, right);
}

void draw_players(const NifLobby *l, float y, uint8_t cpu_mask, int ping_ms) {
    for (int i = 0; i < APP_PLAYERS; i++, y += 32) {
        char right[16] = "";
        if (cpu_mask >> i & 1) snprintf(right, sizeof right, "CPU");
        else if (i == l->local_slot && ping_ms >= 0) snprintf(right, sizeof right, "%d ms", ping_ms);
        player_row(l, i, 10, y, 300, right, "computer");
    }
}

static void draw_lobby(const NifLobby *l, NifState net) {
    char s[96];
    title("Lobby");
    for (int i = 0; i < APP_PLAYERS; i++) {
        int ping = l->player[i].ping_ms, n = 0;
        s[0] = 0;
        if (i == l->leader_slot) n = snprintf(s, sizeof s, "can start");
        if (ping >= 0) snprintf(s + n, sizeof s - (size_t)n, "%s%d ms", n ? ", " : "", ping);
        player_row(l, i, 20, (float)(54 + i * 34), 360, s, "waiting...");
    }
    if (net == NIF_STARTING) snprintf(s, sizeof s, "Sharing the save... %d%%", l->start_percent);
    else if (l->can_start) snprintf(s, sizeof s, "START: begin the game");
    else if (l->leader_slot >= 0 && l->leader_slot == l->local_slot) snprintf(s, sizeof s, "Waiting for a second player");
    else if (l->leader_slot >= 0) snprintf(s, sizeof s, "Waiting for player %d to press START", l->leader_slot + 1);
    else s[0] = 0;
    text_center(200, 200, 0.65f, YELLOW, s);
}

static const char *link_text(LinkState s) {
    switch (s) {
    case LINK_UNPAIRED: return "No Mac is paired yet.";
    case LINK_PAIRING: return "Looking for the Mac...";
    case LINK_SEARCHING: return "Paired. The Mac is not answering; logs wait on the SD card.";
    case LINK_CONNECTED: return "Connected to the Mac.";
    case LINK_REFUSED: return "The Mac did not accept that code. Ask it for a new one.";
    default: return "The link is off.";
    }
}

void draw_menu(const Menu *m, const Config *cfg, const NifLobby *lobby, NifState net, LinkState link, const char *about,
               const char *notice) {
    static const char *const titles[] = {
        [SCR_MAIN] = "Kirby & the Amazing Mirror", [SCR_ONLINE] = "Multiplayer", [SCR_CONNECTING] = "Connecting",
        [SCR_LOBBY] = "Lobby", [SCR_SETTINGS] = "Settings", [SCR_LINK] = "Debug link", [SCR_MESSAGE] = "Notice", [SCR_GAME] = ""};
    char s[160];
    video_top(NAVY);
    if (m->screen == SCR_LOBBY) draw_lobby(lobby, net);
    else title(titles[m->screen]);
    for (int i = 0; i < menu_rows(m); i++) {
        float y = (float)(menu_rows(m) > 4 ? 54 + i * 36 : 62 + i * 42);
        menu_row_text(m, cfg, i, s, sizeof s);
        if (i == m->cursor) box(40, y - 5, 320, 34, PANEL);
        text(56, y, 0.72f, i == m->cursor ? YELLOW : WHITE, s);
    }
    if (m->screen == SCR_LINK) text_wrap(40, 196, 0.5f, GREY, 320, link_text(link));
    if (m->screen == SCR_MESSAGE) text_wrap(30, 80, 0.65f, WHITE, 340, m->message);
    if (m->screen == SCR_CONNECTING) {
        snprintf(s, sizeof s, "Connecting to %s ...", cfg->server);
        text_center(200, 105, 0.65f, WHITE, s);
    }

    draw_shade(400, shade);
    video_bottom(NAVY);
    const char *keys = "A: choose     B: back";
    if (m->screen == SCR_MAIN) keys = "A: choose     START: quit";
    if (m->screen == SCR_CONNECTING || m->screen == SCR_LOBBY) keys = "B: leave";
    if (m->screen == SCR_MESSAGE) keys = "A: OK";
    text_center(160, 12, 0.6f, WHITE, keys);
    if (m->screen == SCR_MAIN) {
        text_wrap(14, 48, 0.45f, GREY, 292, about);
        snprintf(s, sizeof s, "%s\nBuild %s", app_name, BUILD_ID_TEXT);
        text_wrap(14, 128, 0.45f, GREY, 292, s);
    } else if (m->screen == SCR_SETTINGS) {
        if (APP_VERSION) snprintf(s, sizeof s, "Version %d\nBuild %s", APP_VERSION, BUILD_ID_TEXT);
        else snprintf(s, sizeof s, "Test version\nBuild %s", BUILD_ID_TEXT);
        text_center(160, 90, 0.6f, GREY, s);
    } else if (m->screen == SCR_LOBBY) {
        snprintf(s, sizeof s, "Server: %s", cfg->server);
        text_center(160, 60, 0.6f, GREY, s);
        text_center(160, 90, 0.5f, GREY, "Everyone needs the same ROM\nand the same build.");
    } else if (m->screen == SCR_ONLINE) {
        text_wrap(14, 60, 0.5f, GREY, 292,
                  "Ask the host for their address. It looks like 203.0.113.5, sometimes with a port: 203.0.113.5:27885");
    } else if (m->screen == SCR_LINK) {
        text_wrap(14, 48, 0.45f, GREY, 292,
                  "For testing. Sends logs and problem reports to one Mac on your own network, over Wi-Fi. It never goes over "
                  "the internet. Start devlink on the Mac, choose Pair, and type the code it shows. Off: logs stay on the SD card.");
    }
    draw_notice(192, notice);
    draw_shade(320, shade);
}

void draw_plain(const char *heading, const char *body, const char *keys) {
    video_begin();
    video_top(NAVY);
    title(heading);
    text_wrap(24, 60, 0.55f, WHITE, 352, body);
    video_bottom(NAVY);
    text_wrap(20, 60, 0.6f, WHITE, 280, keys);
    video_end();
}

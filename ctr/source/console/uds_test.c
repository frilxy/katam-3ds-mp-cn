#include "uds_test.h"
#include "input.h"
#include "platform.h"
#include "ui_draw.h"
#include "uds_link.h"
#include "uds_measure.h"
#include "video.h"
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define REPORT "/3ds/katam/wireless.txt"

static UiView view;
static bool new_report, shell;
static unsigned tapped;
static int deeds[3];

// Opened and closed for each line, so that a freeze loses nothing.
static void write_line(const char *line) {
    FILE *f = fopen("sdmc:" REPORT, new_report ? "w" : "a");
    new_report = false;
    if (!f) return;
    fprintf(f, "%s\n", line);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
}

// Also what was tapped, for the next refresh. False: the program is being closed.
static bool refresh(void) {
    touchPosition t = {0};
    Menu none = {0};
    if (!aptMainLoop()) return false;
    video_wait_refresh();
    input_scan();
    bool down = input_held() & KEY_TOUCH;
    if (down) input_touch(&t);
    const MapInput finger = {down, (int16_t)t.px, (int16_t)t.py};
    video_begin();
    int hit = ui_draw(&view, &finger, 0);
    video_end();
    tapped = ui_keys(&view, hit, &none);
    return true;
}

static void page(const char *text, const char *a, const char *b, int percent) {
    ui_page(&view, "Wireless test", text, a, b);
    view.icon = UI_ICON_SETTINGS;
    if (percent >= 0) view.progress = percent;
}

static void look_at_lid(void) {
    static bool closed;
    u8 open = 1;
    if (!shell) return;
    if (R_FAILED(PTMU_GetShellState(&open))) {
        shell = false;
        ptmuExit();
        return;
    }
    if (closed && open) deeds[DEED_LID]++;
    closed = !open;
}

static bool frame(const char *text, int percent) {
    page(text, NULL, "Cancel", percent);
    if (!refresh()) return false;
    look_at_lid();
    return !(input_down() & KEY_B || tapped & MK_B);
}

static aptHookCookie cookie;
static void on_apt(APT_HookType type, void *arg) {
    (void)arg;
    if (type == APTHOOK_ONRESTORE) deeds[DEED_HOME]++;
    if (type == APTHOOK_ONWAKEUP) deeds[DEED_SLEEP]++;
    // The rest of the program does not have to know that this is running.
    if (type != APTHOOK_ONRESTORE && type != APTHOOK_ONWAKEUP) uds_link_cut(type == APTHOOK_ONEXIT);
}

static void allow(bool home, bool sleep) {
    aptSetHomeAllowed(home);
    aptSetSleepAllowed(sleep);
}
static int done(Deed d) { return d == DEED_LID && !shell ? -1 : deeds[d]; }

int uds_test_line_count(void) { return uds_measure_line_count(); }
const char *uds_test_line(int i) { return uds_measure_line(i); }

void uds_test_page(const uint8_t build[16]) {
    char text[sizeof view.text], line[120];
    s64 v = 0;
    const bool is_new = platform_is_new3ds();
    MeasureHost h = {.fast = is_new, .frame = frame, .write = write_line, .allow = allow, .done = done};
    memcpy(h.build, build, sizeof h.build);
    new_report = true;
    bool emulator = R_SUCCEEDED(svcGetSystemInfo(&v, 0x20000, 0)) && v != 0;
    snprintf(line, sizeof line, "Local wireless, %s 3DS%s, build %02x%02x%02x%02x, %lu KB heap free", is_new ? "New" : "Old", emulator ? " (EMULATOR)" : "", build[0], build[1],
             build[2], build[3], (envGetHeapSize() - (u32)mallinfo().uordblks) >> 10);
    write_line(line);
    shell = R_SUCCEEDED(ptmuInit());
    aptHook(&cookie, on_apt, NULL);
    video_forget_refreshes();
    const char *why = uds_measure(&h);
    aptUnhook(&cookie);
    if (shell) ptmuExit();
    shell = false;
    snprintf(text, sizeof text, "%s", why ? why : uds_measure_verdict());
    for (bool first = true; ; first = false) {
        page(text, "Back", NULL, -1);
        snprintf(view.help, sizeof view.help, "%s", "File: " REPORT);
        if (!refresh() || (!first && (input_down() & (KEY_A | KEY_B) || tapped & MK_A))) break;
    }
    video_forget_refreshes();
}

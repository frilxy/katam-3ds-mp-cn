// Local wireless on a console or in the emulator, without the game. Result: 3ds/katam/uds_test.txt
//
// Every way that needs no second console: start, look around, host, give up, start again, in all orders and at any
// moment, also as if HOME or sleep came. Then the measuring page, which on its own ends with "No other console".
// With 3ds/katam/uds_page.txt on the card only the page: for two of them.
#include "../source/console/input.h"
#include "diag.h"
#include "../source/console/platform.h"
#include "../source/console/uds_link.h"
#include "../source/console/uds_sys.h"
#include "../source/console/uds_test.h"
#include "../source/console/ui_draw.h"
#include "../source/console/video.h"
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// What the rest of the program would do
static bool sockets;
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text) { (void)e, (void)a, (void)b, (void)text; }
bool platform_is_new3ds(void) { bool is = false; return R_SUCCEEDED(APT_CheckNew3DS(&is)) && is; }
u64 platform_ms(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000); }
bool network_used(unsigned user) { return user == NET_FOR_LINK && sockets; }
void network_down(unsigned user) { if (user == NET_FOR_LINK) sockets = false; }
bool link_stop_within(uint32_t ms) { (void)ms; return true; }

static int bad;
static void say(const char *s) {
    FILE *f = fopen("sdmc:/3ds/katam/uds_test.txt", "a");
    if (!f) return;
    fprintf(f, "%s\n", s);
    fflush(f), fsync(fileno(f)), fclose(f);
}
static void check(bool ok, const char *what) {
    char s[300];
    if (!ok) bad++;
    snprintf(s, sizeof s, "%s %s; state %d %s", ok ? "ok  " : "FAIL", what, uds_link_state(), uds_link_error());
    say(s);
}
// --- The page: pictures of it, and the button at its end ---------------------------

static char shot[24];
static int over; // refreshes since the page has its result
static void save(gfxScreen_t screen, const char *suffix) {
    u16 h, w;
    char path[80];
    const u8 *fb = gfxGetFramebuffer(screen, GFX_LEFT, &h, &w);
    u32 size = w * h * 3, head[13] = {size + 54, 0, 54, 40, w, h, 24 << 16 | 1, 0, size, 0, 0, 0, 0};
    snprintf(path, sizeof path, "sdmc:/3ds/katam/shots/uds_%s_%s.bmp", shot, suffix);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite("BM", 1, 2, f), fwrite(head, 1, sizeof head, f);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) fwrite(fb + (x * h + y) * 3, 1, 3, f);
    fclose(f);
}
void autotest_after_frame(void) {
    if (!shot[0]) return;
    C3D_FrameSync(), gspWaitForVBlank(), gspWaitForVBlank();
    save(GFX_TOP, "top"), save(GFX_BOTTOM, "bottom");
    shot[0] = 0;
}
void input_scan(void) {
    hidScanInput();
    const int n = uds_test_line_count();
    const char *last = n ? uds_test_line(n - 1) : "";
    over = uds_link_state() == UDS_OFF && (!strncmp(last, "END", 3) || !strncmp(last, "Ended", 5)) ? over + 1 : 0;
    if (over == 60) strcpy(shot, "result");
}
u32 input_down(void) { return hidKeysDown() | (over == 90 ? KEY_A : 0); }
u32 input_held(void) { return hidKeysHeld(); }
void input_touch(touchPosition *t) { hidTouchRead(t); }

// The longest texts, as the page would show them.
static void pictures(void) {
    static const char *const texts[] = {
        "Looking for the other console...\n\nStart the test there too.",
        "Measuring. Don't move the consoles.\n\n60 a second each way, a thread answers at once",
        "1 of 3\n\nClose this lid for 3 seconds.",
        "2 of 3\n\nPress HOME, wait 3 seconds and come back.",
        "3 of 3\n\nClose this lid again for 5 seconds.",
        "Now look at the other console.",
        "There and back: 133 ms, 99% 150 ms\nBy a thread: 25.5 ms, 99% 37.5 ms\nLost: 10.0% from the host, 10.0% to it\nGame slower: host 0.92 ms, guest 1.96\n"
        "Losses from 180 frames a second on\nLid not done, HOME not done, asleep not done",
        "Can't use local wireless. Is wireless switched on? (C8A113EA)",
    };
    static UiView v;
    const MapInput none = {0};
    for (int i = 0; i < (int)(sizeof texts / sizeof *texts); i++) {
        ui_page(&v, "Wireless test", texts[i], NULL, "Cancel");
        v.icon = UI_ICON_SETTINGS;
        if (i > 5) snprintf(v.help, sizeof v.help, "%s", "File: /3ds/katam/wireless.txt");
        if (i < 6) v.progress = 15 * i;
        for (int k = 0; k < 40 && aptMainLoop(); k++) {
            if (k == 35) snprintf(shot, sizeof shot, "text%d", i);
            video_wait_refresh();
            video_begin(), ui_draw(&v, &none, 0), video_end();
        }
    }
}

static UdsState until(UdsState want, u32 ms) {
    u64 end = platform_ms() + ms;
    while (uds_link_state() != want && platform_ms() < end && aptMainLoop()) uds_link_poll(), svcSleepThread(5000000);
    return uds_link_state();
}

static void ways(void) {
    const UdsInfo info = {.proto = 1, .tag = "Host", .players = 1};
    UdsGame g[UDS_GAMES_MAX];
    UdsEvent e;
    char s[160];
    int heap = mallinfo().uordblks;
    sockets = true;
    check(uds_link_scan() && !sockets, "asked to look around, the debug link's sockets are closed");
    check(until(UDS_SCANNING, 5000) == UDS_SCANNING, "looking around");
    snprintf(s, sizeof s, "     the service started in %lu us", uds_link_took_us());
    say(s);
    u64 end = platform_ms() + 10000;
    while (uds_link_scans() < 3 && platform_ms() < end) svcSleepThread(5000000);
    snprintf(s, sizeof s, "     one look takes %lu us, games: %d", uds_link_took_us(), uds_link_games(g, UDS_GAMES_MAX));
    say(s);
    check(uds_link_scans() >= 3 && uds_link_games(g, UDS_GAMES_MAX) == 0, "three looks, nobody there");
    check(uds_link_host(&info) && until(UDS_HOSTING, 5000) == UDS_HOSTING, "hosting");
    for (int i = 0; i < 30; i++) uds_link_poll(), svcSleepThread(5000000);
    check(uds_link_state() == UDS_HOSTING && !uds_link_event(&e), "still hosting, nobody came");
    UsysStatus st = {0};
    UsysResult rc = usys_status(&st);
    snprintf(s, sizeof s, "     status %lu, node %u, mask %x, channel %d (%08lX)", st.status, st.node, st.mask, usys_channel(), rc);
    say(s);
    check(rc >= 0 && st.node == 1 && (st.mask & 1), "the host is node 1");
    UdsInfo now = info;
    now.players = 2, now.started = true;
    uds_link_info(&now), uds_link_block(true), uds_link_poll();
    uint8_t p[100];
    uint64_t addr;
    check(!uds_relay_recv(&addr, p, sizeof p) && uds_link_state() == UDS_HOSTING, "nothing to receive, and that is no error");
    check(!usys_wait_data(20000), "waiting for data ends by itself");
    usys_send(2, p, 50);
    check(uds_link_state() == UDS_HOSTING, "sending to nobody does no harm");
    check(uds_link_stop_within(3000) && uds_link_state() == UDS_OFF, "stopped");
    check(!uds_link_join(5), "a game that is not there");
    uds_link_stop();
    // a network that is long gone
    static UsysNet gone;
    memset(&gone, 0, sizeof gone);
    check(usys_init() >= 0, "started directly");
    gone.net[6] = 1, gone.net[8] = 1, gone.net[0x1D] = 4;
    rc = usys_connect(&gone);
    snprintf(s, sizeof s, "     connecting to nobody: %08lX", rc);
    say(s);
    check(rc < 0, "refused");
    usys_exit();
    for (int i = 0; i < 24; i++) { // as HOME and sleep do it, at any moment
        if (i & 1) uds_link_scan();
        else uds_link_host(&info);
        svcSleepThread((s64)i * 9000000);
        uds_link_poll();
        u64 t = platform_ms();
        uds_link_cut(false);
        t = platform_ms() - t;
        if (uds_link_state() != UDS_OFF || t > 2500) check(false, "cut off in the middle");
    }
    check(uds_link_state() == UDS_OFF, "cut off 24 times at different moments");
    uds_link_cut(true);
    check(uds_link_state() == UDS_OFF, "again, when nothing runs");
    snprintf(s, sizeof s, "     heap before and after: %d, %d", heap, (int)mallinfo().uordblks);
    say(s);
    check((int)mallinfo().uordblks - heap < 2000, "nothing left behind");
}

int main(void) {
    static const uint8_t build[16] = {1, 2, 3, 4};
    mkdir("sdmc:/3ds", 0777), mkdir("sdmc:/3ds/katam", 0777);
    remove("sdmc:/3ds/katam/uds_test.txt");
    osSetSpeedupEnable(true);
    bool page = access("sdmc:/3ds/katam/uds_page.txt", F_OK) == 0;
    if (!page) ways();
    if (video_init() && ui_draw_init()) {
        ui_draw_simple();
        mkdir("sdmc:/3ds/katam/shots", 0777);
        if (!page) pictures();
        uds_test_page(build);
        for (int i = 0; i < uds_test_line_count(); i++) say(uds_test_line(i));
        check(uds_link_state() == UDS_OFF, "the page is over");
    } else check(false, "no memory for the screens");
    ui_draw_exit();
    video_exit();
    say(bad ? "END with failures" : "END all ok");
    return 0;
}

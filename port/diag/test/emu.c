/* A small app that runs the library on the 3DS or in an emulator: make -C port/diag emu.
 * It plays 600 frames, reports a problem by itself, tries the link functions and writes what it saw
 * to 3ds/katam/diag-test.txt. At frame 400 it hangs for 4 s, which the watchdog must record. With a file 3ds/katam/diag-crash.txt it crashes at frame 300. */
#include <3ds.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../diag_int.h"

#define DIR "sdmc:/3ds/katam/diag-test"
static uint32_t *soc;
static uint8_t save[8192], second[16384];

static uint32_t state(void *user, void *dst, uint32_t cap, uint32_t *frame)
{
    (void)user;
    memset(dst, 0x5A, cap);
    *frame = G.frame;
    return cap;
}

int main(int argc, char **argv)
{
    static const uint8_t hash[16] = { 0xE0 }, rom[20] = { 1 };
    static const char *const regions[] = { "one", "two" };
    struct diag_supplier sup = { .state_capacity = 400000, .state = state };
    struct diag_config cfg = { .dir = DIR, .build_hash = hash, .git_commit = "test", .supplier = &sup, .dev_link = 1,
        .app_path = argc > 0 ? argv[0] : 0 };
    struct diag_session ses = { .rom_sha1 = rom, .save = save, .save_size = sizeof save, .seed = 1, .player_mask = 1,
        .regions = regions, .region_count = 2 };
    volatile int *volatile nowhere = (volatile int *)4;
    uint64_t spent = 0, worst = 0;
    char text[512];
    uint8_t random[8];
    gfxInitDefault();
    consoleInit(GFX_BOTTOM, 0);
    osSetSpeedupEnable(true);
    remove("sdmc:/3ds/katam/diag-test.txt");
    FILE *log = fopen("sdmc:/3ds/katam/diag-test.tmp", "w");
    if (!log) return 1;
    int crash = access("sdmc:/3ds/katam/diag-crash.txt", F_OK) == 0;
    uint64_t begun = svcGetSystemTick();
    int bad = diag_init(&cfg);
    uint64_t done = svcGetSystemTick();
    fprintf(log, "init %d in %lu us\n", bad, (unsigned long)((done - begun) / 268));
    diag_event(DIAG_E_NOTE, 7, 7, "before the folder was read");
    while (!diag_ready()) svcSleepThread(1000000);
    fprintf(log, "ready %d after %lu ms, last run failed %d\n", diag_ready(), (unsigned long)((svcGetSystemTick() - begun) / 268000),
        diag_last_run_failed());
    port_describe(text, sizeof text);
    fprintf(log, "%srandom %d\n", text, port_random(random, sizeof random));
    soc = memalign(0x1000, 0x40000);
    int net = soc ? (int)socInit(soc, 0x40000) : -1;
    fprintf(log, "soc %08x own network known %d, outside refused %d\n", net, port_own_ip() != 0, !port_net_allowed(0x08080808));
    diag_link_start();
    memset(second, 0x77, sizeof second);
    diag_second_stack(second, sizeof second);
    fprintf(log, "link %d\n", diag_link_status());
    diag_session_start(&ses);
    for (uint32_t f = 0; f < 600 && aptMainLoop(); f++) {
        uint16_t k[4] = { (uint16_t)(f / 7 & 1023), 0, 0, 0 };
        uint32_t r[2] = { f, 2 };
        uint64_t t = svcGetSystemTick();
        diag_frame_begin(f);
        diag_input(f, k, 14);
        if (f % 60 == 0) diag_hash(f, f, r, 2);
        for (int i = DIAG_T_SIM; i < DIAG_T_COUNT; i++) { diag_timer_start(i); diag_timer_stop(i); }
        diag_count(DIAG_C_AUDIO_FILL, 900);
        t = svcGetSystemTick() - t;
        printf("\x1b[2;1Hframe %lu", (unsigned long)f);
        if (f == 200) diag_event(DIAG_E_ROOM, 0, 5, "a room");
        if (f == 250) diag_report("test");
        if (f == 400) {
            uint64_t from = svcGetSystemTick();
            while (svcGetSystemTick() - from < 4ull * SYSCLOCK_ARM11) { }
        }
        if (crash && f == 300) {
            fprintf(log, "crashing\n");
            fflush(log);
            *nowhere = 1;
            fprintf(log, "still here: exceptions are not emulated\n");
        }
        uint64_t u = svcGetSystemTick();
        diag_frame_end();
        t += svcGetSystemTick() - u;
        if (f != 250 && f != 400) { spent += t; if (t > worst) worst = t; }
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
    for (int i = 0; i < 100 && diag_report_status() == DIAG_REPORT_SAVING; i++) svcSleepThread(50000000);
    fprintf(log, "report %d\n", diag_report_status());
    fprintf(log, "per frame: mean %lu ns, worst %lu ns\n", (unsigned long)(spent * 1000 / 268 / 598), (unsigned long)(worst * 1000 / 268));
    diag_link_stop();
    diag_session_end("done");
    diag_shutdown();
    if (!net) socExit();
    fprintf(log, "END\n");
    fclose(log);
    rename("sdmc:/3ds/katam/diag-test.tmp", "sdmc:/3ds/katam/diag-test.txt");
    gfxExit();
    return 0;
}

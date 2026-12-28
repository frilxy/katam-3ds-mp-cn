// The measuring of local wireless (source/console/uds_measure.c): two processes over the network of uds_fake.c.
#include "../source/console/uds_link.h"
#include "../source/console/uds_measure.h"
#include "uds_fake.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d console %d: %s\n", __FILE__, __LINE__, fake_me, #c); fflush(stdout); exit(1); } } while (0)

typedef struct {
    const char *name;
    int cancel_ms, kill_ms;  // the second console, after so long
    bool other_build, no_deeds, alone, sleep_kept;
} Case;
static Case now;
static FILE *report;
static uint32_t begun;
static int count[3], frames, room;
static bool home, sleeping;
static char asked[256];

static bool frame(const char *text, int percent) {
    CHECK(strlen(text) < 200 && percent >= 0 && percent <= 100);
    usleep(15500);
    frames++;
    fake_beside = strstr(text, "by a thread beside the game") != NULL;
    if (now.cancel_ms && fake_me && usys_ms() - begun > (uint32_t)now.cancel_ms) return false;
    if (now.kill_ms && fake_me && usys_ms() - begun > (uint32_t)now.kill_ms) raise(SIGKILL);
    snprintf(asked, sizeof asked, "%s", text);
    if (now.no_deeds || !strstr(text, " of 3\n\n")) return frames = 0, true;
    if (frames < 20) return true; // so long until somebody does it
    if (home) {
        CHECK(strstr(text, "HOME"));
        uds_link_cut(false);
        usleep(400000), count[DEED_HOME]++;
    } else if (sleeping) {
        CHECK(strstr(text, "3 of 3"));
        uds_link_cut(false);
        if (!now.sleep_kept) fake_vanish(fake_me);
        usleep(600000), count[DEED_SLEEP]++;
    } else count[DEED_LID]++;
    frames = -1000;
    return true;
}
static void write_line(const char *line) { fprintf(report, "%s\n", line), fflush(report); }
static void allow(bool h, bool s) { home = h, sleeping = s, frames = 0; }
static int done(Deed d) { return count[d]; }

enum { RARE = 4000, WORST = 12000 };
static bool near(double is, double should, double by) { return is > should - by && is < should + by; }

// What the report says about the calls, against what they took. The counts are the report's own, so it does not matter how many
// refreshes the computer managed. The tables have to reach far enough: with some calls at 4 ms and one in 221 at 12, 99 % is 4 ms.
static void calls_right(void) {
    int far = 0, many = 0, refreshes = 0;
    for (int i = 0; i + 3 < uds_measure_line_count(); i++) {
        double lost, all;
        int sent[2];
        if (sscanf(uds_measure_line(i), "  from the host: %d sent, %lf%% lost", &sent[0], &lost) != 2) continue;
        CHECK(sscanf(uds_measure_line(i + 1), "  to the host: %d sent", &sent[1]) == 1);
        for (int k = 0; k < 2; k++) {
            const FakeCost *c = k ? &cost_old : &cost_new;
            double send[3], full[3], empty[3];
            const char *line = strstr(uds_measure_line(i + 2 + k), ": send ");
            CHECK(line && sscanf(line, ": send %lf us (99%% %lf, worst %lf), fetch %lf (%lf, %lf), nothing there %lf (%lf, %lf), a refresh %lf", &send[0], &send[1], &send[2],
                                 &full[0], &full[1], &full[2], &empty[0], &empty[1], &empty[2], &all) == 10);
            CHECK(line[strlen(line) - 1] == ')'); // the longest lines there are, and not cut off
            CHECK(send[0] >= c->send && full[0] >= c->pull && empty[0] >= c->empty);
            if (k && !refreshes++) { // the first step: one is sent, and what has arrived is fetched until nothing is there
                double should = send[0] + empty[0] + full[0] * sent[0] * (1 - lost / 100) / sent[1];
                CHECK(near(all, should, should / 20));
            }
            // The rare ones make 280 of it, and more if there are few. Calls that take too long make few refreshes, so not only with many
            if (sent[1] >= 50) CHECK(send[0] < c->send + 600 && full[0] < c->pull + 600 && empty[0] < c->empty + 600);
            if (sent[k] <= 200) continue; // too few for a 99 %
            CHECK(near(send[1], RARE, 10));
            far += send[2] > WORST - 1, many += sent[k] > 410;
        }
    }
    CHECK(refreshes);
    CHECK(far || !many);
    if (!far) puts("This computer is too slow today to check the 99 %");
}

static void console(int me) {
    char path[300];
    fake_me = me;
    cost = me ? cost_old : cost_new;
    cost.exact = true, cost.rare = RARE, cost.rare_each = 17, cost.worst_each = 221, cost.worst = WORST;
    snprintf(path, sizeof path, "%s/wireless%d%d.txt", getenv("TMPDIR"), room, me);
    CHECK((report = fopen(path, "w")));
    MeasureHost h = {.fast = me == 0, .build = {7, (uint8_t)(now.other_build ? me : 0)}, .frame = frame, .write = write_line, .allow = allow, .done = done};
    begun = usys_ms();
    const char *why = uds_measure(&h);
    CHECK(home && sleeping && !fake_on && uds_link_state() == UDS_OFF && calls.inits == calls.exits); // allowed again, and free
    printf("console %d of \"%s\", %.0f s, %d lines: %s\n", me, now.name, (usys_ms() - begun) / 1000.0, uds_measure_line_count(), why ? why : strrchr(uds_measure_verdict(), '\n') + 1);
    CHECK(uds_measure_line_count() < MEASURE_LINES);
    for (int i = 0; i < uds_measure_line_count(); i++) CHECK(strlen(uds_measure_line(i)) < 179);
    if (now.alone) CHECK(why && strstr(why, "No other console"));
    else if (now.other_build) CHECK(why && strstr(why, "different versions"));
    else if (now.cancel_ms && me) CHECK(why && strstr(why, "Cancelled"));
    else if (now.cancel_ms || now.kill_ms) CHECK(why && (strstr(why, "reconnect") || strstr(why, "stopped answering")));
    else {
        CHECK(!why);
        CHECK(!strcmp(uds_measure_line(uds_measure_line_count() - 1), "END"));
        const char *v = uds_measure_verdict();
        int breaks = 0;
        for (const char *p = v; *p; p++) breaks += *p == '\n';
        CHECK(breaks == 5 && strlen(v) < 250);
        calls_right();
        int found = 0; // how much longer it takes depends on this computer. That the work waits for no call, uds_fake.c checks
        for (int i = 0; i < uds_measure_line_count(); i++) found += strstr(uds_measure_line(i), " us longer beside the thread") != NULL;
        CHECK(found == 2);
        CHECK(strstr(v, "Game slower: host "));
        if (now.no_deeds) CHECK(strstr(v, "Lid not done, HOME not done, asleep not done"));
        else CHECK(strstr(v, now.sleep_kept ? "Lid kept, HOME kept, asleep kept" : "Lid kept, HOME kept, asleep lost"));
    }
    fclose(report);
}

static void play(Case c, uint32_t loss, uint32_t delay, uint32_t jitter) {
    pid_t pid[2];
    fake_air();
    fake_like_consoles();
    air->loss_ppm = loss, air->delay_us = delay, air->jitter_us = jitter, air->twice_ppm = 2000;
    now = c;
    fflush(stdout);
    for (int i = 0; i < 2 - c.alone; i++)
        if (!(pid[i] = fork())) {
            console(i);
            fflush(stdout);
            _exit(0);
        }
    for (int i = 1 - c.alone; i >= 0; i--) {
        int st;
        CHECK(waitpid(pid[i], &st, 0) > 0);
        if (i && c.kill_ms) {
            CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
            fake_vanish(1);
        } else CHECK(WIFEXITED(st) && !WEXITSTATUS(st));
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    static const struct { Case c; uint32_t loss, delay, jitter; } cases[] = {
        {{.name = "all of it"}, 3000, 1500, 2000},
        {{.name = "bad air, sleep changes nothing", .sleep_kept = true}, 100000, 8000, 9000},
        {{.name = "nobody does what it says", .no_deeds = true}, 0, 500, 0},
        {{.name = "cancelled", .cancel_ms = 15000}, 0, 1000, 0},
        {{.name = "vanished", .kill_ms = 15000}, 0, 1000, 0},
        {{.name = "another build", .other_build = true}, 0, 1000, 0},
        {{.name = "alone", .alone = true}, 0, 1000, 0},
    };
    enum { CASES = sizeof cases / sizeof cases[0] };
    const int only = argc > 1 ? atoi(argv[1]) : -1;
    pid_t pid[CASES] = {0};
    for (int i = 0; i < CASES; i++) // all at once: they mostly wait
        if ((only < 0 || only == i) && !(pid[i] = fork())) {
            room = i;
            play(cases[i].c, cases[i].loss, cases[i].delay, cases[i].jitter);
            fflush(stdout);
            _exit(0);
        }
    bool good = true;
    for (int i = 0; i < CASES; i++) {
        int st = 0;
        if (pid[i] && (waitpid(pid[i], &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st))) good = false, printf("FAIL \"%s\"\n", cases[i].c.name);
    }
    if (!good) return 1;
    puts("uds measuring: passed");
    return 0;
}

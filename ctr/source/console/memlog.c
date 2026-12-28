#include "memlog.h"
#include "diag.h"
#include "../../../probe/gbamap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#pragma weak gbamap_at_start // only in a build with the real game

#define LOG "sdmc:/3ds/katam/memory.txt"

static void write_line(FILE *f, const char *when, const GbamapMemory *m) {
    long limit = (long)(m->limit >> 10), commit = (long)(m->commit >> 10), region = (long)(m->region >> 10);
    // The time since the console was switched on shows restarts between two runs.
    fprintf(f, "%-14s on for %7lu s  limit %6ld KB  counted %6ld KB  in use %6ld KB  gap %6ld KB\n", when,
            (unsigned long)(svcGetSystemTick() / SYSCLOCK_ARM11), limit, commit, region, commit - region);
}

static void line_now(const char *when) {
    GbamapMemory m = {0};
    ResourceLimitType type = RESLIMIT_COMMIT;
    Handle h;
    if (R_FAILED(svcGetResourceLimit(&h, CUR_PROCESS_HANDLE))) return;
    svcGetResourceLimitLimitValues(&m.limit, h, &type, 1);
    svcGetResourceLimitCurrentValues(&m.commit, h, &type, 1);
    svcCloseHandle(h);
    m.region = osGetMemRegionUsed(MEMREGION_APPLICATION);
    FILE *f = fopen(LOG, "a");
    if (!f) return;
    write_line(f, when, &m);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
}

// The lines at the end come after the log of that run is closed, so the next run takes them into its own.
static void last_run(void) {
    char text[700];
    FILE *f = fopen(LOG, "r");
    if (!f) return;
    if (fseek(f, -(long)(sizeof text - 1), SEEK_END)) rewind(f); // shorter than that
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    char *run = text;
    for (char *p; (p = strstr(run, "\n\n")); ) run = p + 2;
    static const char *const WHEN[] = {"end, mapped", "end, unmapped"};
    static const char *const SAY[] = {"memory at the end of the last run, before unmapping: KB counted, KB in use",
                                      "memory at the end of the last run, after unmapping: KB counted, KB in use"};
    for (int i = 0; i < 2; i++) {
        long limit, counted = -1, used = -1;
        char *p = strstr(run, WHEN[i]);
        if (p && (p = strstr(p, "limit"))) sscanf(p, "limit %ld KB counted %ld KB in use %ld", &limit, &counted, &used);
        diag_event(DIAG_E_NOTE, (int32_t)counted, (int32_t)used, SAY[i]); // -1: that run did not end by itself
    }
}

static void after_unmapping(void) { line_now("end, unmapped"); }

// Functions given to atexit() run in reverse order, and gbamap_init() hands in gbamap_exit() later than this.
void memlog_begin(void) {
    if (&gbamap_at_start) atexit(after_unmapping);
}

void memlog_start(const char *version) {
    if (!&gbamap_at_start) return;
    last_run();
    FILE *f = fopen(LOG, "a");
    if (f) {
        char when[32] = "";
        time_t t = time(NULL);
        struct tm *now = localtime(&t);
        if (now) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", now);
        fprintf(f, "\n%s  %s\n", when, version);
        write_line(f, "start", &gbamap_at_start);
        fclose(f);
    }
    diag_event(DIAG_E_NOTE, (int32_t)(gbamap_at_start.commit >> 10), (int32_t)(gbamap_at_start.region >> 10),
               "memory before the heaps: KB counted, KB in use");
}

void memlog_end(void) {
    if (&gbamap_at_start) line_now("end, mapped");
}

// Measures local wireless between two consoles that both run this: "Measured on two consoles" in net/LOCAL_WIRELESS.md.
//
// They find each other, one of them hosts, and both go through the same steps. Before each step they wait for each
// other and exchange the numbers of the last one, so that either report holds both sides. At the end the console that
// joined asks for three things to be done by hand. No 3DS header: test/uds_measure_test.c runs two of them.
#pragma once
#include "uds_frame.h"

typedef enum { DEED_LID, DEED_HOME, DEED_SLEEP } Deed;
typedef struct {
    bool fast;        // a New 3DS: rather the host
    uint8_t build[8]; // both have to be the same
    bool (*frame)(const char *text, int percent); // one refresh, with this on the screen. False: cancelled, or the program is being closed
    void (*write)(const char *line); // one line of the report, on the card before it returns
    void (*allow)(bool home, bool sleep); // what the system may do meanwhile. Both are allowed again at the end
    int (*done)(Deed d); // how often it was done and undone since the program began; -1: cannot be seen
} MeasureHost;

// The whole test. NULL, or why there is no result; what was measured until then is in the report.
const char *uds_measure(const MeasureHost *h);

#define MEASURE_LINES 80
int uds_measure_line_count(void);
const char *uds_measure_line(int i);
const char *uds_measure_verdict(void); // a few lines for the screen

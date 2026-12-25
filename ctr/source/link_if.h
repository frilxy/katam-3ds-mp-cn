// The seam between the Settings screen and the wireless link to a Mac
// (docs/DIAGNOSTICS.md, "Wireless link"). link_none.c stands in until port/diag
// provides it. Called from the main thread; nothing here may block.
#pragma once
#include <stdbool.h>

#define LINK_CODE_MIN 4
#define LINK_CODE_MAX 16

typedef enum {
    LINK_OFF,       // not started
    LINK_UNPAIRED,  // started, but no Mac has been paired
    LINK_PAIRING,   // looking for the Mac that shows the code
    LINK_SEARCHING, // paired; that Mac is not answering
    LINK_CONNECTED,
    LINK_REFUSED, // the code was wrong or too old
} LinkState;

// The shell brings the network up before link_start() and calls link_stop()
// before taking it down, and also before sleep, HOME and exit.
void link_start(void);
void link_stop(void);
void link_pair(const char *code); // 4..16 of A-Z a-z 0-9 -, as shown on the Mac; the result shows in link_state()
LinkState link_state(void);

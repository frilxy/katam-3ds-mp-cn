// The seam between the menus and the wireless link to a computer in the same
// network (docs/DIAGNOSTICS.md, "Wireless link"). link_none.c stands in for
// port/diag/link_app.c. Called from the main thread; only link_stop() may wait.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LINK_OFF,       // not started
    LINK_UNPAIRED,  // started, but no computer has been paired
    LINK_PAIRING,   // agreeing on a key
    LINK_SEARCHING, // paired; that computer is not answering
    LINK_CONNECTED,
    LINK_REFUSED,
    LINK_CONFIRM, // link_number() waits for an answer
    LINK_PAUSED,  // an online game is running
} LinkState;

// The shell brings the network up before link_start() and calls link_stop()
// before taking it down, and also before sleep, HOME and exit.
void link_start(void);
void link_stop(void); // waits for the thread, normally below 0.1 s
// Asks the thread to stop and waits at most so long. False: it is still ending, and one of the two has to be called again.
bool link_stop_within(uint32_t ms);
LinkState link_state(void);
const char *link_status_text(void);      // one short sentence, never NULL
int link_number(void);                   // 0..999999 while a number waits for an answer, otherwise -1
void link_answer(int number, bool same); // the number that was on the screen; an old one is ignored
void link_forget(void);                  // deletes the key and searches again. Only while the link is on
void link_online(bool allowed);          // default false: no traffic at all during an online game

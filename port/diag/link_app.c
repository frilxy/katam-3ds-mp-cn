/* The app's link_if.h on top of diag.h. */
#include <stdbool.h>
#include <stdint.h>
#include "diag.h"
#include "link_if.h"

bool link_stop_within(uint32_t ms);

void link_start(void) { diag_link_start(); }
void link_stop(void) { diag_link_stop(); }
bool link_stop_within(uint32_t ms) { return diag_link_stop_within(ms) != 0; }

const char *link_status_text(void) { return diag_link_text(); }
int link_number(void) { return (int)diag_link_number(); }
void link_answer(int number, bool same) { diag_link_answer(number, same); }
void link_forget(void) { diag_link_forget(); }
void link_online(bool allowed) { diag_link_online(allowed); }

LinkState link_state(void)
{
    switch (diag_link_status()) {
    case DIAG_LINK_OFF: return LINK_OFF;
    case DIAG_LINK_PAIRING: return LINK_PAIRING;
    case DIAG_LINK_CONFIRM: return LINK_CONFIRM;
    case DIAG_LINK_SEARCHING: return LINK_SEARCHING;
    case DIAG_LINK_CONNECTED: return LINK_CONNECTED;
    case DIAG_LINK_REFUSED: return LINK_REFUSED;
    case DIAG_LINK_PAUSED: return LINK_PAUSED;
    default: return LINK_UNPAIRED;
    }
}

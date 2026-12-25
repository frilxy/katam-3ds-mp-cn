/* The app's link_if.h on top of diag.h. */
#include "diag.h"
#include "link_if.h"

static bool bad_code;    /* the last code was not even well formed */

void link_start(void) { diag_link_start(); }
void link_stop(void) { diag_link_stop(); }
void link_pair(const char *code) { bad_code = diag_link_pair(0, code) != 0; }

LinkState link_state(void)
{
    switch (diag_link_status()) {
    case DIAG_LINK_OFF: return LINK_OFF;
    case DIAG_LINK_PAIRING: return LINK_PAIRING;
    case DIAG_LINK_SEARCHING: return LINK_SEARCHING;
    case DIAG_LINK_CONNECTED: return LINK_CONNECTED;
    case DIAG_LINK_REFUSED: case DIAG_LINK_BAD_ADDRESS: return LINK_REFUSED;
    default: return bad_code ? LINK_REFUSED : LINK_UNPAIRED;
    }
}

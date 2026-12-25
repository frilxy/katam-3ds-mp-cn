// Stand-in for link_if.h: there is no wireless link in this build.
#include "link_if.h"

static LinkState state;

void link_start(void) { state = LINK_UNPAIRED; }
void link_stop(void) { state = LINK_OFF; }
void link_pair(const char *code) {
    (void)code;
    if (state != LINK_OFF) state = LINK_REFUSED;
}
LinkState link_state(void) { return state; }

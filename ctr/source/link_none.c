// Stand-in for the wireless link: finds a made-up computer after a second.
#include "link_if.h"

static LinkState state;
static int asked;

void link_start(void) { state = LINK_UNPAIRED, asked = 0; }
void link_stop(void) { state = LINK_OFF; }
bool link_stop_within(uint32_t ms) {
    (void)ms;
    link_stop();
    return true;
}
LinkState link_state(void) { return state; }
const char *link_status_text(void) {
    return state == LINK_OFF ? "Off. Logs stay on the SD card." : state == LINK_CONNECTED ? "Connected to the computer."
                                                                : "Looking for a computer. Start the pairing there.";
}
int link_number(void) {
    if (state == LINK_UNPAIRED && ++asked > 60) state = LINK_CONFIRM;
    return state == LINK_CONFIRM ? 482913 : -1;
}
void link_answer(int number, bool same) {
    if (state == LINK_CONFIRM && number == 482913) state = same ? LINK_CONNECTED : LINK_REFUSED;
}
void link_forget(void) {
    if (state != LINK_OFF) link_start();
}
void link_online(bool allowed) { (void)allowed; }

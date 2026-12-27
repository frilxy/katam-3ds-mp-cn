// For the speed test page: the picture as a texture, made by the processor as today and by the graphics chip.
// Order, time, and up to how much other work the picture still arrives in the next refresh.
//
// The waits for the chip are those of citro3d and have no limit. So a second thread watches each step: after five
// seconds it writes a line, shows a page that needs no chip, and START ends the program.
#pragma once
#include <stdbool.h>
#define TRANSFER_DARK 5 // from this step on the top screen is black, but for a small spot
bool transfer_test(int step, const char *report); // one piece, outside a frame, reported with speedtest_say(). False: that was all
void transfer_test_end(void);                     // gives everything back; also when stopped early

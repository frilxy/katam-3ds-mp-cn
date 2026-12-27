// The speed test of ../speedtest.h on the console, as a page of its own.
#pragma once
#include "../speedtest.h"

// Runs it, shows the results and returns when the player leaves. The report goes to
// /3ds/katam/speedtest.txt, or speedtest-old.txt as an Old 3DS: then the processor is slowed
// down for as long as the test runs, and is at full speed again whichever way it ends. Call it outside video_begin() and video_end(). If a game is
// running, call restart_timing() afterwards.
bool speedtest_page_busy(void); // from choosing it until the last result is on the page
void speedtest_page(const SpeedGame *game);

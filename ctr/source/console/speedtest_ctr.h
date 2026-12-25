// The speed test of ../speedtest.h on the console, as a page of its own.
#pragma once
#include "../speedtest.h"

// Runs it, shows the results and returns when the player leaves. The report goes to
// /3ds/katam/speedtest.txt. Call it outside video_begin() and video_end(). If a game is
// running, call restart_timing() afterwards.
void speedtest_page(const SpeedGame *game);

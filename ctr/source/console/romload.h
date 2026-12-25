// Loads the ROM behind the menu, in a thread of its own. All calls from the main thread.
#pragma once
#include "../romread.h"

// Anything but ROM_OK: it will not work, and nothing was started.
RomStatus romload_start(const char *path);
bool romload_busy(void);
const RomRead *romload_result(void); // once, when no longer busy
void romload_pause(bool paused);     // HOME and sleep
void romload_cancel(void);           // waits for the piece being read; safe at any time

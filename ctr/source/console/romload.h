// Loads the ROM behind the menu, in threads of its own. All calls from the main thread.
#pragma once
#include "../romread.h"

typedef struct {
    RomRead read;
    bool prepared, opened;        // false: prepare() or opening the file has failed
    uint32_t prepare_ms, open_ms; // how long each took
    uint32_t art_ms, sound_ms, all_ms, checked_ms; // since romload_start(); 0 = never
} RomLoad;

// Returns at once. The thread first calls prepare(), if there is one; false ends it. The memory for the ROM
// is only asked for after that.
void romload_start(const char *path, bool (*prepare)(void));
RomStage romload_stage(void);
// From ROM_AT_ART on. The bytes of a stage that was reported do not change any more.
const uint8_t *romload_data(void);
size_t romload_size(void);
int romload_percent(void); // read so far
bool romload_other(void); // art and sound will not come: not the supported ROM, or not readable
bool romload_busy(void);
const RomLoad *romload_result(void); // once, when no longer busy
void romload_pause(bool paused);     // HOME and sleep
void romload_cancel(void);           // waits for the piece being read; safe at any time

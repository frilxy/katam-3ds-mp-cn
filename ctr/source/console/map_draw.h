// Shows source/map on the bottom screen and measures what it costs.
#pragma once
#include "../map/map.h"
#include <3ds.h>

typedef struct {
    float average_us, worst_us; // CPU time per frame: update, textures and draw commands
    float worst_update_us, worst_draw_us;
    uint32_t frames, redraws, over_1ms;
} MapTimes;

// Needs the game's memory in place and the ROM loaded. Takes 384 KB of linear memory.
// False: no memory, or not the ROM the map knows. The other calls then do nothing.
bool map_draw_init(const uint8_t *rom, size_t rom_size);
void map_draw_exit(void);
void map_draw_reset(void); // a game was started or left

// Between video_begin() and video_end(), once per frame while the map is on the screen, after the
// top screen. `again` draws even if nothing changed: the bottom screen showed something else.
// False if there is no map.
bool map_draw(const MapInput *touch, const MapPlayers *players, bool again);
MapTimes map_draw_times(void); // since the last map_draw_reset()

#pragma once
#include "../app_wide.h"

// Shared by mutually exclusive menu scenes. Never write to the simulation's VRAM.
uint8_t *game_select_cn_copy(const uint8_t *vram);
const uint8_t *game_select_cn_tiles(const uint8_t *vram, const uint16_t *oam);
void game_select_cn_draw(const AppPicture *p);

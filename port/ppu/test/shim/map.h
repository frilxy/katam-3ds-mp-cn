// Force-included: puts the GBA memory map into arrays instead of at its real addresses, which
// macOS keeps unmapped. PPU_MAP is the prefix of the arrays.
#pragma once
#include <stdint.h>
#include "port/port.h"
#undef GBA_IO_BASE
#undef GBA_PLTT_BASE
#undef GBA_VRAM_BASE
#undef GBA_OAM_BASE
extern _Alignas(8) unsigned char gba_io[0x400], gba_pal[0x400], gba_vram[0x18000], gba_oam[0x400];
#define GBA_IO_BASE ((uintptr_t)gba_io)
#define GBA_PLTT_BASE ((uintptr_t)gba_pal)
#define GBA_VRAM_BASE ((uintptr_t)gba_vram)
#define GBA_OAM_BASE ((uintptr_t)gba_oam)

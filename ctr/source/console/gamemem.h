// The memory the real game needs: the GBA's address map, with the ROM in it.
// gamemem_none.c stands in when the test pattern is the game.
#pragma once
#include <3ds.h>

// Maps the memory and checks it. NULL, or a readable reason why the game cannot run here.
const char *gamemem_init(void);
const char *gamemem_error(void); // the same for the log: every detail, no advice
// Where the ROM file is to be read to. NULL if it does not fit.
uint8_t *gamemem_rom(size_t size);
void gamemem_rom_free(uint8_t *rom); // only when it turned out to be no use
// Extras the game can do without, see probe/gbamap.h.
bool gamemem_has_mirrors(void);
bool gamemem_has_zero_page(void);
const char *gamemem_warning(void); // what is missing, "" if nothing

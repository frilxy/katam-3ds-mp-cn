#include "gamemem.h"
#include <stdlib.h>

const char *gamemem_init(void) { return NULL; }
uint8_t *gamemem_rom(size_t size) { return malloc(size); }
void gamemem_rom_free(uint8_t *rom) { free(rom); }

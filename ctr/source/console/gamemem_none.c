#include "gamemem.h"
#include <stdlib.h>

const char *gamemem_init(void) { return NULL; }
const char *gamemem_error(void) { return ""; }
uint8_t *gamemem_rom(size_t size) { return malloc(size); }
void gamemem_rom_free(uint8_t *rom) { free(rom); }
bool gamemem_has_mirrors(void) { return false; }
bool gamemem_has_zero_page(void) { return false; }
const char *gamemem_warning(void) { return ""; }

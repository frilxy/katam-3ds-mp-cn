// port/core/katam_loop.c with one change: GameInit() copies the cartridge's interrupt routine to
// RAM. The copy is never run, so it is taken from the ROM instead of from this program.
#include "global.h"
#include "functions.h"
#define IntrMain ((const void *)0x080000FC)
#include "../core/katam_loop.c"

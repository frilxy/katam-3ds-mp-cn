// Asks GitHub for the latest release (../update.h): once after the start, on a thread that runs while the menu sleeps.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Every pass of the main loop. wanted: the main menu shows and nothing else needs the console. It begins then, gives
// up when that ends, and tries again the next time unless it got an answer.
void update_step(bool wanted, const char *own);
// For whoever needs the network or the processor for itself. False: still busy after `ms`; it ends on its own.
bool update_out_of_the_way(uint32_t ms);
const char *update_notice(void); // "" unless a newer version is out

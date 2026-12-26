// Music and sounds of the menus. A thread makes the music well ahead, so nothing that the menus do can
// interrupt it; the short sounds are made once and played by the DSP on their own channels.
#pragma once
#include "../app.h"

// Returns at once. The music comes up softly, from its beginning. Not while a game runs.
void menu_music_start(const uint8_t *rom, size_t rom_size);
void menu_music_fade(void); // to silence, in a third of a second
// Before anything else of the game is called: waits for the block in work, a few ms at most. The music fades on.
void menu_music_stop(void);
void menu_sound_play(MenuSound s); // any time, also in a game; nothing while there is none
uint32_t menu_music_gaps(void);

// For sound.c.
void menu_music_step(void); // on the ndsp thread, about every 4.9 ms
void menu_music_exit(void);

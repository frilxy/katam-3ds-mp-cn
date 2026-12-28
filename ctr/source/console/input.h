// Buttons, touch and typed text. Normally straight from the console. In the
// test build (make autotest) test/autotest.c supplies them from a script.
#pragma once
#include <3ds.h>

#ifdef AUTOTEST
void input_scan(void);
u32 input_down(void);
u32 input_held(void);
void input_touch(touchPosition *t);
bool autotest_typed(char *out, size_t size); // answers the system keyboard
void autotest_after_frame(void);             // takes the pictures the script asks for
extern bool autotest_card_full; // every write fails
extern int autotest_card_slow;  // ms for each piece of work
extern int autotest_picture;    // a PictureSize to change to during the game, -1: none
extern bool autotest_title;   // single player begins with the title screen
void autotest_note(const char *s);
void platform_test_event(APT_HookType type); // as if the system had sent it
void autotest_end(void);
void autotest_missed(uint32_t frames, uint32_t refreshes, float ms);
void autotest_frame(void); // before the game runs a frame, also in a replay
void autotest_next(uint32_t game_frame); // before the buttons for that frame are read
#define AUTOTEST_BLACK (-2)
void autotest_state(int screen, bool paused, uint32_t frames, const uint16_t *picture); // Screen, -1 for a plain page or AUTOTEST_BLACK; every refresh
void autotest_sound(const int16_t *stereo, size_t n); // remembers the loudest sample
void autotest_play_over(uint32_t frames, uint32_t gaps, uint32_t skips, uint32_t overflows, uint32_t cpu_misses, uint32_t gpu_misses);                     // reached the normal end of main()
#else
static inline void input_scan(void) { hidScanInput(); }
static inline u32 input_down(void) { return hidKeysDown(); }
static inline u32 input_held(void) { return hidKeysHeld(); }
static inline void input_touch(touchPosition *t) { hidTouchRead(t); }
#endif

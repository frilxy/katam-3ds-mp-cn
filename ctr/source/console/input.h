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
void autotest_end(void);                     // reached the normal end of main()
#else
static inline void input_scan(void) { hidScanInput(); }
static inline u32 input_down(void) { return hidKeysDown(); }
static inline u32 input_held(void) { return hidKeysHeld(); }
static inline void input_touch(touchPosition *t) { hidTouchRead(t); }
#endif

// Scripted buttons and screenshots for automatic tests, read from the SD card.
// Off unless the script file exists. Frame numbers are the caller's own counter.
//
//   # frame  command
//   60   A              hold A from frame 60 until the next key line
//   64   -              release everything
//   90   RIGHT+B        names: A B SELECT START RIGHT LEFT UP DOWN R L X Y
//   120  !shot title    write both screens to sdmc:/3ds/katam/shots/title_{top,bottom}.bmp
//   600  !exit          autoinput_should_exit() becomes true
#pragma once
#include <3ds.h>

bool autoinput_load(const char *path);     // false if there is no script
u32  autoinput_step(u32 frame);            // libctru KEY_* bits to add to hidKeysHeld()
bool autoinput_should_exit(void);
// Call after the frame was drawn and before gfxSwapBuffers.
void autoinput_shots(void);
bool screenshot_bmp(const char *path, gfxScreen_t screen);
